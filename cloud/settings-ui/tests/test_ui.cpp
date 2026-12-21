#include <unistd.h>
#include <steamvr_cloud/settings_ui/overlay.hpp>
#include <steamvr_cloud/settings_ui/preview.hpp>
#include <steamvr_cloud/settings_ui/storage.hpp>
#include <steamvr_cloud/settings_ui/wire.hpp>

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iostream>
#include <memory>
#include <thread>

namespace {

using namespace steamvr_cloud;
using namespace steamvr_cloud::settings_ui;

#define CHECK(...) do { \
    if (!(__VA_ARGS__)) { \
        std::cerr << __FILE__ << ':' << __LINE__ << ": " << #__VA_ARGS__ << '\n'; \
        std::exit(EXIT_FAILURE); \
    } \
} while (false)

class TemporaryDirectory {
public:
    TemporaryDirectory() {
        auto name = (std::filesystem::temp_directory_path() / "steamvr-ui-XXXXXX").string();
        CHECK(mkdtemp(name.data()));
        path = name;
    }
    ~TemporaryDirectory() {
        std::error_code error;
        std::filesystem::remove_all(path, error);
    }
    std::filesystem::path path;
};

const Field& find(const Form& form, Control control, Widget widget = Widget::choice) {
    const auto field = std::find_if(form.fields.begin(), form.fields.end(), [&](const auto& value) {
        return value.control == control && value.widget == widget;
    });
    CHECK(field != form.fields.end());
    return *field;
}

bool has(const Form& form, Control control, Widget widget = Widget::choice) {
    return std::any_of(form.fields.begin(), form.fields.end(), [&](const auto& value) {
        return value.control == control && value.widget == widget;
    });
}

std::size_t index(const Form& form, Control control) {
    return static_cast<std::size_t>(&find(form, control) - form.fields.data());
}

Reply round_trip(Owner& owner, Request request, Peer peer = Peer::settings_ui) {
    std::optional<Reply> result;
    dispatch(peer, owner, std::move(request), [&](Reply reply) { result = std::move(reply); });
    CHECK(result);
    return std::move(*result);
}

void readback(Controller& panel, PreviewOwner& owner) {
    const auto snapshot = owner.current();
    CHECK(snapshot);
    CHECK(panel.receive_snapshot(Peer::owner, *snapshot));
}

void route_controls_and_advanced_order() {
    TemporaryDirectory directory;
    PreviewOwner owner(directory.path);
    Controller panel;
    CHECK(panel.form().fields.empty());
    CHECK(owner.select(Route::index_native));
    readback(panel, owner);
    CHECK(!has(panel.form(), Control::physics));
    CHECK(has(panel.form(), Control::mode));
    panel.set_advanced(true);
    const auto native = panel.form();
    CHECK(find(native, Control::physics).options == std::vector<std::string>{"144 Hz", "72 Hz", "48 Hz", "36 Hz"});
    CHECK(index(native, Control::scale) < index(native, Control::physics));
    CHECK(index(native, Control::physics) < index(native, Control::fov));
    panel.set_page(Page::pico_connect);
    CHECK(!has(panel.form(), Control::mode));
    CHECK(!has(panel.form(), Control::profile));
    CHECK(owner.select(Route::pico_physical));
    readback(panel, owner);
    CHECK(!has(panel.form(), Control::mode));
    CHECK(has(panel.form(), Control::profile));
    auto view = *owner.current();
    view.video.app_id = 24;
    ++view.revision;
    CHECK(panel.receive_snapshot(Peer::owner, view));
    panel.set_page(Page::video);
    CHECK(!has(panel.form(), Control::physics));
    CHECK(!panel.choose(Control::physics, 2));
    view.video.app_id = gorilla_tag_app;
    view.refresh = Rate{8991, 100};
    ++view.revision;
    CHECK(panel.receive_snapshot(Peer::owner, view));
    CHECK(find(panel.form(), Control::physics).options[3] == "22.4775 Hz");
}

