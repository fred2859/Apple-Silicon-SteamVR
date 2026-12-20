#include <steamvr_cloud/settings_ui/preview.hpp>

#include <limits>
#include <utility>

namespace steamvr_cloud::settings_ui {
namespace {

constexpr StreamPair index_stream{{1440, 1600, SizeUnit::per_eye}, {1296, 1440, SizeUnit::per_eye}};
constexpr StreamPair pico_stream{{1600, 1600, SizeUnit::per_eye}, {1440, 1440, SizeUnit::per_eye}};
constexpr StreamPair custom_stream{{1800, 1664, SizeUnit::per_eye}, {1560, 1440, SizeUnit::per_eye}};
constexpr StreamPair custom_wide_stream{custom_stream.encode, {1600, 1440, SizeUnit::per_eye}};

} // namespace

PreviewOwner::PreviewOwner(std::filesystem::path directory) : store_(std::move(directory)) {
    if (const auto divisor = store_.read_divisor()) {
        physics_ = std::make_unique<settings::Settings>(store_, *divisor);
        physics_->set_advanced_visible(true);
    }
}

bool PreviewOwner::select(Route route, bool locked) {
    if (!physics_ || epoch_ == std::numeric_limits<Epoch>::max()) {
        return false;
    }
    constexpr auto endpoint = "preview-device";
    const auto record = store_.read({route, endpoint});
    if (!record) {
        return false;
    }
    const bool external = route == Route::index_pico_external;
    const bool physical = route == Route::pico_physical;
    const Scope scope{route, 1, ++epoch_};
    Snapshot view;
    view.scope = scope;
    view.endpoint = endpoint;
    view.revision = 1;
    view.refresh_locked = external && locked;
    view.saved = record->preferences;
    view.refresh = Rate{record->preferences.mode.value_or(physical ? 72u : external ? 90u : 144u), 1};
    if (!physical) {
        view.mode_choices = {80, 90, 120, 144};
        view.effective_mode = view.refresh->numerator;
    }
    view.video = {gorilla_tag_app, {80, 100, 120}, 100, {Fov::standard, Fov::letterbox}, Fov::standard};
    if (external || physical) {
        view.stream_choices = {index_stream, pico_stream, custom_stream, custom_wide_stream};
        const auto profile = view.saved.active_profile.value_or(external ? Profile::index : Profile::pico_4);
        view.stream = view.saved.streams[static_cast<std::size_t>(profile)].value_or(external ? index_stream : pico_stream);
    }
    view.physics = physics_->view().effective;
    snapshot_ = std::move(view);
    saved_ = *record;
    if (!physics_->attach(scope, snapshot_->refresh_locked)
        || !physics_->confirm_refresh(scope, refresh_owner(), *snapshot_->refresh, snapshot_->revision)) {
        snapshot_.reset();
        return false;
    }
    return true;
}

std::optional<Snapshot> PreviewOwner::current() const {
    return snapshot_;
}

settings::RefreshOwner PreviewOwner::refresh_owner() const {
    switch (snapshot_->scope.route) {
    case Route::index_native: return settings::RefreshOwner::index_runtime;
    case Route::pico_physical: return settings::RefreshOwner::pico_os;
    case Route::index_pico_external: return settings::RefreshOwner::steamvr;
    }
    return settings::RefreshOwner::steamvr;
}

Outcome PreviewOwner::save(Preferences next) {
    if (saved_.revision == std::numeric_limits<Revision>::max()) {
        return Outcome::unavailable;
    }
    const RouteKey key{snapshot_->scope.route, snapshot_->endpoint};
    const SavedRoute record{saved_.revision + 1, std::move(next)};
    switch (store_.commit(key, saved_, record)) {
    case StorageResult::applied:
        saved_ = record;
        snapshot_->saved = record.preferences;
        return Outcome::applied;
    case StorageResult::stale:
        return Outcome::stale;
    case StorageResult::unavailable:
        return Outcome::unavailable;
    }
    return Outcome::unavailable;
}

Outcome PreviewOwner::apply_mode(std::uint32_t mode) {
    auto next = saved_.preferences;
    next.mode = mode;
    const auto result = save(std::move(next));
    if (result != Outcome::applied) {
        return result;
    }
    const auto scope = snapshot_->scope;
    const Rate rate{mode, 1};
    if (!physics_->confirm_refresh(scope, refresh_owner(), rate, snapshot_->revision + 1)) {
        return Outcome::rejected;
    }
    if (physics_->apply_at_simulation_boundary(scope).refresh == settings::RefreshBoundary::restart_required) {
        snapshot_->restart_mode = mode;
        return Outcome::restart_required;
    }
    snapshot_->effective_mode = mode;
    snapshot_->refresh = rate;
    snapshot_->restart_mode.reset();
    return Outcome::applied;
}

Outcome PreviewOwner::apply_stream(SetStream stream) {
    auto next = saved_.preferences;
    next.streams[static_cast<std::size_t>(stream.profile)] = stream.pair;
    next.active_profile = stream.profile;
    const auto result = save(std::move(next));
    if (result == Outcome::applied) {
        snapshot_->stream = stream.pair;
    }
    return result;
}

Outcome PreviewOwner::apply_physics(SetPhysics physics) {
    const auto scope = snapshot_->scope;
    const auto edit = physics_->stage_divisor(scope, physics.expected, physics.divisor);
    if (edit == settings::DivisorEdit::stale_revision) {
        return Outcome::stale;
    }
    if (edit != settings::DivisorEdit::staged) {
        return Outcome::rejected;
    }
    switch (physics_->apply_at_simulation_boundary(scope).divisor) {
    case settings::DivisorBoundary::applied:
        snapshot_->physics = physics_->view().effective;
        return Outcome::applied;
    case settings::DivisorBoundary::store_conflict: return Outcome::stale;
    case settings::DivisorBoundary::store_unavailable: return Outcome::unavailable;
    case settings::DivisorBoundary::nothing_pending: return Outcome::rejected;
    }
    return Outcome::rejected;
}

void PreviewOwner::apply(Request request, ReplyCallback complete) {
    Reply reply;
    reply.receipt = request.receipt;
    if (!snapshot_ || snapshot_->scope != request.receipt.scope || snapshot_->revision != request.receipt.expected
        || snapshot_->endpoint != request.receipt.endpoint || snapshot_->video.app_id != request.receipt.app_id) {
        reply.outcome = Outcome::stale;
    } else if (snapshot_->revision == std::numeric_limits<Revision>::max()) {
        reply.outcome = Outcome::unavailable;
    } else {
        reply.outcome = std::visit([&](const auto& patch) {
            using Edit = std::decay_t<decltype(patch)>;
            if constexpr (std::is_same_v<Edit, SetMode>) {
                return apply_mode(patch.hz);
            } else if constexpr (std::is_same_v<Edit, SetStream>) {
                return apply_stream(patch);
            } else if constexpr (std::is_same_v<Edit, SetPhysics>) {
                return apply_physics(patch);
            } else if constexpr (std::is_same_v<Edit, SetScale>) {
                snapshot_->video.scale = patch.percent;
                return Outcome::applied;
            } else {
                snapshot_->video.fov = patch.value;
                return Outcome::applied;
            }
        }, request.patch);
        if (reply.outcome == Outcome::applied || reply.outcome == Outcome::restart_required) {
            ++snapshot_->revision;
            reply.readback = snapshot_;
        }
    }
    complete(std::move(reply));
}

} // namespace steamvr_cloud::settings_ui
