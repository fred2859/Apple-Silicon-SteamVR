#include <steamvr_cloud/cadence.hpp>
#include <steamvr_cloud/settings.hpp>

#include <array>
#include <cstdint>
#include <cstdlib>
#include <iostream>
#include <limits>
#include <numeric>
#include <stdexcept>
#include <thread>

namespace {

using namespace steamvr_cloud;
using namespace steamvr_cloud::settings;

#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { \
        std::cerr << __FILE__ << ':' << __LINE__ << ": " << #__VA_ARGS__ << '\n'; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

constexpr Scope native{Route::index_native, 1, 1};
constexpr Scope external{Route::index_pico_external, 2, 2};
constexpr Scope physical{Route::pico_physical, 3, 3};
constexpr Rate fractional_hz{8991, 100};
constexpr HostNs ns_per_second = 1'000'000'000;

class MemoryStore final : public DivisorStore {
public:
    explicit MemoryStore(DivisorPreference saved = {}) : record(saved) {}

    CommitResult commit(DivisorPreference expected, DivisorPreference next) noexcept override {
        ++commits;
        if (write_result != CommitResult::committed) {
            return write_result;
        }
        if (record != expected) {
            return CommitResult::conflict;
        }
        record = next;
        return CommitResult::committed;
    }

    DivisorPreference record;
    CommitResult write_result{CommitResult::committed};
    int commits{};
};

CollisionPublication accepted(Settings& settings, Scope scope, Rate hz, Revision revision, HostNs stamp) {
    const auto result = settings.submit_pose({scope, hz, revision, stamp});
    CHECK(result.status == PoseStatus::accepted);
    CHECK(result.publication);
    CHECK(result.publication->pose.predicted_ns == stamp);
    CHECK(result.publication->pose.visual_hz.numerator == hz.numerator);
    CHECK(result.publication->pose.visual_hz.denominator == hz.denominator);
    return *result.publication;
}

// settings_oracle: session-owner refresh, exact options, advanced visibility.
// The native design gives the three-route mapping and 144 Hz acceptance values.
void confirmed_refresh_and_advanced_view() {
    MemoryStore store;
    Settings settings(store);
    settings.set_advanced_visible(true);
    CHECK(!settings.view().advanced_choices);
    CHECK(!settings.view().collision_interval_seconds);
    CHECK(!settings.attach({static_cast<Route>(255), 1, 1}));
    CHECK(!settings.attach({native.route, 0, 1}));
    CHECK(!settings.attach({native.route, 1, 0}));
    CHECK(!settings.confirm_refresh(native, RefreshOwner::index_runtime, {144, 1}, 10));
    CHECK(settings.attach(native));
    CHECK(settings.stage_divisor(native, 0, 2) == DivisorEdit::no_confirmed_refresh);
    CHECK(!settings.confirm_refresh(native, RefreshOwner::steamvr, {144, 1}, 10));
    CHECK(!settings.confirm_refresh(native, RefreshOwner::index_runtime, {144, 0}, 10));
    CHECK(!settings.confirm_refresh({native.route, 99, native.epoch}, RefreshOwner::index_runtime, {144, 1}, 10));
    CHECK(settings.confirm_refresh(native, RefreshOwner::index_runtime, {288, 2}, 10));
    const auto view = settings.view();
    CHECK(view.refresh->hz.numerator == 144);
    CHECK(view.refresh->hz.denominator == 1);
    CHECK(view.collision_hz == Ratio{144, 1});
    CHECK(view.collision_interval_seconds == Ratio{1, 144});
    CHECK(view.advanced_choices);
    constexpr std::array rates{144u, 72u, 48u, 36u};
    for (std::size_t index = 0; index < rates.size(); ++index) {
        CHECK((*view.advanced_choices)[index].hz == Ratio{rates[index], 1});
        CHECK((*view.advanced_choices)[index].divisor == index + 1);
    }
    settings.set_advanced_visible(false);
    CHECK(!settings.view().advanced_choices);
    CHECK(settings.view().collision_hz == Ratio{144, 1});
    CHECK(settings.stage_divisor(native, 0, 3) == DivisorEdit::advanced_hidden);

    CHECK(settings.attach(external));
    CHECK(!settings.view().refresh);
    CHECK(!settings.detach(native));
    CHECK(!settings.confirm_refresh(native, RefreshOwner::index_runtime, {144, 1}, 99));
    CHECK(!settings.confirm_refresh(external, RefreshOwner::index_runtime, fractional_hz, 1));
    CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, fractional_hz, 1));
    settings.set_advanced_visible(true);
    CHECK((*settings.view().advanced_choices)[2].hz == Ratio{2997, 100});
    CHECK((*settings.view().advanced_choices)[3].hz == Ratio{8991, 400});
    CHECK(format_hz((*settings.view().advanced_choices)[0].hz) == "89.91 Hz");
    CHECK(format_hz((*settings.view().advanced_choices)[3].hz) == "22.4775 Hz");
    CHECK(format_hz({80, 3}) == "80/3 Hz");
    CHECK(format_hz({144, 1}) == "144 Hz");
    CHECK(!format_hz({144, 0}));

    CHECK(settings.attach(physical));
    CHECK(!settings.view().refresh);
    CHECK(!settings.confirm_refresh(physical, RefreshOwner::steamvr, {90, 1}, 1));
    CHECK(settings.confirm_refresh(physical, RefreshOwner::pico_os, {90, 1}, 1));
    CHECK(settings.detach(physical));
    CHECK(!settings.view().advanced_choices);
    CHECK(!settings.attach(physical));
}

