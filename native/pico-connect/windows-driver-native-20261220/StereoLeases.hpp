#pragma once

#import <Metal/Metal.h>
#include <array>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <time.h>

namespace pico::native_bridge {

// Local broker and lease admission share the same clock. A vendor or display
// timestamp requires an independently verified conversion before use here.
inline uint64_t brokerUptimeNs() noexcept {
    return clock_gettime_nsec_np(CLOCK_UPTIME_RAW);
}

// Obtain Peer from the broker's authenticated connection, never from a message field.
// The broker assigns a different connection identity on reconnect, including PID reuse.
using Peer = uint64_t;
enum class Route { physicalPico, indexViaPico };

struct Session {
    Route route;
    uint64_t generation;
    std::array<uint8_t, 16> brokerInstance;
    bool operator==(const Session&) const = default;
};

struct FrameTicket {
    Session session;
    uint64_t frame;
    bool operator==(const FrameTicket&) const = default;
};

enum class ReleaseReason { consumed, cancelled, consumerFailed };
using Release = std::function<void(FrameTicket, ReleaseReason)>;

// A trusted native encoder records commands into the supplied buffer and closes all
// encoders before returning. It must leave commit to StereoLeases.
using Encode = std::function<bool(id<MTLCommandBuffer>, id<MTLTexture>, id<MTLTexture>)>;

namespace detail {
id<MTLTexture> importEye(id<MTLDevice> device, mach_port_t right, size_t width,
                         size_t height, MTLTextureUsage usage);
}

class StereoLeases {
public:
    StereoLeases(id<MTLCommandQueue> queue, size_t capacity);
    ~StereoLeases();
    StereoLeases(const StereoLeases&) = delete;
    StereoLeases& operator=(const StereoLeases&) = delete;

    std::optional<Session> open(Route route, Peer producer, Peer consumer,
                                size_t width, size_t height);
    bool close(Session session);
    bool drained(Session session) const;

    // Called only after the ingress broker verifies producer GPU completion. The
    // Mach send rights are borrowed during this call and must come from that peer.
    // The release callback must not throw. It can run on the Metal completion queue.
    bool publish(FrameTicket ticket, Peer producer, const std::array<mach_port_t, 2>& rights,
                 Release release, uint64_t uptimeCutoffNs = 0);
    bool consume(FrameTicket ticket, Peer consumer, const Encode& encode);

private:
    struct State;
    std::shared_ptr<State> state_;
};

} // namespace pico::native_bridge
