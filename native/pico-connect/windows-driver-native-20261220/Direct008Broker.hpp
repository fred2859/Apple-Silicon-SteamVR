#pragma once

#include "Direct008Host.hpp"

#include <dispatch/dispatch.h>
#include <algorithm>

namespace pico::native_bridge {

// One private serial queue per authenticated connection. Run registration,
// submission, consumption and close on queue(). Metal callbacks only enqueue
// work there. Encoders may record commands synchronously but must never
// reenter. Delivery callbacks run on queue(), may consume/close, and must not
// throw or retain the broker indefinitely.
class Direct008Broker {
public:
    using Fence = DirectPresentGate::Fence;
    using Dispatch = Direct008Host::Dispatch;
    using Outcome = Direct008Host::Outcome;
    using Complete = std::function<void(Fence, Dispatch)>;
    using Drained = std::function<void(Session)>;

    static std::unique_ptr<Direct008Broker> open(std::shared_ptr<StereoLeases> leases,
                                                 id<MTLCommandQueue> producerQueue,
                                                 Route route, Peer producer, Peer consumer,
                                                 size_t width, size_t height, size_t maxSets) {
        auto host = Direct008Host::open(std::move(leases), producerQueue, route, producer,
                                        consumer, width, height, maxSets);
        if (!host) return {};
        auto state = std::make_shared<State>(std::move(host));
        const std::weak_ptr<State> weak = state;
        dispatch_source_set_event_handler(state->timer, ^{
            if (auto current = weak.lock()) current->advance();
        });
        dispatch_activate(state->timer);
        return std::unique_ptr<Direct008Broker>(new Direct008Broker(std::move(state)));
    }

    ~Direct008Broker() {
        // The last external owner can disappear during either GPU operation.
        // Keep callbacks live and release resources only on the serial queue.
        auto state = std::move(state_);
        if (dispatch_get_specific(state.get())) state->stop();
        else dispatch_async(state->queue, ^{ state->stop(); });
    }
    Direct008Broker(const Direct008Broker&) = delete;
    Direct008Broker& operator=(const Direct008Broker&) = delete;

    dispatch_queue_t queue() const { return state_->queue; }
    Session session() const { return state_->host->session(); }

    std::optional<SwapHandles> registerSet(const std::array<mach_port_t, 3>& rights) {
        dispatch_assert_queue(queue());
        return state_->host->registerSet(rights);
    }
    bool destroySet(TextureHandle member) {
        dispatch_assert_queue(queue());
        return state_->host->destroySet(member);
    }
    std::optional<uint32_t> nextIndex(TextureHandle member) {
        dispatch_assert_queue(queue());
        return state_->host->nextIndex(member);
    }
    void abortUnstarted() {
        dispatch_assert_queue(queue());
        state_->host->abortUnstarted();
    }
    bool submitLayer(const Direct008Host::Eye (&eyes)[2]) {
        dispatch_assert_queue(queue());
        return state_->host->submitLayer(eyes);
    }

    // The scheduler supplies one absolute, exclusive CLOCK_UPTIME_RAW cutoff.
    // Only an admitted fence gets a terminal completion. Only a published
    // ticket gets a subsequent release. No polling or inferred frame period.
    std::optional<Fence> beginPresent(const Direct008Host::EncodeEye& left,
                                      const Direct008Host::EncodeEye& right,
                                      uint64_t cutoffNs, Complete complete, Release release) {
        dispatch_assert_queue(queue());
        auto state = state_;
        if (!cutoffNs || !complete || !release || state->closing || state->pending) return {};
        const auto fence = state->host->beginPresent(left, right, [state](Fence finished) {
            dispatch_async(state->queue, ^{
                if (!state->pending || state->pending->fence != finished) return;
                state->pending->producerDone = true;
                state->advance();
            });
        });
        if (fence) state->pending.emplace(Pending{*fence, cutoffNs, std::move(complete), std::move(release)});
        return fence;
    }