// Native design: acknowledge H and dependent physics at one boundary, and keep
// a locked external H effective until a newer session confirms its own rate.
void rate_revision_and_lock() {
    MemoryStore store;
    Settings settings(store);
    CHECK(settings.attach(external, true));
    CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, {72, 1}, 10));
    CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, {144, 2}, 10));
    CHECK(!settings.confirm_refresh(external, RefreshOwner::steamvr, {90, 1}, 10));
    CHECK(accepted(settings, external, {72, 1}, 10, 0).steps == 0);
    CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, {90, 1}, 11));
    CHECK(settings.apply_at_simulation_boundary(external).refresh == RefreshBoundary::restart_required);
    CHECK(settings.view().refresh_locked);
    CHECK(settings.view().refresh->revision == 10);
    CHECK(settings.view().pending_refresh->revision == 11);
    CHECK(settings.view().collision_interval_seconds == Ratio{1, 72});
    CHECK(settings.submit_pose({external, {90, 1}, 11, 5'000'000}).status == PoseStatus::mismatched_refresh);
    CHECK(accepted(settings, external, {72, 1}, 10, 5'000'000).debt_seconds == Ratio{1, 200});

    const Scope renewed{external.route, external.session + 1, external.epoch + 1};
    CHECK(settings.attach(renewed));
    CHECK(!settings.view().pending_refresh);
    CHECK(!settings.view().collision_interval_seconds);
    CHECK(!settings.publication());
    CHECK(settings.confirm_refresh(renewed, RefreshOwner::steamvr, {90, 1}, 1));
    CHECK(accepted(settings, renewed, {90, 1}, 1, 0).steps == 0);
    CHECK(accepted(settings, renewed, {90, 1}, 1, 5'000'000).debt_seconds == Ratio{1, 200});

    settings.set_advanced_visible(true);
    CHECK(settings.stage_divisor(renewed, 0, 4) == DivisorEdit::staged);
    CHECK(settings.confirm_refresh(renewed, RefreshOwner::steamvr, {120, 1}, 2));
    CHECK(settings.confirm_refresh(renewed, RefreshOwner::steamvr, fractional_hz, 3));
    CHECK(!settings.confirm_refresh(renewed, RefreshOwner::steamvr, {120, 1}, 2));
    CHECK(!settings.confirm_refresh(renewed, RefreshOwner::steamvr, {120, 1}, 3));
    CHECK(settings.view().collision_interval_seconds == Ratio{1, 90});
    CHECK(settings.view().effective == DivisorPreference{1, 0});
    CHECK(settings.view().pending_refresh->revision == 3);
    CHECK(!settings.apply_at_simulation_boundary(external).scope_matches);
    CHECK(store.commits == 0);
    const auto boundary = settings.apply_at_simulation_boundary(renewed);
    CHECK(boundary.scope_matches);
    CHECK(boundary.refresh == RefreshBoundary::applied);
    CHECK(boundary.divisor == DivisorBoundary::applied);
    const auto view = settings.view();
    CHECK(view.refresh->revision == 3);
    CHECK(view.effective == DivisorPreference{4, 1});
    CHECK(view.collision_interval_seconds == Ratio{400, 8991});
    CHECK(!view.pending_refresh && !view.pending);
    CHECK(!settings.publication());
    CHECK(settings.submit_pose({renewed, {90, 1}, 1, 9'000'000}).status == PoseStatus::mismatched_refresh);
    CHECK(settings.submit_pose({renewed, fractional_hz, 3, 5'000'000}).status == PoseStatus::nonincreasing);
    CHECK(accepted(settings, renewed, fractional_hz, 3, 6'000'000).debt_seconds == Ratio{1, 1000});
    CHECK(settings.confirm_refresh(renewed, RefreshOwner::steamvr, {17982, 200}, 3));
    CHECK(!settings.view().pending_refresh);
    CHECK(settings.publication());
}

