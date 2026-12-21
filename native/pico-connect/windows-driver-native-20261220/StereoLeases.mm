#include "StereoLeases.hpp"

#import <IOSurface/IOSurface.h>
#include <uuid/uuid.h>
#include <algorithm>
#include <limits>
#include <map>
#include <mutex>
#include <utility>

namespace pico::native_bridge {
namespace detail {
constexpr OSType bgra = 0x42475241;

id<MTLTexture> importEye(id<MTLDevice> device, mach_port_t right, size_t width,
                         size_t height, MTLTextureUsage usage) {
    if (!MACH_PORT_VALID(right)) return nil;
    IOSurfaceRef surface = IOSurfaceLookupFromMachPort(right);
    if (!surface) return nil;

    id<MTLTexture> texture = nil;
    const size_t row = IOSurfaceGetBytesPerRow(surface);
    if (IOSurfaceGetWidth(surface) == width && IOSurfaceGetHeight(surface) == height &&
        IOSurfaceGetPixelFormat(surface) == bgra && IOSurfaceGetPlaneCount(surface) == 0 &&
        IOSurfaceGetBytesPerElement(surface) == 4 && row >= width * 4 &&
        IOSurfaceGetAllocSize(surface) / row >= height) {
        MTLTextureDescriptor* desc =
            [MTLTextureDescriptor texture2DDescriptorWithPixelFormat:MTLPixelFormatBGRA8Unorm
                                                              width:width height:height mipmapped:NO];
        desc.storageMode = MTLStorageModeShared;
        desc.usage = usage;
        texture = [device newTextureWithDescriptor:desc iosurface:surface plane:0];
    }
    CFRelease(surface);
    return texture;
}
} // namespace detail

struct StereoLeases::State {
    struct Active {
        Session session;
        Peer producer;
        Peer consumer;
        size_t width;
        size_t height;
        uint64_t lastFrame = 0;
    };

    struct Frame {
        FrameTicket ticket;
        Release release;
        std::array<IOSurfaceID, 2> identities{};
        std::array<id<MTLTexture>, 2> eyes{};
        bool acquired = false;
    };

    State(id<MTLCommandQueue> commandQueue, size_t frameCapacity)
        : queue(commandQueue), capacity(frameCapacity) {
        uuid_generate_random(instance.data());
    }

    void finish(FrameTicket ticket, ReleaseReason reason) {
        Release release;
        {
            std::lock_guard lock(mutex);
            const auto frame = frames.find(ticket.frame);
            if (frame == frames.end() || frame->second.ticket != ticket ||
                !frame->second.acquired) return;
            if (!active || active->session != ticket.session) reason = ReleaseReason::cancelled;
            release = std::move(frame->second.release);
            frames.erase(frame);
        }
        release(ticket, reason);
    }

    bool close(Session session) {
        std::map<uint64_t, Frame> pending;
        {
            std::lock_guard lock(mutex);
            if (!active || active->session != session) return false;
            active.reset();
            auto frame = frames.begin();
            while (frame != frames.end()) {
                if (frame->second.acquired) {
                    ++frame;
                    continue;
                }
                pending.insert(frames.extract(frame++));
            }
        }
        for (auto& [number, frame] : pending) {
            frame.eyes = {};
            frame.release(frame.ticket, ReleaseReason::cancelled);
        }
        return true;
    }

