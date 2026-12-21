#include "DirectSwapSets.hpp"

#import <IOSurface/IOSurface.h>

#include <algorithm>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

namespace pico::native_bridge {

struct DirectSwapSets::State {
    struct Slot {
        mach_port_t right = MACH_PORT_NULL;
        IOSurfaceID identity = 0;
        bool busy = false;

        ~Slot() {
            if (MACH_PORT_VALID(right)) mach_port_deallocate(mach_task_self(), right);
        }
        Slot() = default;
        Slot(const Slot&) = delete;
        Slot& operator=(const Slot&) = delete;
    };

    struct Set {
        std::array<Slot, 3> slots;
    };

    using Sets = std::map<TextureHandle, std::shared_ptr<Set>>;
    struct Location {
        std::shared_ptr<Set> set;
        size_t index;

        Slot& slot() const { return set->slots[index]; }
    };

    using Eyes = std::array<Location, 2>;
    struct Pending {
        LayerReservation reservation;
        Eyes eyes;
    };

    State(Session route, Peer owner, size_t capacity)
        : session(route), producer(owner), maxSets(capacity) {}

    bool accepts(Session route, Peer owner) const {
        return !closed && route == session && owner != 0 && owner == producer;
    }

    Sets::iterator containing(TextureHandle handle) {
        auto it = sets.upper_bound(handle);
        if (it == sets.begin()) return sets.end();
        --it;
        if (handle - it->first >= it->second->slots.size()) return sets.end();
        return it;
    }

    std::optional<Location> lookup(TextureHandle handle) {
        const auto it = containing(handle);
        if (it == sets.end()) return std::nullopt;
        return Location{it->second, static_cast<size_t>(handle - it->first)};
    }

    std::optional<Eyes> availableEyes(const std::array<TextureHandle, 2>& handles) {
        const auto left = lookup(handles[0]);
        const auto right = lookup(handles[1]);
        if (!left || !right || left->set == right->set || left->slot().busy || right->slot().busy) {
            return std::nullopt;
        }
        return Eyes{*left, *right};
    }

    bool acceptsPending(LayerReservation reservation, Peer owner) const {
        return accepts(reservation.session, owner) && pending && pending->reservation == reservation;
    }

    static void mark(const Eyes& eyes, bool busy) {
        for (const auto& eye : eyes) eye.slot().busy = busy;
    }

    // Called with the registry locked. The caller retains release until it has
    // unlocked, including when the lease rejects the publication.
    static std::optional<FrameTicket> publish(const std::shared_ptr<State>& state,
                                              StereoLeases& leases, const Eyes& eyes,
                                              const std::shared_ptr<Release>& release,
                                              uint64_t uptimeCutoffNs = 0) {
        if (state->lastFrame == std::numeric_limits<uint64_t>::max()) return std::nullopt;
        const FrameTicket ticket{state->session, state->lastFrame + 1};
        if (!leases.publish(ticket, state->producer, {eyes[0].slot().right, eyes[1].slot().right},
                [state, eyes, release](FrameTicket completed, ReleaseReason reason) {
                    {
                        std::lock_guard lock(state->mutex);
                        mark(eyes, false);
                    }
                    (*release)(completed, reason);
                }, uptimeCutoffNs)) return std::nullopt;

        mark(eyes, true);
        state->lastFrame = ticket.frame;
        return ticket;
    }

    bool containsSurface(IOSurfaceID identity) const {
        return std::any_of(sets.begin(), sets.end(), [&](const auto& entry) {
            const auto& slots = entry.second->slots;
            return std::any_of(slots.begin(), slots.end(), [&](const Slot& slot) {
                return slot.identity == identity;
            });
        });
    }

