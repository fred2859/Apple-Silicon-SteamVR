#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <vector>

#include <steamvr_cloud/core/wire.hpp>

namespace steamvr_cloud::core {

enum class ServicePhase : std::uint8_t {
    stopped,
    starting,
    negotiating,
    devices_ready,
    display_ready,
    running,
    draining,
};

enum class ServiceError : std::uint8_t {
    none,
    wrong_phase,
    invalid_session,
    stale_epoch,
    invalid_devices,
    invalid_grant,
    malformed_pose,
    pose_identity_mismatch,
    non_increasing_sequence,
    queue_full,
    queue_empty,
    slots_busy,
    invalid_reader_count,
    invalid_lease,
    invalid_slot,
    submission_sequence_exhausted,
};

enum class SlotPhase : std::uint8_t {
    free,
    producer_writing,
    submitted,
    reading,
    output_owned,
    retired,
};

struct Session {
    SessionId id{};
    Epoch epoch{};
    Route route{};
};

struct SlotStatus {
    SlotPhase phase{};
    bool quarantined{};
};

template <typename Value>
struct ServiceResult {
    ServiceError error{};
    Value value{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == ServiceError::none;
    }
};

// One service coordinates one active route. Lifecycle, queue and lease operations
// are serialized together. The service can be called from distinct threads.
class Service {
    struct SlotKey {
        std::size_t slot{};
    };

public:
    using DeviceId = std::uint32_t;
    static constexpr std::size_t max_devices = 64;
    static constexpr std::size_t max_readers_per_slot = 8;

    class RouteGrant {
    public:
        RouteGrant() = default;
        [[nodiscard]] std::optional<Session> session() const noexcept {
            if (session_) {
                return *session_;
            }
            return std::nullopt;
        }

    private:
        friend class Service;
        explicit RouteGrant(const std::shared_ptr<const Session>& session) : session_(session) {}
        std::shared_ptr<const Session> session_;
    };

    class ProducerLease {
    public:
        ProducerLease() = default;
        [[nodiscard]] std::optional<std::size_t> slot() const noexcept {
            if (key_) {
                return key_->slot;
            }
            return std::nullopt;
        }

    private:
        friend class Service;
        explicit ProducerLease(const std::shared_ptr<const SlotKey>& key) : key_(key) {}
        std::shared_ptr<const SlotKey> key_;
    };

    class ReaderLease {
    public:
        ReaderLease() = default;
        [[nodiscard]] std::optional<std::size_t> slot() const noexcept {
            if (key_) {
                return key_->slot;
            }
            return std::nullopt;
        }

    private:
        friend class Service;
        ReaderLease(const std::shared_ptr<const SlotKey>& key, std::size_t reader)
            : key_(key), reader_(reader) {}
        std::shared_ptr<const SlotKey> key_;
        std::size_t reader_{};
    };

    explicit Service(std::size_t pose_capacity, std::size_t stereo_slots);

    [[nodiscard]] ServicePhase phase() const;
    [[nodiscard]] ServiceError start(Session session);
    [[nodiscard]] ServiceError begin_negotiation(Epoch epoch);
    [[nodiscard]] ServiceError mark_devices_ready(Epoch epoch, std::span<const DeviceId> devices);
    [[nodiscard]] ServiceResult<std::vector<DeviceId>> discover_devices(Epoch epoch) const;
    [[nodiscard]] ServiceError mark_display_ready(Epoch epoch);
    [[nodiscard]] ServiceError run(Epoch epoch);
    [[nodiscard]] ServiceResult<RouteGrant> route_grant(Epoch epoch) const;

    // Stop new work, then permit queued pose reads and terminal lease receipts.
    [[nodiscard]] ServiceError begin_drain(Epoch epoch);
    // Drop any remaining pose bytes; quarantine occupied slots before revocation.
    [[nodiscard]] ServiceError finish_drain(Epoch epoch);

    [[nodiscard]] ServiceError enqueue_pose(const RouteGrant& grant, std::span<const std::byte> bytes);
    [[nodiscard]] ServiceResult<PoseBytes> dequeue_pose(const RouteGrant& grant);

    [[nodiscard]] ServiceResult<ProducerLease> reserve_slot(const RouteGrant& grant);
    [[nodiscard]] ServiceError submit_slot(
        const RouteGrant& grant, const ProducerLease& lease, std::size_t reader_count);
    [[nodiscard]] ServiceError supersede_unclaimed_slot(
        const RouteGrant& grant, const ProducerLease& older, const ProducerLease& replacement);
    [[nodiscard]] ServiceError complete_producer(const ProducerLease& lease);
    [[nodiscard]] ServiceError discard_producer(const ProducerLease& lease);
    [[nodiscard]] ServiceResult<ReaderLease> claim_read(
        const RouteGrant& grant, const ProducerLease& producer);
    [[nodiscard]] ServiceError complete_read(const ReaderLease& lease);
    [[nodiscard]] ServiceError discard_read(const ReaderLease& lease);
    [[nodiscard]] ServiceError release_output(const ReaderLease& lease);
    [[nodiscard]] ServiceResult<SlotStatus> slot_status(std::size_t slot) const;

private:
    enum class ReaderPhase : std::uint8_t { unused, reading, output_owned, finished };

    struct Slot {
        SlotPhase phase{SlotPhase::free};
        std::shared_ptr<const SlotKey> key;
        bool producer_pending{};
        std::uint64_t submission_sequence{};
        std::size_t reader_limit{};
        std::size_t claimed{};
        std::array<ReaderPhase, max_readers_per_slot> readers{};

        [[nodiscard]] bool has_live_access() const;
        void update_read_phase();
    };

    [[nodiscard]] bool matches_epoch(Epoch epoch) const noexcept;
    [[nodiscard]] bool matches_grant(const RouteGrant& grant) const noexcept;
    [[nodiscard]] ServiceError transition(Epoch epoch, ServicePhase from, ServicePhase to);
    [[nodiscard]] Slot* find_slot(const std::shared_ptr<const SlotKey>& key);
    [[nodiscard]] ServiceError finish_read(const ReaderLease& lease, ReaderPhase next);

    mutable std::mutex lock_;
    ServicePhase phase_{ServicePhase::stopped};
    Epoch latest_epoch_{};
    std::shared_ptr<const Session> active_;
    std::vector<DeviceId> devices_;
    std::vector<PoseBytes> queue_;
    std::size_t head_{};
    std::size_t count_{};
    std::uint64_t last_sequence_{};
    std::uint64_t submission_sequence_{};
    std::vector<Slot> slots_;
};

} // namespace steamvr_cloud::core