    std::mutex mutex;
    id<MTLCommandQueue> queue;
    const size_t capacity;
    std::array<uint8_t, 16> instance{};
    uint64_t generation = 0;
    std::optional<Active> active;
    std::map<uint64_t, Frame> frames;
};

StereoLeases::StereoLeases(id<MTLCommandQueue> queue, size_t capacity)
    : state_(std::make_shared<State>(queue, capacity)) {}

StereoLeases::~StereoLeases() {
    std::optional<Session> session;
    {
        std::lock_guard lock(state_->mutex);
        if (state_->active) session = state_->active->session;
    }
    if (session) state_->close(*session);
}

std::optional<Session> StereoLeases::open(Route route, Peer producer, Peer consumer,
                                         size_t width, size_t height) {
    std::lock_guard lock(state_->mutex);
    if (!state_->queue || !state_->capacity || !producer || !consumer || !width || !height ||
        width > std::numeric_limits<size_t>::max() / 4 || state_->active ||
        !state_->frames.empty() || state_->generation == std::numeric_limits<uint64_t>::max()) {
        return std::nullopt;
    }
    Session session{route, ++state_->generation, state_->instance};
    state_->active = State::Active{session, producer, consumer, width, height};
    return session;
}

bool StereoLeases::close(Session session) {
    return state_->close(session);
}

bool StereoLeases::drained(Session session) const {
    std::lock_guard lock(state_->mutex);
    if (state_->active && state_->active->session == session) return false;
    return std::none_of(state_->frames.begin(), state_->frames.end(), [&](const auto& entry) {
        return entry.second.ticket.session == session;
    });
}

bool StereoLeases::publish(FrameTicket ticket, Peer producer,
                           const std::array<mach_port_t, 2>& rights, Release release,
                           uint64_t uptimeCutoffNs) {
    std::lock_guard lock(state_->mutex);
    const auto& active = state_->active;
    if (!active || active->session != ticket.session || producer != active->producer ||
        ticket.frame <= active->lastFrame || state_->frames.size() >= state_->capacity ||
        !release) return false;

    State::Frame frame{ticket, std::move(release)};
    for (size_t eye = 0; eye < frame.eyes.size(); ++eye) {
        frame.eyes[eye] = detail::importEye(state_->queue.device, rights[eye], active->width,
                                            active->height, MTLTextureUsageShaderRead);
        if (!frame.eyes[eye]) return false;
        frame.identities[eye] = IOSurfaceGetID(frame.eyes[eye].iosurface);
    }
    if (frame.identities[0] == frame.identities[1]) return false;
    for (const auto& [number, existing] : state_->frames) {
        if (std::any_of(existing.identities.begin(), existing.identities.end(),
                        [&](IOSurfaceID id) {
                            return id == frame.identities[0] || id == frame.identities[1];
                        })) return false;
    }
    state_->frames.emplace(ticket.frame, std::move(frame));
    // IOSurface import and allocation may have crossed the exclusive cutoff.
    // Decide under the lease lock before making the ticket visible. A refused
    // admission neither advances the sequence nor transfers release ownership.
    if (uptimeCutoffNs && brokerUptimeNs() >= uptimeCutoffNs) {
        state_->frames.erase(ticket.frame);
        return false;
    }
    state_->active->lastFrame = ticket.frame;
    return true;
}

bool StereoLeases::consume(FrameTicket ticket, Peer consumer, const Encode& encode) {
    auto state = state_;
    std::array<id<MTLTexture>, 2> eyes;
    {
        std::lock_guard lock(state->mutex);
        const auto frame = state->frames.find(ticket.frame);
        if (!state->active || state->active->session != ticket.session ||
            state->active->consumer != consumer || frame == state->frames.end() ||
            frame->second.acquired || !encode) return false;
        frame->second.acquired = true;
        eyes = frame->second.eyes;
    }

    id<MTLCommandBuffer> command = [state->queue commandBuffer];
    bool encoded = false;
    try {
        encoded = command && encode(command, eyes[0], eyes[1]);
    } catch (...) {
        // The trusted encoder leaves the command uncommitted on every exit path.
    }
    eyes = {};
    if (!encoded) {
        command = nil;
        state->finish(ticket, ReleaseReason::consumerFailed);
        return false;
    }

    [command addCompletedHandler:^(id<MTLCommandBuffer> completed) {
        const auto reason = completed.status == MTLCommandBufferStatusCompleted
            ? ReleaseReason::consumed : ReleaseReason::consumerFailed;
        state->finish(ticket, reason);
    }];
    [command commit];
    return true;
}

} // namespace pico::native_bridge