    std::mutex mutex;
    const Session session;
    const Peer producer;
    const size_t maxSets;
    bool closed = false;
    TextureHandle lastHandle = 0;
    uint64_t lastFrame = 0;
    uint64_t lastReservation = 0;
    std::optional<Pending> pending;
    Sets sets;
};

DirectSwapSets::DirectSwapSets(std::shared_ptr<StereoLeases> leases, Session session,
                               Peer producer, size_t maxSets)
    : leases_(std::move(leases)), state_(std::make_shared<State>(session, producer, maxSets)) {}

DirectSwapSets::~DirectSwapSets() {
    close();
}

std::optional<SwapHandles> DirectSwapSets::registerSet(Session session, Peer producer,
                                                      const std::array<mach_port_t, 3>& rights) {
    std::lock_guard lock(state_->mutex);
    if (!leases_ || !state_->accepts(session, producer) || state_->sets.size() >= state_->maxSets ||
        state_->lastHandle > std::numeric_limits<TextureHandle>::max() - rights.size()) {
        return std::nullopt;
    }

    auto set = std::make_shared<State::Set>();
    for (size_t index = 0; index < rights.size(); ++index) {
        const auto right = rights[index];
        if (!MACH_PORT_VALID(right) ||
            mach_port_mod_refs(mach_task_self(), right, MACH_PORT_RIGHT_SEND, 1) != KERN_SUCCESS) {
            return std::nullopt;
        }
        auto& slot = set->slots[index];
        slot.right = right;

        IOSurfaceRef surface = IOSurfaceLookupFromMachPort(slot.right);
        if (!surface) return std::nullopt;
        slot.identity = IOSurfaceGetID(surface);
        CFRelease(surface);
        const auto previousEnd = set->slots.begin() + index;
        if (state_->containsSurface(slot.identity) ||
            std::any_of(set->slots.begin(), previousEnd, [&](const State::Slot& previous) {
                return previous.identity == slot.identity;
            })) return std::nullopt;
    }

    const auto first = state_->lastHandle + 1;
    state_->sets.emplace(first, std::move(set));
    state_->lastHandle += rights.size();
    return SwapHandles{first, first + 1, first + 2};
}

bool DirectSwapSets::destroySet(Session session, Peer producer, TextureHandle handle) {
    std::lock_guard lock(state_->mutex);
    if (!state_->accepts(session, producer)) return false;
    auto set = state_->containing(handle);
    if (set == state_->sets.end()) return false;
    const auto& slots = set->second->slots;
    if (std::any_of(slots.begin(), slots.end(), [](const State::Slot& slot) { return slot.busy; })) {
        return false;
    }
    state_->sets.erase(set);
    return true;
}

std::optional<uint32_t> DirectSwapSets::nextIndex(Session session, Peer producer,
                                                 TextureHandle current) {
    std::lock_guard lock(state_->mutex);
    if (!state_->accepts(session, producer)) return std::nullopt;
    const auto location = state_->lookup(current);
    if (!location) return std::nullopt;
    const auto& slots = location->set->slots;
    for (size_t offset = 1; offset <= slots.size(); ++offset) {
        const auto candidate = (location->index + offset) % slots.size();
        if (!slots[candidate].busy) return static_cast<uint32_t>(candidate);
    }
    return std::nullopt;
}

std::optional<LayerReservation> DirectSwapSets::reserveLayer(Session session, Peer producer,
                                                             const std::array<TextureHandle, 2>& eyes) {
    std::lock_guard lock(state_->mutex);
    if (!leases_ || !state_->accepts(session, producer) || state_->pending ||
        state_->lastReservation == std::numeric_limits<uint64_t>::max()) return std::nullopt;
    const auto locations = state_->availableEyes(eyes);
    if (!locations) return std::nullopt;

    const LayerReservation reservation{session, ++state_->lastReservation};
    state_->pending.emplace(State::Pending{reservation, *locations});
    State::mark(*locations, true);
    return reservation;
}

std::optional<std::array<id<MTLTexture>, 2>> DirectSwapSets::producerTargets(
    LayerReservation reservation, Peer producer, id<MTLDevice> device,
    size_t width, size_t height) {
    std::lock_guard lock(state_->mutex);
    if (!state_->acceptsPending(reservation, producer)) return std::nullopt;

    std::array<id<MTLTexture>, 2> targets{};
    for (size_t eye = 0; eye < targets.size(); ++eye) {
        targets[eye] = detail::importEye(device, state_->pending->eyes[eye].slot().right,
                                         width, height, MTLTextureUsageRenderTarget);
        if (!targets[eye]) return std::nullopt;
    }
    return targets;
}

bool DirectSwapSets::cancelLayer(LayerReservation reservation, Peer producer) {
    std::lock_guard lock(state_->mutex);
    if (!state_->acceptsPending(reservation, producer)) return false;
    State::mark(state_->pending->eyes, false);
    state_->pending.reset();
    return true;
}

std::optional<FrameTicket> DirectSwapSets::publishReserved(LayerReservation reservation, Peer producer,
                                                           Release release, uint64_t uptimeCutoffNs) {
    if (!release) return std::nullopt;
    auto receipt = std::make_shared<Release>(std::move(release));
    std::lock_guard lock(state_->mutex);
    if (!leases_ || !state_->acceptsPending(reservation, producer)) return std::nullopt;
    const auto ticket = State::publish(state_, *leases_, state_->pending->eyes, receipt, uptimeCutoffNs);
    if (ticket) state_->pending.reset();
    return ticket;
}

std::optional<FrameTicket> DirectSwapSets::publishReady(Session session, Peer producer,
                                                       const std::array<TextureHandle, 2>& eyes,
                                                       Release release) {
    if (!release) return std::nullopt;
    auto receipt = std::make_shared<Release>(std::move(release));
    std::lock_guard lock(state_->mutex);
    if (!leases_ || !state_->accepts(session, producer)) return std::nullopt;
    const auto locations = state_->availableEyes(eyes);
    if (!locations) return std::nullopt;
    return State::publish(state_, *leases_, *locations, receipt);
}

void DirectSwapSets::close() {
    {
        std::lock_guard lock(state_->mutex);
        if (state_->closed) return;
        state_->closed = true;
        state_->pending.reset();
        // Acquired or pending lease callbacks retain their registered sets.
        state_->sets.clear();
    }
    if (leases_) leases_->close(state_->session);
}

} // namespace pico::native_bridge