// Native design: save one divisor record, retain it when the panel closes and
// roll back any failed write without altering the effective collision clock.
void divisor_transaction_and_rollback() {
    const DivisorPreference loaded{1, 7};
    MemoryStore store(loaded);
    Settings settings(store, store.record);
    CHECK(settings.attach(native));
    CHECK(settings.confirm_refresh(native, RefreshOwner::index_runtime, {80, 1}, 1));
    settings.set_advanced_visible(true);
    CHECK(settings.stage_divisor(native, 6, 2) == DivisorEdit::stale_revision);
    for (const auto invalid : {0u, 5u, 257u, std::numeric_limits<std::uint32_t>::max()}) {
        CHECK(settings.stage_divisor(native, 7, invalid) == DivisorEdit::invalid_divisor);
    }
    CHECK(settings.stage_divisor(native, 7, 1) == DivisorEdit::unchanged);
    CHECK(accepted(settings, native, {80, 1}, 1, 0).steps == 0);
    CHECK(accepted(settings, native, {80, 1}, 1, 6'250'000).debt_seconds == Ratio{1, 160});
    CHECK(settings.stage_divisor(native, 7, 2) == DivisorEdit::staged);
    CHECK(settings.stage_divisor(native, 7, 2) == DivisorEdit::staged);
    CHECK(settings.stage_divisor(native, 7, 3) == DivisorEdit::busy);
    CHECK(store.record == loaded && store.commits == 0);
    CHECK(settings.view().pending == DivisorPreference{2, 8});
    store.write_result = CommitResult::unavailable;
    CHECK(settings.apply_at_simulation_boundary(native).divisor == DivisorBoundary::store_unavailable);
    CHECK(!settings.view().pending);
    CHECK(store.record == loaded);
    CHECK(settings.view().effective == loaded);
    CHECK(settings.publication()->debt_seconds == Ratio{1, 160});
    CHECK(accepted(settings, native, {80, 1}, 1, 12'500'000).steps == 1);

    store.write_result = CommitResult::conflict;
    CHECK(settings.stage_divisor(native, 7, 2) == DivisorEdit::staged);
    CHECK(settings.apply_at_simulation_boundary(native).divisor == DivisorBoundary::store_conflict);
    CHECK(store.record == loaded);
    CHECK(settings.publication()->steps == 1);

    store.write_result = CommitResult::committed;
    CHECK(settings.stage_divisor(native, 7, 2) == DivisorEdit::staged);
    settings.set_advanced_visible(false);
    CHECK(settings.apply_at_simulation_boundary(native).divisor == DivisorBoundary::applied);
    CHECK(settings.apply_at_simulation_boundary(native).divisor == DivisorBoundary::nothing_pending);
    CHECK(!settings.view().advanced_choices);
    CHECK(store.record == DivisorPreference{2, 8});
    CHECK(settings.view().effective == store.record);
    CHECK(settings.view().collision_interval_seconds == Ratio{1, 40});
    CHECK(!settings.publication());
    CHECK(accepted(settings, native, {80, 1}, 1, 37'499'999).steps == 0);
    CHECK(accepted(settings, native, {80, 1}, 1, 37'500'000).steps == 1);

    Settings restarted(store, store.record);
    CHECK(restarted.view().effective == DivisorPreference{2, 8});
    bool invalid_rejected = false;
    try {
        Settings invalid(store, {0, 0});
    } catch (const std::invalid_argument&) {
        invalid_rejected = true;
    }
    CHECK(invalid_rejected);
    Settings exhausted(store, {2, std::numeric_limits<Revision>::max()});
    CHECK(exhausted.attach(native));
    CHECK(exhausted.confirm_refresh(native, RefreshOwner::index_runtime, {90, 1}, 1));
    exhausted.set_advanced_visible(true);
    CHECK(exhausted.stage_divisor(native, exhausted.view().effective.revision, 3) == DivisorEdit::revision_exhausted);
}

