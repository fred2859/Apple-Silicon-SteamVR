#pragma once

#include "DirectPresentGate.hpp"

#include <atomic>

namespace pico::native_bridge {

// The trusted renderer uses one instance per authenticated route session. The
// host delivers its event handle and fences across that same connection.
class DirectStereoProducer {
public:
    using EncodeEye = std::function<bool(id<MTLCommandBuffer>)>;
    using Completion = std::function<void(DirectPresentGate::Fence)>;
    enum class Status { pending, ready, gpuFailed };

    class Submission {
    public:
        Status status() const { return status_.load(std::memory_order_acquire); }

    private:
        friend class DirectStereoProducer;
        std::atomic<Status> status_{Status::pending};
    };

    DirectStereoProducer(Session session, id<MTLCommandQueue> queue)
        : session_(session), queue_(queue), event_([queue.device newSharedEvent]) {}
    DirectStereoProducer(const DirectStereoProducer&) = delete;
    DirectStereoProducer& operator=(const DirectStereoProducer&) = delete;

    MTLSharedEventHandle* eventHandle() const { return closed_ ? nil : event_.newSharedEventHandle; }

    // Serialized host teardown. Stop admission before releasing swap rights.
    // Hold the session's surfaces until this returns true. Never wait on Metal
    // from the render thread. Repeated calls are safe while completion races.
    bool closeAndPollDrained() {
        closed_ = true;
        return !last_ || last_->status() != Status::pending;
    }

    // Calls are serialized and nonreentrant. Each trusted encoder records its
    // reserved eye, closes its Metal encoders, and leaves commit to this helper.
    // An encoding rejection leaves the fence available for retry. A committed
    // submission owns the value even if its GPU work fails.
    std::shared_ptr<const Submission> submit(DirectPresentGate::Fence fence,
                                              const EncodeEye& left, const EncodeEye& right,
                                              std::shared_ptr<DirectSwapSets> retained = {},
                                              Completion notify = {}) {
        if (closed_ || !event_ || fence.reservation.session != session_ || fence.reservation.sequence <= lastSequence_ ||
            fence.value <= lastValue_ || (last_ && last_->status() != Status::ready) ||
            !left || !right) return {};

        id<MTLCommandBuffer> command = [queue_ commandBuffer];
        try {
            if (!command || !left(command) || !right(command)) return {};
        } catch (...) {
            return {};
        }

        auto submission = std::make_shared<Submission>();
        id<MTLSharedEvent> ready = event_;
        const uint64_t value = fence.value;
        [command addCompletedHandler:^(id<MTLCommandBuffer> completed) {
            // Keep the session registry alive through any submitted writes.
            static_cast<void>(retained);
            if (completed.status == MTLCommandBufferStatusCompleted) {
                ready.signaledValue = value;
                submission->status_.store(Status::ready, std::memory_order_release);
            } else {
                submission->status_.store(Status::gpuFailed, std::memory_order_release);
            }
            // Wake the serialized host only after publishing the terminal
            // status. Never call the host directly from the Metal callback.
            if (notify) notify(fence);
        }];
        last_ = submission;
        lastSequence_ = fence.reservation.sequence;
        lastValue_ = value;
        [command commit];
        return submission;
    }

private:
    bool closed_ = false;
    const Session session_;
    id<MTLCommandQueue> queue_;
    id<MTLSharedEvent> event_;
    uint64_t lastSequence_ = 0;
    uint64_t lastValue_ = 0;
    std::shared_ptr<const Submission> last_;
};

} // namespace pico::native_bridge
