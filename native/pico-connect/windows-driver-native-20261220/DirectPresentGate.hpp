#pragma once

#include "DirectSubmitAdapter.hpp"

namespace pico::native_bridge {

// One negotiated, ordered producer stream for one adapter. The authenticated
// host passes the shared-event handle for this session and serializes calls.
// The producer signals after successful GPU completion of both eye writes.
// Use a fresh event for each session, with a single producer of its signals.
// If the producer can still be writing, the host must drain or quarantine
// those slots before discarding the layer or handing them back for reuse.
class DirectPresentGate {
public:
    struct Fence {
        LayerReservation reservation;
        uint64_t value;
        bool operator==(const Fence&) const = default;
    };

    struct PublishedLayer {
        FrameTicket ticket;
        std::array<DirectSubmitAdapter::Eye, 2> eyes;
    };

    DirectPresentGate(DirectSubmitAdapter& adapter, id<MTLDevice> device,
                      MTLSharedEventHandle* producerEvent)
        : adapter_(adapter),
          event_(producerEvent ? [device newSharedEventWithHandle:producerEvent] : nil),
          lastValue_(event_.signaledValue) {}
    DirectPresentGate(const DirectPresentGate&) = delete;
    DirectPresentGate& operator=(const DirectPresentGate&) = delete;

    bool connected() const { return event_ != nil; }

    // Called before requesting the producer's stereo submission. An issued
    // fence stays bound to the exact reservation through backpressure retries.
    std::optional<Fence> arm(LayerReservation reservation) {
        const auto queued = adapter_.queuedLayer();
        if (!event_ || !queued || queued->reservation != reservation) return std::nullopt;
        if (armed_ && armed_->reservation == reservation) return armed_;

        const auto observed = event_.signaledValue;
        if (observed > lastValue_ || lastValue_ == UINT64_MAX) return std::nullopt;
        armed_ = Fence{reservation, ++lastValue_};
        return armed_;
    }

    // A nonblocking check on the serialized host path. No Metal wait is
    // placed ahead of ready consumer work. The host may retry this same fence.
    std::optional<PublishedLayer> tryPresent(Fence fence, Release release, uint64_t uptimeCutoffNs = 0) {
        const auto queued = readyLayer(fence);
        if (!queued) return std::nullopt;

        const auto ticket = adapter_.presentVerified(fence.reservation, std::move(release), uptimeCutoffNs);
        if (!ticket) return std::nullopt;
        armed_.reset();
        return PublishedLayer{*ticket, queued->eyes};
    }

    bool discardReady(Fence fence) {
        if (!readyLayer(fence) || !adapter_.discard(fence.reservation)) return false;
        armed_.reset();
        return true;
    }

private:
    std::optional<DirectSubmitAdapter::QueuedLayer> readyLayer(Fence fence) const {
        if (!armed_ || *armed_ != fence || event_.signaledValue != fence.value) return std::nullopt;
        const auto queued = adapter_.queuedLayer();
        if (!queued || queued->reservation != fence.reservation) return std::nullopt;
        return queued;
    }

    DirectSubmitAdapter& adapter_;
    id<MTLSharedEvent> event_;
    uint64_t lastValue_;
    std::optional<Fence> armed_;
};

} // namespace pico::native_bridge
