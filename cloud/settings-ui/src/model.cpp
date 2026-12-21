#include <steamvr_cloud/settings_ui/model.hpp>

#include <algorithm>
#include <charconv>
#include <iterator>
#include <limits>
#include <type_traits>

namespace steamvr_cloud::settings_ui {
namespace {

constexpr std::array known_modes{80u, 90u, 120u, 144u};
constexpr std::array profiles{"Valve Index", "PICO 4", "Custom"};
constexpr std::size_t max_scale_choices = 32;

bool valid_profile(Profile profile) {
    return static_cast<std::size_t>(profile) < profiles.size();
}

std::size_t profile_index(Profile profile) {
    return static_cast<std::size_t>(profile);
}

template<typename Collection, typename Value>
bool has(const Collection& collection, const Value& value) {
    return std::find(collection.begin(), collection.end(), value) != collection.end();
}

template<typename Collection>
bool unique(const Collection& collection) {
    for (auto item = collection.begin(); item != collection.end(); ++item) {
        if (std::find(std::next(item), collection.end(), *item) != collection.end()) {
            return false;
        }
    }
    return true;
}

bool valid_scope(Scope scope) {
    return scope.session != 0 && scope.epoch != 0
        && (scope.route == Route::index_native || scope.route == Route::pico_physical
            || scope.route == Route::index_pico_external);
}

bool valid_size(Size size) {
    return size.width != 0 && size.height != 0
        && (size.unit == SizeUnit::per_eye || size.unit == SizeUnit::packed);
}

bool valid_pair(StreamPair pair) {
    return valid_size(pair.encode) && valid_size(pair.decode);
}

bool ratio_matches(Size size, Profile profile) {
    const std::uint32_t width = profile == Profile::index ? 9 : 1;
    const std::uint32_t height = profile == Profile::index ? 10 : 1;
    return std::uint64_t{size.width} * height == std::uint64_t{size.height} * width;
}

bool valid_stream(Profile profile, StreamPair pair) {
    return valid_profile(profile) && (profile == Profile::custom
        || (ratio_matches(pair.encode, profile) && ratio_matches(pair.decode, profile)));
}

bool valid_snapshot(const Snapshot& view) {
    if (!valid_scope(view.scope) || view.endpoint.empty() || view.endpoint.size() > pico::max_endpoint_id_bytes
        || view.physics.divisor == 0 || view.physics.divisor > 4 || (view.refresh && !view.refresh->valid())
        || (view.saved.mode && !has(known_modes, *view.saved.mode))) {
        return false;
    }
    if (view.mode_choices.size() > known_modes.size() || !unique(view.mode_choices)
        || !std::all_of(view.mode_choices.begin(), view.mode_choices.end(), [](auto hz) {
            return has(known_modes, hz);
        })
        || (view.scope.route == Route::pico_physical && !view.mode_choices.empty())
        || (view.effective_mode && (!view.refresh || !has(view.mode_choices, *view.effective_mode)))
        || (view.restart_mode && (!view.refresh_locked || view.scope.route != Route::index_pico_external
            || !has(view.mode_choices, *view.restart_mode)))) {
        return false;
    }
    if (view.stream_choices.size() > pico::max_capability_choices || !unique(view.stream_choices)
        || (view.scope.route == Route::index_native && !view.stream_choices.empty())
        || (view.stream && !has(view.stream_choices, *view.stream))) {
        return false;
    }
    if (!view.stream_choices.empty()) {
        const auto first = view.stream_choices.front();
        for (const auto pair : view.stream_choices) {
            if (!valid_pair(pair) || pair.encode.unit != first.encode.unit || pair.decode.unit != first.decode.unit) {
                return false;
            }
        }
    }
    for (const auto& pair : view.saved.streams) {
        if (pair && !valid_pair(*pair)) {
            return false;
        }
    }
    if (view.saved.active_profile && (!valid_profile(*view.saved.active_profile)
        || !view.saved.streams[profile_index(*view.saved.active_profile)])) {
        return false;
    }
    const auto& video = view.video;
    return video.scales.size() <= max_scale_choices && video.fov_choices.size() <= 2
        && unique(video.scales) && unique(video.fov_choices)
        && std::all_of(video.scales.begin(), video.scales.end(), [](auto scale) { return scale != 0; })
        && std::all_of(video.fov_choices.begin(), video.fov_choices.end(), [](auto fov) {
            return fov == Fov::standard || fov == Fov::letterbox;
        })
        && (!video.scale || (video.app_id != 0 && has(video.scales, *video.scale)))
        && (!video.fov || (video.app_id != 0 && has(video.fov_choices, *video.fov)));
}

bool mode_page(Route route, Page page) {
    return (route == Route::index_native && page == Page::video)
        || (route == Route::index_pico_external && page == Page::pico_connect);
}

bool valid_patch(const Snapshot& view, Page page, const Patch& patch) {
    return std::visit([&](const auto& edit) {
        using Edit = std::decay_t<decltype(edit)>;
        if constexpr (std::is_same_v<Edit, SetMode>) {
            return mode_page(view.scope.route, page) && has(view.mode_choices, edit.hz);
        } else if constexpr (std::is_same_v<Edit, SetStream>) {
            return page == Page::pico_connect && view.scope.route != Route::index_native
                && valid_stream(edit.profile, edit.pair) && has(view.stream_choices, edit.pair);
        } else if constexpr (std::is_same_v<Edit, SetPhysics>) {
            return page == Page::video && view.video.app_id == gorilla_tag_app && view.refresh
                && edit.divisor >= 1 && edit.divisor <= 4 && edit.expected == view.physics.revision;
        } else if constexpr (std::is_same_v<Edit, SetScale>) {
            return page == Page::video && view.video.app_id != 0 && has(view.video.scales, edit.percent);
        } else {
            return page == Page::video && view.video.app_id != 0 && has(view.video.fov_choices, edit.value);
        }
    }, patch);
}

bool same_rate(std::optional<Rate> left, std::optional<Rate> right) {
    if (!left || !right) {
        return left.has_value() == right.has_value();
    }
    return std::uint64_t{left->numerator} * right->denominator
        == std::uint64_t{right->numerator} * left->denominator;
}

bool patch_readback(const Snapshot& previous, const Snapshot& next, const Request& request, Outcome outcome) {
    if (outcome == Outcome::restart_required) {
        const auto* mode = std::get_if<SetMode>(&request.patch);
        return mode && next.refresh_locked && next.scope.route == Route::index_pico_external
            && next.restart_mode == mode->hz && next.saved.mode == mode->hz
            && next.effective_mode == previous.effective_mode && same_rate(next.refresh, previous.refresh);
    }
    return std::visit([&](const auto& edit) {
        using Edit = std::decay_t<decltype(edit)>;
        if constexpr (std::is_same_v<Edit, SetMode>) {
            return (!previous.refresh_locked || previous.effective_mode == edit.hz)
                && next.effective_mode == edit.hz && next.saved.mode == edit.hz && !next.restart_mode;
        } else if constexpr (std::is_same_v<Edit, SetStream>) {
            return next.stream == edit.pair && next.saved.active_profile == edit.profile
                && next.saved.streams[profile_index(edit.profile)] == edit.pair;
        } else if constexpr (std::is_same_v<Edit, SetPhysics>) {
            return next.physics.divisor == edit.divisor && next.physics.revision > edit.expected;
        } else if constexpr (std::is_same_v<Edit, SetScale>) {
            return next.video.scale == edit.percent;
        } else {
            return next.video.fov == edit.value;
        }
    }, request.patch);
}

std::optional<std::uint32_t> number(std::string_view input) {
    if (input.empty()) {
        return std::nullopt;
    }
    std::uint32_t value = 0;
    const auto [last, error] = std::from_chars(input.data(), input.data() + input.size(), value);
    if (error != std::errc{} || last != input.data() + input.size() || value == 0) {
        return std::nullopt;
    }
    return value;
}

std::string label(Size size) {
    return std::to_string(size.width) + " × " + std::to_string(size.height)
        + (size.unit == SizeUnit::per_eye ? " per eye" : " packed");
}

std::string hz_label(std::optional<Rate> rate) {
    return rate ? settings::format_hz({rate->numerator, rate->denominator}).value_or("Awaiting readback")
                : "Awaiting readback";
}

std::string route_label(Route route) {
    switch (route) {
    case Route::index_native: return "Native Valve Index";
    case Route::pico_physical: return "PICO headset";
    case Route::index_pico_external: return "Valve Index via PICO Connect";
    }
    return "Disconnected";
}

Field choice(Control control, std::string name, bool enabled) {
    return {control, Widget::choice, std::move(name), {}, {}, std::nullopt, enabled};
}

Field readback(std::string name, std::string value) {
    return {Control::mode, Widget::readback, std::move(name), std::move(value), {}, std::nullopt, false};
}

std::optional<std::size_t> dimension_index(Control control) {
    if (control < Control::encode_width || control > Control::decode_height) {
        return std::nullopt;
    }
    return static_cast<std::size_t>(control) - static_cast<std::size_t>(Control::encode_width);
}

} // namespace

void dispatch(Peer peer, Owner& owner, Request request, ReplyCallback complete) {
    const auto fail = [&](Outcome result) {
        Reply reply;
        reply.receipt = request.receipt;
        reply.outcome = result;
        complete(std::move(reply));
    };
    if (peer != Peer::settings_ui || request.major != version_major || request.minor != version_minor
        || request.receipt.id == 0 || (request.page != Page::video && request.page != Page::pico_connect)) {
        fail(Outcome::rejected);
        return;
    }
    const auto view = owner.current();
    if (!view || !valid_snapshot(*view) || view->scope != request.receipt.scope
        || view->endpoint != request.receipt.endpoint || view->revision != request.receipt.expected
        || view->video.app_id != request.receipt.app_id) {
        fail(Outcome::stale);
        return;
    }
    if (!valid_patch(*view, request.page, request.patch)) {
        fail(Outcome::rejected);
        return;
    }
    owner.apply(std::move(request), std::move(complete));
}

bool Controller::receive_snapshot(Peer peer, Snapshot snapshot) {
    if (peer != Peer::owner || !valid_snapshot(snapshot)) {
        return false;
    }
    const bool same = snapshot_ && snapshot_->scope == snapshot.scope && snapshot_->endpoint == snapshot.endpoint;
    if (same ? (snapshot.revision < snapshot_->revision
                 || (snapshot.revision == snapshot_->revision && !needs_readback_))
             : snapshot.scope.epoch <= last_epoch_) {
        return false;
    }
    const bool interrupted = pending_.has_value();
    last_epoch_ = snapshot.scope.epoch;
    needs_readback_ = false;
    snapshot_ = std::move(snapshot);
    pending_.reset();
    if (!same) {
        profile_ = snapshot_->saved.active_profile.value_or(
            snapshot_->scope.route == Route::pico_physical ? Profile::pico_4 : Profile::index);
        restore_draft();
    }
    status_ = interrupted ? "Settings changed. Review the current values." : "";
    return true;
}

bool Controller::detach(Peer peer, Scope scope) {
    if (peer != Peer::owner || !snapshot_ || snapshot_->scope != scope) {
        return false;
    }
    snapshot_.reset();
    pending_.reset();
    needs_readback_ = false;
    dimensions_.fill("");
    status_.clear();
    return true;
}

void Controller::set_page(Page page) {
    if (page == Page::video || page == Page::pico_connect) {
        page_ = page;
    }
}

void Controller::set_advanced(bool visible) {
    advanced_ = visible;
}

std::vector<Size> Controller::choices(bool encode) const {
    std::vector<Size> sizes;
    if (snapshot_) {
        for (const auto& pair : snapshot_->stream_choices) {
            const Size size = encode ? pair.encode : pair.decode;
            if (valid_stream(profile_, pair) && !has(sizes, size)) {
                sizes.push_back(size);
            }
        }
    }
    return sizes;
}

std::optional<StreamPair> Controller::draft_pair() const {
    if (!snapshot_ || snapshot_->stream_choices.empty()) {
        return std::nullopt;
    }
    std::array<std::optional<std::uint32_t>, 4> values;
    std::transform(dimensions_.begin(), dimensions_.end(), values.begin(), number);
    if (std::any_of(values.begin(), values.end(), [](const auto& value) { return !value; })) {
        return std::nullopt;
    }
    const auto units = snapshot_->stream_choices.front();
    const StreamPair pair{{*values[0], *values[1], units.encode.unit}, {*values[2], *values[3], units.decode.unit}};
    if (!has(snapshot_->stream_choices, pair) || !valid_stream(profile_, pair)) {
        return std::nullopt;
    }
    return pair;
}

void Controller::restore_draft() {
    dimensions_.fill("");
    if (!snapshot_) {
        return;
    }
    auto pair = snapshot_->saved.streams[profile_index(profile_)];
    if (!pair || !has(snapshot_->stream_choices, *pair) || !valid_stream(profile_, *pair)) {
        pair = snapshot_->stream;
    }
    if (pair && valid_stream(profile_, *pair)) {
        dimensions_ = {std::to_string(pair->encode.width), std::to_string(pair->encode.height),
            std::to_string(pair->decode.width), std::to_string(pair->decode.height)};
    }
}

Form Controller::form() const {
    Form output{page_, advanced_, "Disconnected", "Connect a route to load settings.", {}};
    if (!snapshot_) {
        return output;
    }
    const auto& view = *snapshot_;
    const bool enabled = !pending_ && !needs_readback_;
    output.route = route_label(view.scope.route);
    output.state = pending_ ? "Waiting for confirmed settings…" : status_;
    auto& fields = output.fields;
    if (mode_page(view.scope.route, page_) && !view.mode_choices.empty()) {
        auto field = choice(Control::mode, "Display refresh", enabled);
        for (const auto hz : view.mode_choices) {
            if (view.restart_mode.value_or(view.effective_mode.value_or(0)) == hz) {
                field.selected = field.options.size();
            }
            field.options.push_back(std::to_string(hz) + " Hz");
        }
        fields.push_back(std::move(field));
    }
    fields.push_back(readback("Confirmed refresh", hz_label(view.refresh)));
    if (view.restart_mode) {
        fields.push_back(readback("After restart", std::to_string(*view.restart_mode) + " Hz"));
    }
    if (page_ == Page::video) {
        if (view.video.app_id != 0 && !view.video.scales.empty()) {
            auto field = choice(Control::scale, "Render resolution", enabled);
            for (const auto percent : view.video.scales) {
                if (view.video.scale == percent) {
                    field.selected = field.options.size();
                }
                field.options.push_back(std::to_string(percent) + "%");
            }
            fields.push_back(std::move(field));
        }
        if (advanced_ && view.video.app_id == gorilla_tag_app) {
            auto field = choice(Control::physics, "Gorilla Tag physics", enabled && view.refresh.has_value());
            if (view.refresh) {
                for (std::uint32_t divisor = 1; divisor <= 4; ++divisor) {
                    const auto hz = *view.refresh;
                    field.options.push_back(settings::format_hz({hz.numerator, std::uint64_t{hz.denominator} * divisor}).value());
                }
                field.selected = view.physics.divisor - 1;
            }
            fields.push_back(std::move(field));
        }
        if (view.video.app_id != 0 && !view.video.fov_choices.empty()) {
            auto field = choice(Control::fov, "Field of view", enabled);
            for (const auto fov : view.video.fov_choices) {
                if (view.video.fov == fov) {
                    field.selected = field.options.size();
                }
                field.options.push_back(fov == Fov::standard ? "Default" : "Letterbox");
            }
            fields.push_back(std::move(field));
        }
        return output;
    }
    if (view.stream_choices.empty()) {
        if (output.state.empty()) {
            output.state = view.scope.route == Route::index_native ? "Switch to a PICO route to view stream settings."
                                                                 : "Waiting for PICO stream capabilities.";
        }
        return output;
    }
    if (view.stream) {
        fields.push_back(readback("Effective encode", label(view.stream->encode)));
        fields.push_back(readback("Effective decode", label(view.stream->decode)));
    }
    auto profile = choice(Control::profile, "Resolution profile", enabled);
    profile.options.assign(profiles.begin(), profiles.end());
    profile.selected = profile_index(profile_);
    fields.push_back(std::move(profile));
    for (const bool encode : {true, false}) {
        const auto offset = encode ? 0u : 2u;
        const auto current_width = number(dimensions_[offset]);
        const auto current_height = number(dimensions_[offset + 1]);
        auto field = choice(encode ? Control::encode_size : Control::decode_size,
                            encode ? "Encode size" : "Decode size", enabled);
        for (const auto size : choices(encode)) {
            if (current_width == size.width && current_height == size.height) {
                field.selected = field.options.size();
            }
            field.options.push_back(label(size));
        }
        field.enabled = enabled && !field.options.empty();
        fields.push_back(std::move(field));
        if (profile_ != Profile::custom) {
            continue;
        }
        const auto caps = view.stream_choices.front();
        const auto units = (encode ? caps.encode.unit : caps.decode.unit) == SizeUnit::per_eye ? " (per eye)" : " (packed)";
        const auto first = encode ? Control::encode_width : Control::decode_width;
        const auto second = encode ? Control::encode_height : Control::decode_height;
        fields.push_back({first, Widget::number, std::string(encode ? "Encode width" : "Decode width") + units,
                          dimensions_[offset], {}, std::nullopt, enabled});
        fields.push_back({second, Widget::number, std::string(encode ? "Encode height" : "Decode height") + units,
                          dimensions_[offset + 1], {}, std::nullopt, enabled});
    }
    fields.push_back({Control::apply_stream, Widget::button, "Apply stream size", {}, {}, std::nullopt,
                      enabled && draft_pair().has_value()});
    fields.push_back({Control::restore_stream, Widget::button, "Restore saved size", {}, {}, std::nullopt, enabled});
    if (output.state.empty() && !draft_pair()) {
        output.state = "Choose a supported encode and decode pair to apply.";
    }
    return output;
}

std::optional<Request> Controller::send(Patch patch) {
    if (!snapshot_ || pending_ || needs_readback_ || next_id_ == std::numeric_limits<std::uint64_t>::max()
        || !valid_patch(*snapshot_, page_, patch)) {
        return std::nullopt;
    }
    const auto& view = *snapshot_;
    Request request{version_major, version_minor,
        {view.scope, view.endpoint, ++next_id_, view.revision, view.video.app_id}, page_, std::move(patch)};
    pending_ = request;
    status_.clear();
    return request;
}

std::optional<Request> Controller::choose(Control control, std::size_t index) {
    if (!snapshot_ || pending_ || needs_readback_) {
        return std::nullopt;
    }
    const auto& view = *snapshot_;
    switch (control) {
    case Control::mode:
        if (index < view.mode_choices.size() && view.restart_mode.value_or(view.effective_mode.value_or(0)) != view.mode_choices[index]) {
            return send(SetMode{view.mode_choices[index]});
        }
        break;
    case Control::scale:
        if (index < view.video.scales.size() && view.video.scale != view.video.scales[index]) {
            return send(SetScale{view.video.scales[index]});
        }
        break;
    case Control::physics:
        if (advanced_ && index < 4 && view.physics.divisor != index + 1) {
            return send(SetPhysics{static_cast<std::uint32_t>(index + 1), view.physics.revision});
        }
        break;
    case Control::fov:
        if (index < view.video.fov_choices.size() && view.video.fov != view.video.fov_choices[index]) {
            return send(SetFov{view.video.fov_choices[index]});
        }
        break;
    case Control::profile:
        if (page_ == Page::pico_connect && !view.stream_choices.empty() && index < profiles.size()) {
            profile_ = static_cast<Profile>(index);
            restore_draft();
            status_.clear();
        }
        break;
    case Control::encode_size:
    case Control::decode_size:
        if (page_ == Page::pico_connect) {
            const bool encode = control == Control::encode_size;
            const auto sizes = choices(encode);
            if (index < sizes.size()) {
                const auto offset = encode ? 0u : 2u;
                dimensions_[offset] = std::to_string(sizes[index].width);
                dimensions_[offset + 1] = std::to_string(sizes[index].height);
                status_.clear();
            }
        }
        break;
    default:
        break;
    }
    return std::nullopt;
}

bool Controller::edit(Control control, std::string_view value) {
    const auto index = dimension_index(control);
    if (!snapshot_ || snapshot_->stream_choices.empty() || pending_ || needs_readback_ || page_ != Page::pico_connect
        || profile_ != Profile::custom || !index || value.size() > 10
        || !std::all_of(value.begin(), value.end(), [](char c) { return c >= '0' && c <= '9'; })) {
        return false;
    }
    dimensions_[*index] = value;
    status_.clear();
    return true;
}

std::optional<Request> Controller::press(Control control) {
    if (page_ != Page::pico_connect || pending_ || needs_readback_ || !snapshot_ || snapshot_->stream_choices.empty()) {
        return std::nullopt;
    }
    if (control == Control::restore_stream) {
        restore_draft();
        status_.clear();
        return std::nullopt;
    }
    if (control == Control::apply_stream) {
        const auto pair = draft_pair();
        if (pair) {
            return send(SetStream{profile_, *pair});
        }
        status_ = "The endpoint does not support this encode and decode pair.";
    }
    return std::nullopt;
}

bool Controller::receive_reply(Peer peer, Reply reply) {
    if (peer != Peer::owner || !pending_ || reply.major != version_major || reply.minor != version_minor
        || pending_->receipt != reply.receipt) {
        return false;
    }
    const auto request = std::move(*pending_);
    pending_.reset();
    switch (reply.outcome) {
    case Outcome::applied:
    case Outcome::restart_required:
        if (!reply.readback || !valid_snapshot(*reply.readback)
            || reply.readback->scope != request.receipt.scope || reply.readback->endpoint != request.receipt.endpoint
            || reply.readback->revision <= request.receipt.expected || reply.readback->video.app_id != request.receipt.app_id
            || !patch_readback(*snapshot_, *reply.readback, request, reply.outcome)) {
            needs_readback_ = true;
            status_ = "The owner did not confirm the requested setting. Reload its settings before retrying.";
            return false;
        }
        snapshot_ = std::move(reply.readback);
        status_ = reply.outcome == Outcome::applied ? "Changes confirmed." : "Saved and pending restart.";
        return true;
    case Outcome::rejected:
        status_ = "The owner rejected this change. The draft is available to edit.";
        return true;
    case Outcome::stale:
        needs_readback_ = true;
        status_ = "Settings changed on the owner. Reload before retrying.";
        return true;
    case Outcome::unavailable:
        status_ = "The owner or preference store is unavailable. Retry when it reconnects.";
        return true;
    }
    status_ = "Unexpected settings response.";
    return false;
}

bool Controller::transport_unavailable(const Receipt& receipt) {
    if (!pending_ || pending_->receipt != receipt) {
        return false;
    }
    pending_.reset();
    needs_readback_ = true;
    status_ = "Connection lost while waiting for readback. Reload before retrying.";
    return true;
}

} // namespace steamvr_cloud::settings_ui
