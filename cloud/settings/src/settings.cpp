#include <steamvr_cloud/cadence.hpp>

#include <algorithm>
#include <limits>
#include <numeric>
#include <stdexcept>

namespace steamvr_cloud::settings {
namespace {

constexpr std::uint32_t first_divisor = 1;
constexpr std::uint32_t last_divisor = 4;
constexpr std::uint64_t ns_per_second = 1'000'000'000;

bool valid_collision_divisor(std::uint32_t divisor) {
    return divisor >= first_divisor && divisor <= last_divisor;
}

std::optional<RefreshOwner> required_owner(Route route) {
    switch (route) {
    case Route::index_native:
        return RefreshOwner::index_runtime;
    case Route::pico_physical:
        return RefreshOwner::pico_os;
    case Route::index_pico_external:
        return RefreshOwner::steamvr;
    }
    return std::nullopt;
}

bool valid_scope(Scope scope) {
    return scope.session != 0 && scope.epoch != 0 && required_owner(scope.route).has_value();
}

Rate normalize(Rate rate) {
    const auto gcd = std::gcd(rate.numerator, rate.denominator);
    return {rate.numerator / gcd, rate.denominator / gcd};
}

bool equivalent(Rate first, Rate second) {
    return first.valid() && second.valid()
        && std::uint64_t{first.numerator} * second.denominator
            == std::uint64_t{second.numerator} * first.denominator;
}

Ratio reduced(std::uint64_t numerator, std::uint64_t denominator) {
    const auto gcd = std::gcd(numerator, denominator);
    return {numerator / gcd, denominator / gcd};
}

Ratio divided_rate(Rate rate, std::uint32_t divisor) {
    return reduced(rate.numerator, std::uint64_t{rate.denominator} * divisor);
}

} // namespace

std::optional<std::string> format_hz(Ratio hz) {
    if (hz.numerator == 0 || hz.denominator == 0) {
        return std::nullopt;
    }
    hz = reduced(hz.numerator, hz.denominator);
    auto divisor = hz.denominator;
    while (divisor % 2 == 0) {
        divisor /= 2;
    }
    while (divisor % 5 == 0) {
        divisor /= 5;
    }
    if (divisor != 1) {
        return std::to_string(hz.numerator) + '/' + std::to_string(hz.denominator) + " Hz";
    }
    auto label = std::to_string(hz.numerator / hz.denominator);
    auto remainder = hz.numerator % hz.denominator;
    if (remainder != 0) {
        label.push_back('.');
        while (remainder != 0) {
            const auto tenths = __uint128_t{remainder} * 10;
            const auto digit = static_cast<unsigned>(tenths / hz.denominator);
            label.push_back(static_cast<char>('0' + digit));
            remainder = static_cast<std::uint64_t>(tenths % hz.denominator);
        }
    }
    return label + " Hz";
}

Settings::Settings(DivisorStore& store, DivisorPreference loaded)
    : store_(store), effective_(loaded) {
    if (!valid_collision_divisor(loaded.divisor)) {
        throw std::invalid_argument("collision divisor must be between 1 and 4");
    }
}

bool Settings::attach(Scope scope, bool refresh_locked) {
    const std::lock_guard lock(mutex_);
    if (!valid_scope(scope) || (last_epoch_ && scope.epoch <= *last_epoch_)) {
        return false;
    }
    clear_session_state();
    active_scope_ = scope;
    last_epoch_ = scope.epoch;
    refresh_locked_ = refresh_locked;
    return true;
}

bool Settings::confirm_refresh(Scope scope, RefreshOwner owner, Rate hz, Revision revision) {
    const std::lock_guard lock(mutex_);
    if (active_scope_ != scope || required_owner(scope.route) != owner || !hz.valid()) {
        return false;
    }
    const ConfirmedRefresh confirmation{scope, normalize(hz), revision};
    if (!refresh_) {
        refresh_ = confirmation;
        return true;
    }
    const auto& latest = pending_refresh_ ? *pending_refresh_ : *refresh_;
    if (revision <= latest.revision) {
        return revision == latest.revision && equivalent(latest.hz, hz);
    }
    pending_refresh_ = confirmation;
    return true;
}

bool Settings::lose_authority(Scope scope) {
    const std::lock_guard lock(mutex_);
    if (active_scope_ != scope) {
        return false;
    }
    clear_session_state();
    return true;
}

bool Settings::detach(Scope scope) {
    return lose_authority(scope);
}

void Settings::clear_session_state() {
    active_scope_.reset();
    refresh_.reset();
    pending_refresh_.reset();
    refresh_locked_ = false;
    pending_.reset();
    last_predicted_ns_.reset();
    publication_.reset();
    debt_units_ = 0;
}

void Settings::set_advanced_visible(bool visible) {
    const std::lock_guard lock(mutex_);
    advanced_visible_ = visible;
}

ViewModel Settings::view() const {
    const std::lock_guard lock(mutex_);
    ViewModel model{};
    model.active_scope = active_scope_;
    model.refresh = refresh_;
    model.pending_refresh = pending_refresh_;
    model.refresh_locked = refresh_locked_;
    model.advanced_visible = advanced_visible_;
    model.effective = effective_;
    model.pending = pending_;
    if (refresh_) {
        const Rate hz = refresh_->hz;
        model.collision_hz = divided_rate(hz, effective_.divisor);
        model.collision_interval_seconds = Ratio{
            model.collision_hz->denominator, model.collision_hz->numerator,
        };
        if (advanced_visible_) {
            auto& choices = model.advanced_choices.emplace();
            for (std::uint32_t divisor = first_divisor; divisor <= last_divisor; ++divisor) {
                choices[divisor - first_divisor] = {divisor, divided_rate(hz, divisor)};
            }
        }
    }
    return model;
}

DivisorEdit Settings::stage_divisor(Scope scope, Revision expected, std::uint32_t divisor) {
    const std::lock_guard lock(mutex_);
    if (active_scope_ != scope) {
        return DivisorEdit::stale_scope;
    }
    if (!refresh_) {
        return DivisorEdit::no_confirmed_refresh;
    }
    if (!advanced_visible_) {
        return DivisorEdit::advanced_hidden;
    }
    if (!valid_collision_divisor(divisor)) {
        return DivisorEdit::invalid_divisor;
    }
    if (expected != effective_.revision) {
        return DivisorEdit::stale_revision;
    }
    if (pending_) {
        return pending_->divisor == divisor ? DivisorEdit::staged : DivisorEdit::busy;
    }
    if (effective_.divisor == divisor) {
        return DivisorEdit::unchanged;
    }
    if (expected == std::numeric_limits<Revision>::max()) {
        return DivisorEdit::revision_exhausted;
    }
    pending_ = DivisorPreference{divisor, expected + 1};
    return DivisorEdit::staged;
}

BoundaryResult Settings::apply_at_simulation_boundary(Scope scope) {
    const std::lock_guard lock(mutex_);
    if (active_scope_ != scope) {
        return {};
    }
    BoundaryResult result{.scope_matches = true};
    result.divisor = commit_pending_divisor();
    bool rate_changed = false;
    if (pending_refresh_) {
        rate_changed = !equivalent(refresh_->hz, pending_refresh_->hz);
        if (rate_changed && refresh_locked_) {
            result.refresh = RefreshBoundary::restart_required;
            rate_changed = false;
        } else {
            refresh_ = pending_refresh_;
            pending_refresh_.reset();
            result.refresh = RefreshBoundary::applied;
        }
    }
    if (rate_changed || result.divisor == DivisorBoundary::applied) {
        debt_units_ = 0;
    }
    if (result.refresh == RefreshBoundary::applied || result.divisor == DivisorBoundary::applied) {
        publication_.reset();
    }
    return result;
}

DivisorBoundary Settings::commit_pending_divisor() {
    if (!pending_) {
        return DivisorBoundary::nothing_pending;
    }
    const DivisorPreference next = *pending_;
    pending_.reset();
    switch (store_.commit(effective_, next)) {
    case CommitResult::committed:
        effective_ = next;
        return DivisorBoundary::applied;
    case CommitResult::conflict:
        return DivisorBoundary::store_conflict;
    case CommitResult::unavailable:
        return DivisorBoundary::store_unavailable;
    }
    return DivisorBoundary::store_unavailable;
}

PoseResult Settings::submit_pose(PoseTime pose) {
    const std::lock_guard lock(mutex_);
    if (!refresh_ || refresh_->scope != pose.scope || refresh_->revision != pose.refresh_revision
        || !equivalent(refresh_->hz, pose.visual_hz)) {
        return {PoseStatus::mismatched_refresh, std::nullopt};
    }
    if (last_predicted_ns_ && pose.predicted_ns <= *last_predicted_ns_) {
        return {PoseStatus::nonincreasing, std::nullopt};
    }

    // Measure time in 1/H_numerator nanoseconds. Elapsed time needs up to
    // 96 bits in these units. The interval (4 * uint32_max * 10^9) fits in 64.
    const Rate hz = refresh_->hz;
    const auto interval_units = std::uint64_t{effective_.divisor} * hz.denominator * ns_per_second;
    std::uint64_t steps = 0;
    std::uint64_t debt = 0;
    std::optional<CollisionTarget> first_step_target;
    if (last_predicted_ns_) {
        const auto elapsed_ns = pose.predicted_ns - *last_predicted_ns_;
        const auto elapsed_units = __uint128_t{elapsed_ns} * hz.numerator + debt_units_;
        const auto whole_intervals = elapsed_units / interval_units;
        if (whole_intervals > std::numeric_limits<std::uint64_t>::max()) {
            return {PoseStatus::step_overflow, std::nullopt};
        }
        steps = static_cast<std::uint64_t>(whole_intervals);
        debt = static_cast<std::uint64_t>(elapsed_units % interval_units);
        if (steps != 0) {
            const auto back_units = elapsed_units - interval_units;
            const auto back_whole_ns = static_cast<HostNs>(back_units / hz.numerator);
            const auto back_fraction = static_cast<std::uint32_t>(back_units % hz.numerator);
            const auto whole_ns = pose.predicted_ns - back_whole_ns;
            first_step_target = back_fraction == 0
                ? CollisionTarget{whole_ns, {}}
                : CollisionTarget{whole_ns - 1, reduced(hz.numerator - back_fraction, hz.numerator)};
        }
    }
    last_predicted_ns_ = pose.predicted_ns;
    debt_units_ = debt;
    publication_ = CollisionPublication{
        pose, effective_, steps, reduced(debt, std::uint64_t{hz.numerator} * ns_per_second),
        reduced(std::uint64_t{effective_.divisor} * hz.denominator, hz.numerator), first_step_target,
    };
    return {PoseStatus::accepted, publication_};
}

std::optional<CollisionPublication> Settings::publication() const {
    const std::lock_guard lock(mutex_);
    return publication_;
}

std::optional<CadencePlan> plan_cadence(ConfirmedRefresh refresh, CadenceRequest request) {
    const auto throttle = request.application_throttle_divisor;
    if (!valid_scope(refresh.scope) || !refresh.hz.valid() || throttle < 1 || throttle > 4) {
        return std::nullopt;
    }
    switch (request.smoothing) {
    case SmoothingMode::global:
    case SmoothingMode::force_on_adaptive:
    case SmoothingMode::off:
    case SmoothingMode::always_on:
        break;
    default:
        return std::nullopt;
    }

    CadencePlan plan{
        refresh, request.smoothing, divided_rate(refresh.hz, throttle), std::nullopt,
        throttle == 1 ? FullRatePolicy::trace_required : FullRatePolicy::application_throttled,
    };
    if (request.smoothing == SmoothingMode::always_on) {
        const auto divisor = std::max(2u, throttle);
        const auto hz = refresh.hz;
        plan.always_on = AlwaysOnCadence{
            divisor, divided_rate(hz, divisor),
            reduced(std::uint64_t{hz.numerator} * (divisor - 1), std::uint64_t{hz.denominator} * divisor),
        };
        plan.full_rate_policy = FullRatePolicy::always_on_synthetic;
    }
    return plan;
}

} // namespace steamvr_cloud::settings
