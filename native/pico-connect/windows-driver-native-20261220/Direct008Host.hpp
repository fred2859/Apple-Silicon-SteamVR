#pragma once

#include "DirectStereoProducer.hpp"

namespace pico::native_bridge {

// Serialized Direct008 host boundary for an already-authorized native route.
// The broker still owns callback dispatch and the public Present sync binding.
class Direct008Host {
public:
    using Eye = DirectSubmitAdapter::Eye;
    using EncodeEye = std::function<bool(id<MTLCommandBuffer>, id<MTLTexture>)>;

    static std::unique_ptr<Direct008Host> open(std::shared_ptr<StereoLeases> leases,
                                               id<MTLCommandQueue> producerQueue, Route route,
                                               Peer producer, Peer consumer, size_t width,
                                               size_t height, size_t maxSets) {
        if (!leases || !producerQueue || !maxSets) return {};
        const auto session = leases->open(route, producer, consumer, width, height);
        if (!session) return {};
        try {
            auto host = std::unique_ptr<Direct008Host>(new Direct008Host(
                leases, producerQueue, *session, producer, consumer, width, height, maxSets));
            if (!host->gate_.connected()) return {};
            return host;
        } catch (...) {
            leases->close(*session);
            throw;
        }
    }

    ~Direct008Host() { closeAndPollDrained(); }
    Direct008Host(const Direct008Host&) = delete;
    Direct008Host& operator=(const Direct008Host&) = delete;

    Session session() const { return session_; }

    std::optional<SwapHandles> registerSet(const std::array<mach_port_t, 3>& rights) {
        if (closing_) return std::nullopt;
        for (const auto right : rights) {
            if (!detail::importEye(device_, right, width_, height_, MTLTextureUsageRenderTarget)) return std::nullopt;
        }
        return swaps_->registerSet(session_, producerPeer_, rights);
    }

    bool destroySet(TextureHandle member) {
        return !closing_ && swaps_->destroySet(session_, producerPeer_, member);
    }

    std::optional<uint32_t> nextIndex(TextureHandle current) {
        if (closing_) return std::nullopt;
        return swaps_->nextIndex(session_, producerPeer_, current);
    }

    void abortUnstarted() {
        if (closing_ || inFlight_) return;
        adapter_.endRejectedBatch();
        if (auto layer = adapter_.queuedLayer()) adapter_.discard(layer->reservation);
    }
    bool submitLayer(const Eye (&eyes)[2]) {
        // A second SubmitLayer during an in-flight Present would discard the
        // adapter's existing reservation and expose a still-writable slot.
        return !closing_ && !inFlight_ && adapter_.submit(eyes);
    }

    std::optional<DirectPresentGate::Fence> beginPresent(const EncodeEye& left,
                                                        const EncodeEye& right,
                                                        DirectStereoProducer::Completion notify = {}) {
        if (closing_ || inFlight_ || adapter_.endRejectedBatch() || !left || !right) return std::nullopt;
        const auto layer = adapter_.queuedLayer();
        if (!layer) return std::nullopt;
        const auto fence = gate_.arm(layer->reservation);
        if (!fence) return std::nullopt;
        const auto targets = swaps_->producerTargets(layer->reservation, producerPeer_, device_, width_, height_);
        if (!targets) return std::nullopt;

        const auto submitted = renderer_.submit(*fence,
            [&](id<MTLCommandBuffer> buffer) { return left(buffer, (*targets)[0]); },
            [&](id<MTLCommandBuffer> buffer) { return right(buffer, (*targets)[1]); },
            swaps_, std::move(notify));
        if (!submitted) return std::nullopt;
        inFlight_ = Present{*fence, submitted};
        return fence;
    }

    std::optional<DirectPresentGate::PublishedLayer> pollPresent(DirectPresentGate::Fence fence,
                                                                Release release) {
        if (closing_ || !inFlight_ || inFlight_->fence != fence || inFlight_->cutoff) return std::nullopt;
        const auto status = inFlight_->submission->status();
        if (status == DirectStereoProducer::Status::gpuFailed) closeAndPollDrained();
        if (status != DirectStereoProducer::Status::ready) return std::nullopt;

        auto published = gate_.tryPresent(fence, std::move(release));
        if (published) inFlight_.reset();
        return published;
    }

