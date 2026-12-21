#pragma once

#include "StereoLeases.hpp"

namespace pico::native_bridge {

using TextureHandle = uint64_t;
using SwapHandles = std::array<TextureHandle, 3>;

struct LayerReservation {
    Session session;
    uint64_t sequence;
    bool operator==(const LayerReservation&) const = default;
};

// Connects host-side Direct008 swap texture handles to a single StereoLeases
// session. The host supplies the session and peer captured with each callback.
class DirectSwapSets {
public:
    DirectSwapSets(std::shared_ptr<StereoLeases> leases, Session session,
                   Peer producer, size_t maxSets);
    ~DirectSwapSets();
    DirectSwapSets(const DirectSwapSets&) = delete;
    DirectSwapSets& operator=(const DirectSwapSets&) = delete;

    // Borrowed rights from the authenticated producer connection. On success
    // the registry takes its own send-right references for the life of the set.
    std::optional<SwapHandles> registerSet(Session session, Peer producer,
                                            const std::array<mach_port_t, 3>& rights);
    bool destroySet(Session session, Peer producer, TextureHandle handle);
    std::optional<uint32_t> nextIndex(Session session, Peer producer, TextureHandle current);

    // Pin one supported stereo layer from SubmitLayer until its Present is
    // accepted or discarded. A failed publish leaves the reservation pinned.
    std::optional<LayerReservation> reserveLayer(Session session, Peer producer,
                                                const std::array<TextureHandle, 2>& eyes);
    bool cancelLayer(LayerReservation reservation, Peer producer);
    std::optional<FrameTicket> publishReserved(LayerReservation reservation, Peer producer,
                                               Release release, uint64_t uptimeCutoffNs = 0);

    // Call only for a supported stereo layer after validating its Present fence.
    // This boundary deals with the texture lifetime. It leaves layer metadata
    // and actual OpenVR callback results to the host.
    std::optional<FrameTicket> publishReady(Session session, Peer producer,
                                            const std::array<TextureHandle, 2>& eyes,
                                            Release release);
    void close();

private:
    friend class Direct008Host;
    std::optional<std::array<id<MTLTexture>, 2>> producerTargets(
        LayerReservation reservation, Peer producer, id<MTLDevice> device,
        size_t width, size_t height);

    struct State;
    std::shared_ptr<StereoLeases> leases_;
    std::shared_ptr<State> state_;
};

} // namespace pico::native_bridge
