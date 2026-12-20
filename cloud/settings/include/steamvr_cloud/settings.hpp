#pragma once

#include <steamvr_cloud/contracts.hpp>

#include <array>
#include <cstdint>
#include <mutex>
#include <optional>
#include <string>

namespace steamvr_cloud::settings {

struct Scope {
    Route route{};
    SessionId session{};
    Epoch epoch{};

    friend bool operator==(const Scope&, const Scope&) = default;
};

enum class RefreshOwner : std::uint8_t {
    index_runtime,
    pico_os,
    steamvr,
};

struct ConfirmedRefresh {
    Scope scope;
    Rate hz;
    Revision revision{};
};

// A reduced rational. Zero is represented as 0/1.
struct Ratio {
    std::uint64_t numerator{};
    std::uint64_t denominator{1};

    friend bool operator==(const Ratio&, const Ratio&) = default;
};

struct DivisorPreference {
    std::uint32_t divisor{1};
    Revision revision{};

    friend bool operator==(const DivisorPreference&, const DivisorPreference&) = default;
};

enum class CommitResult : std::uint8_t { committed, conflict, unavailable };

class DivisorStore {
public:
    virtual ~DivisorStore() = default;

    // Compare and replace the entire record atomically. A failed transaction
    // leaves the stored record untouched. Implementations must not reenter Settings.
    virtual CommitResult commit(DivisorPreference expected, DivisorPreference next) noexcept = 0;
};

struct CollisionChoice {
    std::uint32_t divisor{};
    Ratio hz;
};

// Render exact numeric labels, using an exact fraction for recurring decimals.
[[nodiscard]] std::optional<std::string> format_hz(Ratio hz);

struct ViewModel {
    std::optional<Scope> active_scope;
    std::optional<ConfirmedRefresh> refresh;
    std::optional<ConfirmedRefresh> pending_refresh;
    bool refresh_locked{};
    bool advanced_visible{};
    DivisorPreference effective;
    std::optional<DivisorPreference> pending;
    std::optional<std::array<CollisionChoice, 4>> advanced_choices;
    std::optional<Ratio> collision_hz;
    std::optional<Ratio> collision_interval_seconds;
};

enum class DivisorEdit : std::uint8_t {
    staged,
    unchanged,
    stale_scope,
    no_confirmed_refresh,
    advanced_hidden,
    invalid_divisor,
    stale_revision,
    busy,
    revision_exhausted,
};

enum class DivisorBoundary : std::uint8_t {
    applied,
    nothing_pending,
    store_conflict,
    store_unavailable,
};

enum class RefreshBoundary : std::uint8_t { applied, nothing_pending, restart_required };

struct BoundaryResult {
    bool scope_matches{};
    RefreshBoundary refresh{RefreshBoundary::nothing_pending};
    DivisorBoundary divisor{DivisorBoundary::nothing_pending};
};

struct PoseTime {
    Scope scope;
    Rate visual_hz;
    Revision refresh_revision{};
    HostNs predicted_ns{};
};

struct CollisionTarget {
    HostNs whole_ns{};
    Ratio fractional_ns;
};

struct CollisionPublication {
    PoseTime pose;
    DivisorPreference effective;
    std::uint64_t steps{};
    Ratio debt_seconds;
    Ratio interval_seconds;
    // The paired controller sample uses this target, then successive fixed
    // intervals for any other steps in the same publication.
    std::optional<CollisionTarget> first_step_target;
};

enum class PoseStatus : std::uint8_t { accepted, mismatched_refresh, nonincreasing, step_overflow };

struct PoseResult {
    PoseStatus status;
    std::optional<CollisionPublication> publication;
};

class Settings final {
public:
    // Supply the validated store record at startup. A legacy divisor can be
    // loaded as revision zero. The store's lifetime must cover this instance.
    explicit Settings(DivisorStore& store, DivisorPreference loaded = {});

    // Session and epoch are nonzero. Epochs strictly increase across routes.
    [[nodiscard]] bool attach(Scope scope, bool refresh_locked = false);
    // The initial rate activates the session. Subsequent revisions are staged
    // until a simulation boundary or require a new session when locked.
    [[nodiscard]] bool confirm_refresh(Scope scope, RefreshOwner owner, Rate hz, Revision revision);
    [[nodiscard]] bool lose_authority(Scope scope);
    [[nodiscard]] bool detach(Scope scope);

    void set_advanced_visible(bool visible);
    [[nodiscard]] ViewModel view() const;
    [[nodiscard]] DivisorEdit stage_divisor(Scope scope, Revision expected, std::uint32_t divisor);
    // Call on the simulation thread between updates. Fresh timing and its
    // collision interval become visible together. Actual changes reset debt.
    [[nodiscard]] BoundaryResult apply_at_simulation_boundary(Scope scope);

    // Receives timing metadata only. The tracking data stays on its own path.
    [[nodiscard]] PoseResult submit_pose(PoseTime pose);
    [[nodiscard]] std::optional<CollisionPublication> publication() const;

private:
    void clear_session_state();
    DivisorBoundary commit_pending_divisor();

    DivisorStore& store_;
    mutable std::mutex mutex_;
    DivisorPreference effective_;
    std::optional<DivisorPreference> pending_;
    bool advanced_visible_{};
    std::optional<Epoch> last_epoch_;
    std::optional<Scope> active_scope_;
    std::optional<ConfirmedRefresh> refresh_;
    std::optional<ConfirmedRefresh> pending_refresh_;
    bool refresh_locked_{};
    std::optional<HostNs> last_predicted_ns_;
    std::uint64_t debt_units_{};
    std::optional<CollisionPublication> publication_;
};

} // namespace steamvr_cloud::settings
