#pragma once

#include "DirectSwapSets.hpp"

#include <openvr_driver.h>
#include <utility>

namespace pico::native_bridge {

// Internal handoff for one connection. The trusted host serializes calls,
// owns the registry, and keeps it alive for the adapter's lifetime.
class DirectSubmitAdapter {
public:
    using Eye = vr::IVRDriverDirectModeComponent::SubmitLayerPerEye_t;
    struct QueuedLayer {
        LayerReservation reservation;
        std::array<Eye, 2> eyes;
    };

    DirectSubmitAdapter(DirectSwapSets& swaps, Session session, Peer producer)
        : swaps_(swaps), session_(session), producer_(producer) {}
    ~DirectSubmitAdapter() {
        if (queued_) swaps_.cancelLayer(queued_->reservation, producer_);
    }
    DirectSubmitAdapter(const DirectSubmitAdapter&) = delete;
    DirectSubmitAdapter& operator=(const DirectSubmitAdapter&) = delete;

    // Fixture-supported input. The raw pose, projection and bounds travel
    // with the reservation and remain available to the host.
    bool submit(const Eye (&eyes)[2]) {
        if (rejectedBatch_) return false;
        if (queued_ || !supported(eyes[0]) || !supported(eyes[1])) return rejectBatch();
        const auto reservation = swaps_.reserveLayer(session_, producer_,
                                                      {eyes[0].hTexture, eyes[1].hTexture});
        if (!reservation) return rejectBatch();
        queued_.emplace(QueuedLayer{*reservation, {eyes[0], eyes[1]}});
        return true;
    }

    std::optional<QueuedLayer> queuedLayer() const { return queued_; }

    // Dispatch this on the serialized callback path at Present (or end of
    // an abandoned batch). An asynchronous fence reply must never call it.
    bool endRejectedBatch() {
        return std::exchange(rejectedBatch_, false);
    }

    // The host verifies the real Present fence for this exact captured layer
    // before calling. A retry must refer to the same reservation.
    std::optional<FrameTicket> presentVerified(LayerReservation reservation, Release release,
                                                uint64_t uptimeCutoffNs = 0) {
        if (!queued_ || queued_->reservation != reservation) return std::nullopt;
        const auto ticket = swaps_.publishReserved(reservation, producer_, std::move(release), uptimeCutoffNs);
        if (ticket) queued_.reset();
        return ticket;
    }

    bool discard(LayerReservation reservation) {
        if (!queued_ || queued_->reservation != reservation) return false;
        const bool cancelled = swaps_.cancelLayer(reservation, producer_);
        queued_.reset();
        return cancelled;
    }

private:
    bool rejectBatch() {
        if (queued_) discard(queued_->reservation);
        rejectedBatch_ = true;
        return false;
    }

    static bool supported(const Eye& eye) {
        const auto& b = eye.bounds;
        return eye.hDepthTexture == INVALID_SHARED_TEXTURE_HANDLE &&
               b.uMin == 0.0f && b.vMin == 0.0f && b.uMax == 1.0f && b.vMax == 1.0f;
    }

    DirectSwapSets& swaps_;
    const Session session_;
    const Peer producer_;
    std::optional<QueuedLayer> queued_;
    bool rejectedBatch_ = false;
};

} // namespace pico::native_bridge