void concurrent_edits_share_one_revision() {
    MemoryStore store;
    Settings settings(store);
    CHECK(settings.attach(native));
    CHECK(settings.confirm_refresh(native, RefreshOwner::index_runtime, {90, 1}, 1));
    settings.set_advanced_visible(true);
    DivisorEdit first{};
    DivisorEdit second{};
    std::thread ui_a([&] { first = settings.stage_divisor(native, 0, 2); });
    std::thread ui_b([&] { second = settings.stage_divisor(native, 0, 3); });
    ui_a.join();
    ui_b.join();
    CHECK((first == DivisorEdit::staged && second == DivisorEdit::busy)
        || (first == DivisorEdit::busy && second == DivisorEdit::staged));
    CHECK(settings.apply_at_simulation_boundary(native).divisor == DivisorBoundary::applied);
    CHECK(store.record == DivisorPreference{first == DivisorEdit::staged ? 2u : 3u, 1});
    CHECK(store.commits == 1);
}

// session_timing: distinct visual and pose cadences, d=1..4, and phase debt.
// These fixtures express the Python Fraction sample schedule in whole host ns.
void collision_steps_follow_visual_rate() {
    constexpr std::array cadence_pairs{std::array{72u, 90u}, std::array{90u, 72u}};
    for (const auto [display_hz, pose_hz] : cadence_pairs) {
        for (const auto divisor : {1u, 2u, 3u, 4u}) {
            MemoryStore store({divisor, 0});
            Settings settings(store, store.record);
            CHECK(settings.attach(external));
            CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, {display_hz, 1}, 1));
            CHECK(settings.submit_pose({external, {pose_hz, 1}, 1, 0}).status == PoseStatus::mismatched_refresh);
            CHECK(!settings.publication());
            const auto seed = accepted(settings, external, {display_hz, 1}, 1, 0);
            CHECK(seed.steps == 0 && !seed.first_step_target);
            std::uint64_t total_steps = 0;
            for (unsigned index = 1; index <= pose_hz / 6; ++index) {
                const HostNs elapsed = index * ns_per_second / pose_hz;
                const auto result = accepted(settings, external, {display_hz, 1}, 1, elapsed);
                const auto interval_units = divisor * ns_per_second;
                const auto expected_step_count = elapsed * display_hz / interval_units;
                total_steps += result.steps;
                CHECK(total_steps == expected_step_count);
                const auto debt_units = elapsed * display_hz - total_steps * interval_units;
                const auto units_per_sec = ns_per_second * display_hz;
                const auto gcd = std::gcd(debt_units, units_per_sec);
                CHECK(result.debt_seconds == Ratio{debt_units / gcd, units_per_sec / gcd});
            }
        }
    }
}