    // Drop an obsolete, unpublished frame when the consumer is backed up.
    // Once the producer has finished, both slots can return to the swap sets.
    bool discardPresent(DirectPresentGate::Fence fence) {
        if (closing_ || !inFlight_ || inFlight_->fence != fence ||
            inFlight_->submission->status() != DirectStereoProducer::Status::ready) return false;
        if (!gate_.discardReady(fence)) return false;
        inFlight_.reset();
        return true;
    }

    enum class Outcome { pending, published, expired, rejected, failed, cancelled };
    struct Dispatch {
        Outcome outcome;
        std::optional<DirectPresentGate::PublishedLayer> layer;
    };

    // Serialized broker poll. Both timestamps use the broker's monotonic
    // clock. The first cutoff binds to this fence, including across retries.
    Dispatch dispatchPresent(DirectPresentGate::Fence fence, uint64_t nowNs,
                             uint64_t cutoffNs, const Release& release) {
        return dispatch(fence, nowNs, cutoffNs, release, false);
    }

    // Real uptime also gates the lease's commit after texture import.
    Dispatch dispatchBefore(DirectPresentGate::Fence fence, uint64_t cutoffNs,
                            const Release& release) {
        return dispatch(fence, brokerUptimeNs(), cutoffNs, release, true);
    }

private:
    Dispatch dispatch(DirectPresentGate::Fence fence, uint64_t nowNs,
                      uint64_t cutoffNs, const Release& release, bool useUptime) {
        if (closing_ || !inFlight_ || inFlight_->fence != fence || !release ||
            !cutoffNs || (inFlight_->cutoff && inFlight_->cutoff != cutoffNs))
            return {Outcome::rejected, {}};
        inFlight_->cutoff = cutoffNs;
        inFlight_->expired |= nowNs >= cutoffNs;
        const auto status = inFlight_->submission->status();
        if (status == DirectStereoProducer::Status::gpuFailed) {
            closeAndPollDrained();
            return {Outcome::failed, {}};
        }
        if (status != DirectStereoProducer::Status::ready) return {Outcome::pending, {}};
        if (inFlight_->expired)
            return {discardPresent(fence) ? Outcome::expired : Outcome::pending, {}};
        auto layer = gate_.tryPresent(fence, release, useUptime ? cutoffNs : 0);
        if (!layer && useUptime && brokerUptimeNs() >= cutoffNs) {
            inFlight_->expired = true;
            return {discardPresent(fence) ? Outcome::expired : Outcome::pending, {}};
        }
        if (!layer) return {Outcome::pending, {}};
        inFlight_.reset();
        return {Outcome::published, std::move(layer)};
    }

public:
    bool consume(FrameTicket ticket, const Encode& encode) {
        return !closing_ && ticket.session == session_ && leases_->consume(ticket, consumerPeer_, encode);
    }

    // Stop new callbacks immediately and leave producer-owned slots pinned
    // until the GPU has finished. The same lease store also gates a reopen
    // while consumer work from the old generation is still active. Callbacks
    // must tolerate asynchronous cancellation and must not reenter this host.
    bool closeAndPollDrained() {
        closing_ = true;
        if (!renderer_.closeAndPollDrained()) return false;
        swaps_->close();
        inFlight_.reset();
        return leases_->drained(session_);
    }

private:
    struct Present {
        DirectPresentGate::Fence fence;
        std::shared_ptr<const DirectStereoProducer::Submission> submission;
        uint64_t cutoff = 0;
        bool expired = false;
    };

    Direct008Host(std::shared_ptr<StereoLeases> leases, id<MTLCommandQueue> producerQueue,
                  Session session, Peer producer, Peer consumer, size_t width,
                  size_t height, size_t maxSets)
        : leases_(std::move(leases)), device_(producerQueue.device), session_(session),
          producerPeer_(producer), consumerPeer_(consumer), width_(width), height_(height),
          swaps_(std::make_shared<DirectSwapSets>(leases_, session_, producerPeer_, maxSets)),
          adapter_(*swaps_, session_, producerPeer_), renderer_(session_, producerQueue),
          gate_(adapter_, device_, renderer_.eventHandle()) {}

    std::shared_ptr<StereoLeases> leases_;
    id<MTLDevice> device_;
    const Session session_;
    const Peer producerPeer_;
    const Peer consumerPeer_;
    const size_t width_;
    const size_t height_;
    std::shared_ptr<DirectSwapSets> swaps_;
    DirectSubmitAdapter adapter_;
    DirectStereoProducer renderer_;
    DirectPresentGate gate_;
    std::optional<Present> inFlight_;
    bool closing_ = false;
};

} // namespace pico::native_bridge
