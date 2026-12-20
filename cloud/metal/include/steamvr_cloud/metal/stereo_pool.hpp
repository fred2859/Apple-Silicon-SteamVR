#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <mutex>
#include <optional>

#include <steamvr_cloud/core/service.hpp>

namespace steamvr_cloud::metal {

inline constexpr std::uint32_t max_slots = 16;
inline constexpr std::uint32_t max_dimension = 8192;
inline constexpr std::size_t max_eye_bytes = 128 * 1024 * 1024;
inline constexpr std::size_t max_pool_bytes = 512 * 1024 * 1024;

struct PoolKey {
    SessionId session{};
    Epoch epoch{};
    Revision revision{};
    std::uint64_t device_registry_id{};

    bool operator==(const PoolKey&) const = default;
};

struct Geometry {
    std::uint32_t width{};
    std::uint32_t height{};
    std::uint32_t row_bytes{};

    [[nodiscard]] bool valid() const noexcept;
    bool operator==(const Geometry&) const = default;
};

struct Timeline {
    std::uint64_t ready{};
    std::uint64_t retired{};

    bool operator==(const Timeline&) const = default;
};

// Each slot and direction has a separate range and starts at its base.
inline constexpr std::uint64_t timeline_span = std::uint64_t{1} << 56;

[[nodiscard]] constexpr Timeline timeline_base(std::uint32_t slot) noexcept {
    return {(2 * std::uint64_t{slot} + 1) * timeline_span,
            (2 * std::uint64_t{slot} + 2) * timeline_span};
}

struct SlotRegistration {
    PoolKey pool{};
    std::uint32_t slot{};
    Geometry geometry{};
    std::array<std::uint32_t, 2> surface_ids{};
    std::array<std::size_t, 2> allocation_bytes{};
    Timeline initial{};
};

struct Frame {
    PoolKey pool{};
    std::uint64_t id{};
    HostNs target_ns{};
    std::uint64_t pose_sequence{};
    std::uint32_t slot{};
    Timeline values{};

    bool operator==(const Frame&) const = default;
};

enum class Error : std::uint8_t {
    none,
    invalid_pool,
    invalid_registration,
    duplicate_surface,
    invalid_frame,
    wrong_phase,
    busy,
    pending,
    timeline_mismatch,
    timeline_exhausted,
    gpu_failure,
    device_lost,
    quarantined,
    service_failure,
};

enum class GpuResult : std::uint8_t { pending, completed, failed, device_removed };
enum class Failure : std::uint8_t {
    route_revoked,
    peer_lost,
    timeout,
    bad_event,
    gpu_error,
    device_removed,
    invalid_output,
    service,
};
enum class Phase : std::uint8_t { available, reserved, submitted, ready, reading, output_owned, retired };

struct SlotSnapshot {
    Phase phase;
    bool quarantined;
    std::optional<Frame> frame;
};

struct Reservation {
    Error error;
    Frame frame{};
};

// The route owner holds this pool beside its core Service, invalidates it on
// scope loss and registers fresh storage for replacements. GPU observations
// come from the authorized producer and compositor, never from elapsed time.
class StereoPool {
public:
    StereoPool(core::Service& service, core::Service::RouteGrant grant, PoolKey key,
               std::uint32_t slots);

    [[nodiscard]] Error register_slot(const SlotRegistration& registration);
    [[nodiscard]] Reservation reserve(std::uint64_t frame_id, HostNs target_ns,
                                      std::uint64_t pose_sequence);
    [[nodiscard]] Error submit(const Frame& frame, Timeline observed);
    [[nodiscard]] Error complete_producer(const Frame& frame, GpuResult result, Timeline observed);
    [[nodiscard]] Error claim_reader(const Frame& frame, Timeline observed);
    [[nodiscard]] Error complete_reader(const Frame& frame, GpuResult result, Timeline observed);
    [[nodiscard]] Error release_output(const Frame& frame, Timeline observed);

    void invalidate(Failure cause);
    [[nodiscard]] std::optional<Failure> failure() const;
    [[nodiscard]] std::optional<SlotSnapshot> inspect(std::uint32_t slot) const;

private:
    struct Slot {
        std::optional<SlotRegistration> registration;
        std::optional<Frame> frame;
        Timeline last_completed;
        Phase phase{Phase::available};
        core::Service::ProducerLease producer;
        core::Service::ReaderLease reader;
    };

    [[nodiscard]] Slot* find(const Frame& frame);
    [[nodiscard]] Error verify_completion(GpuResult result, Timeline observed, Timeline expected);
    [[nodiscard]] Error service_result(core::ServiceError error);
    [[nodiscard]] Error check_timeline(Timeline observed, Timeline expected);
    void check_route();
    void seal(Failure cause);

    core::Service& service_;
    const core::Service::RouteGrant grant_;
    const PoolKey key_;
    const std::uint32_t capacity_;
    const bool valid_;
    mutable std::mutex mutex_;
    std::optional<Failure> failure_;
    std::size_t registered_bytes_{};
    std::uint32_t registered_slots_{};
    std::uint64_t last_frame_id_{};
    std::array<Slot, max_slots> slots_{};
};

} // namespace steamvr_cloud::metal