void authenticated_requests_revision_rollback() {
    TemporaryDirectory directory;
    PreviewOwner owner(directory.path);
    Controller panel;
    CHECK(owner.select(Route::index_native));
    const auto original = *owner.current();
    CHECK(!panel.receive_snapshot(Peer::unknown, original));
    readback(panel, owner);
    auto request = panel.choose(Control::mode, 0);
    CHECK(request);
    CHECK(!find(panel.form(), Control::mode).enabled);
    CHECK(!panel.choose(Control::mode, 1));
    auto forged = *request;
    forged.major = 88;
    CHECK(round_trip(owner, forged).outcome == Outcome::rejected);
    CHECK(round_trip(owner, *request, Peer::unknown).outcome == Outcome::rejected);
    forged = *request;
    forged.receipt.endpoint = "another endpoint";
    CHECK(round_trip(owner, forged).outcome == Outcome::stale);
    forged = *request;
    forged.page = Page::pico_connect;
    CHECK(round_trip(owner, forged).outcome == Outcome::rejected);
    CHECK(owner.current()->revision == original.revision);

    auto rejected = round_trip(owner, *request);
    CHECK(rejected.outcome == Outcome::applied);
    CHECK(!panel.receive_reply(Peer::settings_ui, rejected));
    rejected.readback->effective_mode = 144;
    CHECK(!panel.receive_reply(Peer::owner, rejected));
    CHECK(!find(panel.form(), Control::mode).enabled);
    CHECK(find(panel.form(), Control::mode).selected == 3);
    CHECK(!panel.choose(Control::mode, 1));
    readback(panel, owner);
    CHECK(find(panel.form(), Control::mode).selected == 0);
    CHECK(round_trip(owner, *request).outcome == Outcome::stale);

    request = panel.choose(Control::mode, 1);
    CHECK(request);
    const auto old_scope = request->receipt.scope;
    CHECK(panel.transport_unavailable(request->receipt));
    CHECK(!panel.choose(Control::mode, 2));
    readback(panel, owner);
    CHECK(panel.choose(Control::mode, 2));
    CHECK(owner.select(Route::pico_physical));
    readback(panel, owner);
    CHECK(!panel.receive_reply(Peer::owner, rejected));
    CHECK(!panel.detach(Peer::owner, old_scope));
    CHECK(panel.detach(Peer::owner, owner.current()->scope));
    CHECK(!panel.receive_snapshot(Peer::owner, original));
    CHECK(panel.form().fields.empty());
}

void restart_and_durable_route_preferences() {
    TemporaryDirectory directory;
    PreviewOwner owner(directory.path);
    Controller panel;
    CHECK(owner.select(Route::index_native));
    readback(panel, owner);
    auto request = panel.choose(Control::mode, 0);
    CHECK(request);
    CHECK(panel.receive_reply(Peer::owner, round_trip(owner, *request)));
    panel.set_advanced(true);
    request = panel.choose(Control::physics, 3);
    CHECK(request);
    CHECK(panel.receive_reply(Peer::owner, round_trip(owner, *request)));
    CHECK(find(panel.form(), Control::physics).selected == 3);

    CHECK(owner.select(Route::index_pico_external, true));
    readback(panel, owner);
    CHECK(!has(panel.form(), Control::mode));
    CHECK(find(panel.form(), Control::physics).options[0] == "90 Hz");
    panel.set_page(Page::pico_connect);
    request = panel.choose(Control::mode, 2);
    CHECK(request);
    const auto reply = round_trip(owner, *request);
    CHECK(reply.outcome == Outcome::restart_required);
    CHECK(panel.receive_reply(Peer::owner, reply));
    CHECK(owner.current()->effective_mode == 90);
    CHECK(owner.current()->restart_mode == 120);
    CHECK(owner.current()->saved.mode == 120);
    CHECK(panel.form().state == "Saved and pending restart.");
    CHECK(owner.select(Route::index_pico_external, true));
    readback(panel, owner);
    CHECK(owner.current()->effective_mode == 120);
    CHECK(!owner.current()->restart_mode);
    panel.set_page(Page::video);
    CHECK(find(panel.form(), Control::physics).options[3] == "30 Hz");

    PreviewOwner restarted(directory.path);
    CHECK(restarted.select(Route::index_native));
    CHECK(restarted.current()->effective_mode == 80);
    CHECK(restarted.current()->physics == settings::DivisorPreference{4, 1});
    CHECK(restarted.select(Route::index_pico_external));
    CHECK(restarted.current()->effective_mode == 120);
    CHECK(restarted.select(Route::pico_physical));
    CHECK(!restarted.current()->saved.mode);
}