// session_timing: irregular timestamps at the exact visual rate 89.91 Hz,
// duplicate/mismatched samples, immediate renewal and authority-loss invalidation.
void fractional_targets_and_invalidation() {
    MemoryStore store({2, 0});
    Settings settings(store, store.record);
    CHECK(settings.attach(external));
    CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, fractional_hz, 1));
    CHECK(accepted(settings, external, {17982, 200}, 1, 0).steps == 0);
    CHECK(accepted(settings, external, fractional_hz, 1, 22'244'466).steps == 0);
    CHECK(settings.submit_pose({external, fractional_hz, 1, 22'244'466}).status == PoseStatus::nonincreasing);
    CHECK(settings.submit_pose({external, fractional_hz, 1, 22'244'465}).status == PoseStatus::nonincreasing);
    CHECK(settings.submit_pose({physical, fractional_hz, 1, 80'000'000}).status == PoseStatus::mismatched_refresh);
    CHECK(settings.submit_pose({external, fractional_hz, 2, 80'000'000}).status == PoseStatus::mismatched_refresh);
    CHECK(settings.publication()->pose.predicted_ns == 22'244'466);
    const auto first = accepted(settings, external, fractional_hz, 1, 22'244'467);
    CHECK(first.steps == 1);
    CHECK(first.debt_seconds == Ratio{2797, 8'991'000'000'000});
    CHECK(first.interval_seconds == Ratio{200, 8991});
    CHECK(first.first_step_target);
    CHECK(first.first_step_target->whole_ns == 22'244'466);
    CHECK(first.first_step_target->fractional_ns == Ratio{6194, 8991});
    const auto multiple = accepted(settings, external, fractional_hz, 1, 75'000'000);
    CHECK(multiple.steps == 2);
    CHECK(multiple.debt_seconds == Ratio{991, 119880});
    CHECK(multiple.first_step_target->whole_ns == 44'488'933);
    CHECK(multiple.first_step_target->fractional_ns == Ratio{3397, 8991});
    settings.set_advanced_visible(true);
    CHECK(settings.stage_divisor(external, 0, 4) == DivisorEdit::staged);
    CHECK(settings.confirm_refresh(external, RefreshOwner::steamvr, {90, 1}, 2));
    CHECK(settings.lose_authority(external));
    CHECK(!settings.view().pending && !settings.view().pending_refresh && !settings.publication());
    CHECK(!settings.attach(external));
    const Scope renewal{external.route, external.session, external.epoch + 1};
    CHECK(settings.attach(renewal));
    CHECK(!settings.view().refresh);
    CHECK(settings.confirm_refresh(renewal, RefreshOwner::steamvr, fractional_hz, 1));
    CHECK(settings.submit_pose({external, fractional_hz, 1, 80'000'000}).status == PoseStatus::mismatched_refresh);
    CHECK(accepted(settings, renewal, fractional_hz, 1, 0).debt_seconds == Ratio{0, 1});
}

