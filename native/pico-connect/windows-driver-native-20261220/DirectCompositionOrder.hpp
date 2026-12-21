#pragma once
#include "DirectComposedFrame.hpp"
#include <deque>
#include <utility>

namespace pico::native_bridge {
// One instance per broker connection. Reserve on the serial render queue before
// submission. Invoke each returned completion once (nullptr on submit failure)
// from any thread, transferring the +1 buffer. Keep render resources alive
// through delivery. Forward the original session and cutoff to presentCompleted.
class DirectCompositionOrder {
public:
    using Deliver = std::function<void(Session, uint64_t, std::optional<DirectComposedFrame>)>;
    using Completion = std::function<void(CVPixelBufferRef)>;
private:
    struct Entry {
        uint64_t cutoff;
        Deliver deliver;
        bool ready = false;
        std::optional<DirectComposedFrame> frame;
    };
    struct State {
        dispatch_queue_t queue;
        Session session;
        id<MTLDevice> device;
        size_t width, height;
        bool closed = false;
        std::deque<std::shared_ptr<Entry>> pending;

        void complete(const std::shared_ptr<Entry>& entry, CVPixelBufferRef buffer) {
            dispatch_assert_queue(queue);
            if (entry->ready || closed || brokerUptimeNs() >= entry->cutoff) {
                if (buffer) CFRelease(buffer);
                if (entry->ready) return;
            } else {
                entry->frame = DirectComposedFrame::adopt(buffer, device, width, height);
            }
            entry->ready = true;
            while (!pending.empty() && pending.front()->ready) {
                auto next = std::move(pending.front());
                pending.pop_front();
                // A later frame can expire while waiting behind an earlier one.
                if (closed || brokerUptimeNs() >= next->cutoff) next->frame.reset();
                auto deliver = std::move(next->deliver);
                deliver(session, next->cutoff, std::exchange(next->frame, {}));
            }
        }
    };
    std::shared_ptr<State> state_;
public:
    DirectCompositionOrder(dispatch_queue_t serialQueue, const Direct008Broker& broker,
                           id<MTLDevice> device, size_t w, size_t h)
        : state_(std::make_shared<State>(State{serialQueue, broker.session(), device, w, h, false, {}})) {}
#ifdef DIRECT_CODEC_TEST
    bool waitingForFirst() const {
        dispatch_assert_queue(state_->queue);
        auto& pending=state_->pending;
        return pending.size()==2 && !pending.front()->ready && pending.back()->ready &&
               pending.back()->frame.has_value();
    }
#endif
    bool available(uint64_t cutoff) const {
        auto state = state_;
        dispatch_assert_queue(state->queue);
        return !state->closed && state->device && state->width && state->height &&
               state->pending.size()<3 && brokerUptimeNs()<cutoff;
    }
    Completion reserve(uint64_t cutoff, Deliver deliver) {
        if (!deliver || !available(cutoff)) return {};
        auto state = state_;
        auto entry = std::make_shared<Entry>(Entry{cutoff, std::move(deliver), false, {}});
        state->pending.push_back(entry);
        return [state, entry](CVPixelBufferRef buffer) {
            dispatch_async(state->queue, ^{
                @autoreleasepool { state->complete(entry, buffer); }
            });
        };
    }
    // Stop admission immediately. Drain failures in order only after real GPU
    // callbacks, so disconnect never authorizes premature image reuse.
    void close() {
        dispatch_assert_queue(state_->queue);
        state_->closed = true;
    }
};
}