void custom_sizes_and_rollback() {
    TemporaryDirectory directory;
    PreviewOwner owner(directory.path);
    Controller panel;
    CHECK(owner.select(Route::index_pico_external));
    readback(panel, owner);
    panel.set_page(Page::pico_connect);
    CHECK(find(panel.form(), Control::encode_size).options == std::vector<std::string>{"1440 × 1600 per eye"});
    CHECK(!panel.choose(Control::profile, 1));
    CHECK(find(panel.form(), Control::encode_size).options == std::vector<std::string>{"1600 × 1600 per eye"});
    CHECK(!panel.choose(Control::profile, 2));
    CHECK(panel.edit(Control::encode_width, "1800"));
    CHECK(panel.edit(Control::encode_height, "1664"));
    CHECK(!panel.edit(Control::decode_width, "-1560"));
    CHECK(panel.edit(Control::decode_width, "4294967296"));
    CHECK(!panel.press(Control::apply_stream));
    CHECK(panel.edit(Control::decode_width, "1560"));
    CHECK(panel.edit(Control::decode_height, "1440"));
    const auto request = panel.press(Control::apply_stream);
    CHECK(request);
    const auto change = std::get<SetStream>(request->patch);
    CHECK(change.pair.encode == Size{1800, 1664, SizeUnit::per_eye});
    CHECK(change.pair.decode == Size{1560, 1440, SizeUnit::per_eye});
    CHECK(!panel.edit(Control::encode_width, "1900"));
    Reply failure;
    failure.receipt = request->receipt;
    failure.outcome = Outcome::rejected;
    CHECK(panel.receive_reply(Peer::owner, failure));
    CHECK(find(panel.form(), Control::encode_width, Widget::number).value == "1800");
    CHECK(!owner.current()->saved.streams[2]);
    const auto retry = panel.press(Control::apply_stream);
    CHECK(retry && retry->receipt.id != request->receipt.id);
    CHECK(panel.receive_reply(Peer::owner, round_trip(owner, *retry)));
    CHECK(owner.current()->stream == change.pair);
    CHECK(owner.current()->saved.streams[2] == change.pair);
    CHECK(owner.current()->saved.active_profile == Profile::custom);
    CHECK(!panel.choose(Control::profile, 0));
    CHECK(!has(panel.form(), Control::encode_width, Widget::number));
    CHECK(!panel.choose(Control::profile, 2));
    CHECK(find(panel.form(), Control::encode_width, Widget::number).value == "1800");
    CHECK(owner.select(Route::pico_physical));
    readback(panel, owner);
    CHECK(!owner.current()->saved.streams[2]);
    CHECK(!has(panel.form(), Control::mode));
    CHECK(owner.select(Route::index_pico_external));
    readback(panel, owner);
    CHECK(owner.current()->stream == change.pair);
    CHECK(find(panel.form(), Control::profile).selected == 2);
}

void overlay_menu_and_numeric_input() {
    TemporaryDirectory directory;
    PreviewOwner owner(directory.path);
    Controller panel;
    CHECK(owner.select(Route::index_pico_external));
    readback(panel, owner);
    Overlay overlay(panel);
    const auto click = [&](OverlayAction action, Control control = {}) {
        const auto scene = overlay.frame(720);
        CHECK(scene.width == 720 && scene.content_height > 0);
        const auto hit = std::find_if(scene.items.begin(), scene.items.end(), [&](const auto& item) {
            return item.interactive && item.action == action && item.control == control;
        });
        CHECK(hit != scene.items.end());
        return overlay.click(720, hit->rect.x + 1, hit->rect.y + 1);
    };
    CHECK(!click(OverlayAction::advanced));
    const auto physics = click(OverlayAction::next, Control::physics);
    CHECK(physics && std::get<SetPhysics>(physics->patch).divisor == 2);
    CHECK(panel.receive_reply(Peer::owner, round_trip(owner, *physics)));
    CHECK(!click(OverlayAction::pico));
    CHECK(!click(OverlayAction::previous, Control::profile));
    CHECK(!click(OverlayAction::focus_text, Control::encode_width));
    CHECK(overlay.replace_text("1800"));
    CHECK(!click(OverlayAction::focus_text, Control::encode_height));
    CHECK(overlay.replace_text("1664"));
    CHECK(!click(OverlayAction::focus_text, Control::decode_width));
    CHECK(overlay.replace_text("1600"));
    CHECK(!click(OverlayAction::focus_text, Control::decode_height));
    CHECK(overlay.replace_text("1440"));
    const auto stream = click(OverlayAction::press, Control::apply_stream);
    CHECK(stream && std::get<SetStream>(stream->patch).pair.decode.width == 1600);
    CHECK(panel.receive_reply(Peer::owner, round_trip(owner, *stream)));
    CHECK(!overlay.replace_text("1"));
}