void full_width_exact_arithmetic() {
    constexpr auto max_rate_field = std::numeric_limits<std::uint32_t>::max();
    constexpr auto max_time = std::numeric_limits<HostNs>::max();
    MemoryStore large_interval_store({4, 0});
    Settings large_interval(large_interval_store, large_interval_store.record);
    CHECK(large_interval.attach(external));
    CHECK(large_interval.confirm_refresh(external, RefreshOwner::steamvr, {1, max_rate_field}, 1));
    CHECK(large_interval.view().collision_hz == Ratio{1, 17'179'869'180});
    CHECK(accepted(large_interval, external, {1, max_rate_field}, 1, 0).steps == 0);
    const auto end = accepted(large_interval, external, {1, max_rate_field}, 1, max_time);
    CHECK(end.steps == 1);
    CHECK(end.first_step_target->whole_ns == 17'179'869'180'000'000'000ull);
    CHECK(end.first_step_target->fractional_ns == Ratio{});

    MemoryStore high_rate_store;
    Settings high_rate(high_rate_store);
    CHECK(high_rate.attach(external));
    CHECK(high_rate.confirm_refresh(external, RefreshOwner::steamvr, {max_rate_field, 1}, 1));
    CHECK(accepted(high_rate, external, {max_rate_field, 1}, 1, 0).steps == 0);
    CHECK(high_rate.submit_pose({external, {max_rate_field, 1}, 1, max_time}).status == PoseStatus::step_overflow);
    CHECK(high_rate.publication()->pose.predicted_ns == 0);
    const auto steps = accepted(high_rate, external, {max_rate_field, 1}, 1, 1);
    CHECK(steps.steps == 4);
    CHECK(steps.first_step_target->whole_ns == 0);
    CHECK(steps.first_step_target->fractional_ns == Ratio{200'000'000, 858'993'459});
}

// Native design: Always-On at 144 Hz and independence from the collision divisor.
void smoothing_policy_is_independent_of_physics_and_lock() {
    const ConfirmedRefresh refresh{native, {144, 1}, 1};
    constexpr std::array real{72u, 72u, 48u, 36u};
    constexpr std::array synthetic{72u, 72u, 96u, 108u};
    for (std::uint32_t throttle = 1; throttle <= real.size(); ++throttle) {
        const auto plan = plan_cadence(refresh, {throttle, SmoothingMode::always_on});
        CHECK(plan && plan->always_on);
        CHECK(plan->always_on->real_frame_divisor == (throttle == 1 ? 2 : throttle));
        CHECK(plan->throttle_setting_cap_hz == Ratio{144 / throttle, 1});
        CHECK(plan->always_on->planned_real_hz == Ratio{real[throttle - 1], 1});
        CHECK(plan->always_on->planned_synthetic_hz == Ratio{synthetic[throttle - 1], 1});
        CHECK(plan->full_rate_policy == FullRatePolicy::always_on_synthetic);
    }
    for (const auto mode : {SmoothingMode::global, SmoothingMode::force_on_adaptive, SmoothingMode::off}) {
        const auto throttle_only = plan_cadence(refresh, {2, mode});
        CHECK(throttle_only && !throttle_only->always_on);
        CHECK(throttle_only->throttle_setting_cap_hz == Ratio{72, 1});
        CHECK(throttle_only->full_rate_policy == FullRatePolicy::application_throttled);
        const auto full_rate = plan_cadence(refresh, {1, mode});
        CHECK(full_rate->full_rate_policy == FullRatePolicy::trace_required);
    }
    CHECK(!plan_cadence(refresh, {0, SmoothingMode::always_on}));
    CHECK(!plan_cadence(refresh, {5, SmoothingMode::off}));
    CHECK(!plan_cadence(refresh, {1, static_cast<SmoothingMode>(255)}));
    CHECK(!plan_cadence({native, {144, 0}, 1}, {}));
    const auto fractional = plan_cadence({external, fractional_hz, 1}, {4, SmoothingMode::always_on});
    CHECK(fractional->always_on->planned_real_hz == Ratio{8991, 400});
    CHECK(fractional->always_on->planned_synthetic_hz == Ratio{26973, 400});

    MemoryStore store({4, 1});
    Settings physics(store, store.record);
    CHECK(physics.attach(native));
    CHECK(physics.confirm_refresh(native, RefreshOwner::index_runtime, {144, 1}, 1));
    CHECK(physics.view().collision_interval_seconds == Ratio{1, 36});
    const auto plan = plan_cadence(*physics.view().refresh, {1, SmoothingMode::off});
    CHECK(plan->throttle_setting_cap_hz == Ratio{144, 1});
    CHECK(physics.view().collision_interval_seconds == Ratio{1, 36});
}

} // namespace

int main() {
    confirmed_refresh_and_advanced_view();
    rate_revision_and_lock();
    divisor_transaction_and_rollback();
    concurrent_edits_share_one_revision();
    collision_steps_follow_visual_rate();
    fractional_targets_and_invalidation();
    full_width_exact_arithmetic();
    smoothing_policy_is_independent_of_physics_and_lock();
    std::cout << "8 settings and cadence cases passed\n";
}