    bool consume(FrameTicket ticket, const Encode& encode) {
        dispatch_assert_queue(queue());
        return state_->host->consume(ticket, encode);
    }

    // The first explicit close installs a callback after all terminal deliveries.
    bool close(Drained drained) {
        dispatch_assert_queue(queue());
        auto state = state_;
        if (!drained || state->requestedClose) return false;
        state->requestedClose = true;
        state->drained = std::move(drained);
        state->stop();
        return true;
    }

private:
    struct Pending {
        Fence fence;
        uint64_t cutoffNs;
        Complete complete;
        Release release;
        bool producerDone = false;
    };

    struct State : std::enable_shared_from_this<State> {
        explicit State(std::unique_ptr<Direct008Host> owner)
            : host(std::move(owner)),
              queue(dispatch_queue_create("pico.direct008.broker", DISPATCH_QUEUE_SERIAL)),
              timer(dispatch_source_create(DISPATCH_SOURCE_TYPE_TIMER, 0, 0, queue)) {
            dispatch_queue_set_specific(queue, this, this, nullptr);
        }
        ~State() {
            dispatch_queue_set_specific(queue, this, nullptr, nullptr);
            dispatch_source_cancel(timer);
        }

        void finish(Dispatch result) {
            dispatch_source_set_timer(timer, DISPATCH_TIME_FOREVER, DISPATCH_TIME_FOREVER, 0);
            auto current = std::move(*pending);
            pending.reset();
            // Complete may close or destroy its owner. Defer nested delivery
            // so Drained cannot release callback context still on the stack.
            delivering = true;
            current.complete(current.fence, std::move(result));
            delivering = false;
        }

        void stop() {
            closing = true;
            if (!host->closeAndPollDrained() || outstanding || delivering) return;
            if (pending) finish({Outcome::cancelled, {}});
            if (drained) std::exchange(drained, {})(host->session());
        }

        void advance() {
            if (closing) return stop();
            if (!pending || !pending->producerDone) return;
            const Release relay = [self = shared_from_this(), release = pending->release]
                                  (FrameTicket ticket, ReleaseReason reason) {
                // Also defer inline lease rejection and cancellation so the
                // host has returned and both registered slots are unpinned.
                dispatch_async(self->queue, ^{
                    release(ticket, reason);
                    --self->outstanding;
                    self->advance();
                });
            };
            const auto cutoff = pending->cutoffNs;
            auto result = host->dispatchBefore(pending->fence, cutoff, relay);
            if (result.outcome == Outcome::pending) {
                // Consumer backpressure. Its receipt may wake us sooner than
                // this one-shot timer. Always check the clock again on wake.
                const auto now = brokerUptimeNs();
                if (now < cutoff) {
                    const auto delay = static_cast<int64_t>(std::min<uint64_t>(cutoff - now, INT64_MAX));
                    dispatch_source_set_timer(timer, dispatch_time(DISPATCH_TIME_NOW, delay),
                                              DISPATCH_TIME_FOREVER, 0);
                    return;
                }
                // The clock crossed between dispatch and arming. Once the
                // producer is terminal an expired fence must be discardable.
                // Fail closed on an inconsistent event, never spin a timer.
                result = host->dispatchBefore(pending->fence, cutoff, relay);
                if (result.outcome == Outcome::pending) result = {Outcome::failed, {}};
            }
            if (result.outcome == Outcome::published) ++outstanding;
            if (result.outcome == Outcome::failed || result.outcome == Outcome::rejected) {
                closing = true;
                host->closeAndPollDrained();
            }
            finish(std::move(result));
            if (closing) stop();
        }

        std::unique_ptr<Direct008Host> host;
        dispatch_queue_t queue;
        dispatch_source_t timer;
        std::optional<Pending> pending;
        size_t outstanding = 0;
        Drained drained;
        bool delivering = false;
        bool requestedClose = false;
        bool closing = false;
    };

    explicit Direct008Broker(std::shared_ptr<State> state) : state_(std::move(state)) {}
    std::shared_ptr<State> state_;
};

} // namespace pico::native_bridge