void atomic_store_and_corrupt_record() {
    TemporaryDirectory directory;
    FilePreferences first(directory.path);
    FilePreferences second(directory.path);
    const RouteKey native{Route::index_native, "same/unit"};
    const RouteKey external{Route::index_pico_external, "same/unit"};
    const RouteKey other{Route::index_native, "different"};
    CHECK(first.read(native) == SavedRoute{});
    SavedRoute record{1, {90, {}, std::nullopt}};
    StorageResult a{};
    StorageResult b{};
    std::thread one([&] { a = first.commit(native, {}, record); });
    std::thread two([&] { b = second.commit(native, {}, SavedRoute{1, {120, {}, std::nullopt}}); });
    one.join();
    two.join();
    CHECK((a == StorageResult::applied && b == StorageResult::stale)
        || (a == StorageResult::stale && b == StorageResult::applied));
    CHECK(first.read(native)->preferences.mode == (a == StorageResult::applied ? 90 : 120));
    CHECK(first.read(other) == SavedRoute{});
    CHECK(first.read(external) == SavedRoute{});
    CHECK(second.commit(external, {}, SavedRoute{1, {144, {}, std::nullopt}}) == StorageResult::applied);
    CHECK(second.read(external)->preferences.mode == 144);
    CHECK(first.commit(settings::DivisorPreference{}, {4, 1}) == settings::CommitResult::committed);
    CHECK(second.commit(settings::DivisorPreference{}, {3, 1}) == settings::CommitResult::conflict);
    CHECK(second.read_divisor() == settings::DivisorPreference{4, 1});
    std::ofstream(directory.path / "collision.state", std::ios::trunc) << "1 invalid";
    CHECK(!second.read_divisor());
    CHECK(first.commit(settings::DivisorPreference{}, {3, 1}) == settings::CommitResult::unavailable);
    CHECK(!second.read_divisor());
}

void bounded_wire_and_owner_dispatch() {
    TemporaryDirectory directory;
    PreviewOwner owner(directory.path);
    Controller panel;
    CHECK(owner.select(Route::index_native));
    const auto snapshot_bytes = encode_snapshot(*owner.current());
    CHECK(snapshot_bytes && snapshot_bytes->size() < max_wire_bytes);
    const auto snapshot = decode_snapshot(*snapshot_bytes);
    CHECK(snapshot && panel.receive_snapshot(Peer::owner, *snapshot));
    CHECK(!decode_request(*snapshot_bytes));
    CHECK(!decode_reply(*snapshot_bytes));

    const auto request = panel.choose(Control::mode, 0);
    CHECK(request);
    const auto bytes = encode_request(*request);
    CHECK(bytes && decode_request(*bytes)->receipt == request->receipt);
    for (std::size_t size = 0; size < bytes->size(); ++size) {
        CHECK(!decode_request(std::span(*bytes).first(size)));
    }
    auto malformed = *bytes;
    malformed[4] = std::byte{99};
    CHECK(!decode_request(malformed));
    malformed = *bytes;
    malformed.push_back(std::byte{0});
    CHECK(!decode_request(malformed));
    CHECK(!decode_request(WireBytes(max_wire_bytes + 1)));
    unsigned errors = 0;
    dispatch_wire(Peer::settings_ui, owner, malformed, [&](auto value) {
        CHECK(!value);
        ++errors;
    });
    CHECK(errors == 1);
    CHECK(owner.current()->revision == 1);
    dispatch_wire(Peer::unknown, owner, *bytes, [&](auto value) {
        CHECK(value && decode_reply(*value)->outcome == Outcome::rejected);
    });
    dispatch_wire(Peer::settings_ui, owner, *bytes, [&](auto value) {
        CHECK(value);
        const auto reply = decode_reply(*value);
        CHECK(reply && reply->readback && reply->outcome == Outcome::applied);
        CHECK(panel.receive_reply(Peer::owner, *reply));
        CHECK(reply->readback->effective_mode == 80);
        for (std::size_t size = 0; size < value->size(); ++size) {
            CHECK(!decode_reply(std::span(*value).first(size)));
        }
    });
    dispatch_wire(Peer::settings_ui, owner, *bytes, [&](auto value) {
        CHECK(value && decode_reply(*value)->outcome == Outcome::stale);
    });
    auto invalid = *request;
    invalid.patch = SetPhysics{5, 0};
    CHECK(!decode_request(*encode_request(invalid)));
    invalid.patch = SetFov{static_cast<Fov>(100)};
    CHECK(!decode_request(*encode_request(invalid)));
    invalid.receipt.endpoint.resize(pico::max_endpoint_id_bytes + 1);
    CHECK(!encode_request(invalid));
    auto oversized = *owner.current();
    oversized.stream_choices.resize(pico::max_capability_choices + 1);
    CHECK(!encode_snapshot(oversized));
}

} // namespace

int main() {
    route_controls_and_advanced_order();
    authenticated_requests_revision_rollback();
    restart_and_durable_route_preferences();
    custom_sizes_and_rollback();
    overlay_menu_and_numeric_input();
    atomic_store_and_corrupt_record();
    bounded_wire_and_owner_dispatch();
    std::cout << "7 desktop/overlay settings contract cases passed\n";
}
