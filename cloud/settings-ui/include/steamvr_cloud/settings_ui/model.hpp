#pragma once

#include <steamvr_cloud/pico/session.hpp>
#include <steamvr_cloud/settings.hpp>

#include <array>
#include <functional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace steamvr_cloud::settings_ui {

inline constexpr std::uint16_t version_major = 1;
inline constexpr std::uint16_t version_minor = 0;
inline constexpr std::uint32_t gorilla_tag_app = 1533390;

using pico::Size;
using pico::SizeUnit;
using pico::StreamPair;
using settings::Scope;

enum class Page : std::uint8_t { video, pico_connect };
enum class Profile : std::uint8_t { index, pico_4, custom };
enum class Fov : std::uint8_t { standard, letterbox };

struct RouteKey {
    Route route{};
    std::string endpoint;
    friend bool operator==(const RouteKey&, const RouteKey&) = default;
};

struct Preferences {
    std::optional<std::uint32_t> mode;
    std::array<std::optional<StreamPair>, 3> streams;
    std::optional<Profile> active_profile;
    friend bool operator==(const Preferences&, const Preferences&) = default;
};

struct AppVideo {
    std::uint32_t app_id{};
    std::vector<std::uint32_t> scales;
    std::optional<std::uint32_t> scale;
    std::vector<Fov> fov_choices;
    std::optional<Fov> fov;
};

// The existing owner supplies capabilities and effective readback for one route.
struct Snapshot {
    Scope scope;
    std::string endpoint;
    Revision revision{};
    bool refresh_locked{};
    std::vector<std::uint32_t> mode_choices;
    std::optional<Rate> refresh;
    std::optional<std::uint32_t> effective_mode;
    std::optional<std::uint32_t> restart_mode;
    std::optional<StreamPair> stream;
    std::vector<StreamPair> stream_choices;
    Preferences saved;
    AppVideo video;
    settings::DivisorPreference physics;
};

struct SetMode { std::uint32_t hz{}; };
struct SetStream { Profile profile{}; StreamPair pair; };
struct SetPhysics { std::uint32_t divisor{}; Revision expected{}; };
struct SetScale { std::uint32_t percent{}; };
struct SetFov { Fov value{}; };
using Patch = std::variant<SetMode, SetStream, SetPhysics, SetScale, SetFov>;

struct Receipt {
    Scope scope;
    std::string endpoint;
    std::uint64_t id{};
    Revision expected{};
    std::uint32_t app_id{};
    friend bool operator==(const Receipt&, const Receipt&) = default;
};

struct Request {
    std::uint16_t major{version_major};
    std::uint16_t minor{version_minor};
    Receipt receipt;
    Page page{};
    Patch patch;
};

enum class Outcome : std::uint8_t { applied, restart_required, rejected, stale, unavailable };

struct Reply {
    std::uint16_t major{version_major};
    std::uint16_t minor{version_minor};
    Receipt receipt;
    Outcome outcome{Outcome::unavailable};
    std::optional<Snapshot> readback;
};

enum class Peer : std::uint8_t { settings_ui, owner, unknown };
using ReplyCallback = std::function<void(Reply)>;
using RequestCallback = std::function<void(Request, ReplyCallback)>;

// Implemented by the already-authorized settings owner. Readback completion is
// asynchronous so the owner can wait for its real simulation boundary.
class Owner {
public:
    virtual ~Owner() = default;
    virtual std::optional<Snapshot> current() const = 0;
    virtual void apply(Request request, ReplyCallback complete) = 0;
};

// RPC server entry. The host passes the role resolved by its authenticated
// transport. The owner must recheck revisions when it commits asynchronously.
void dispatch(Peer authenticated_peer, Owner& owner, Request request, ReplyCallback complete);

enum class Control : std::uint8_t {
    mode, scale, physics, fov, profile, encode_size, decode_size,
    encode_width, encode_height, decode_width, decode_height,
    apply_stream, restore_stream,
};

enum class Widget : std::uint8_t { choice, number, button, readback };

struct Field {
    Control control{};
    Widget widget{};
    std::string label;
    std::string value;
    std::vector<std::string> options;
    std::optional<std::size_t> selected;
    bool enabled{};
};

struct Form {
    Page page{};
    bool advanced{};
    std::string route;
    std::string state;
    std::vector<Field> fields;
};

class Controller final {
public:
    // Serialize calls on the UI thread, including authenticated replies.
    [[nodiscard]] bool receive_snapshot(Peer peer, Snapshot snapshot);
    [[nodiscard]] bool detach(Peer peer, Scope scope);
    void set_page(Page page);
    void set_advanced(bool visible);
    [[nodiscard]] Form form() const;
    [[nodiscard]] std::optional<Request> choose(Control control, std::size_t index);
    [[nodiscard]] bool edit(Control control, std::string_view value);
    [[nodiscard]] std::optional<Request> press(Control control);
    [[nodiscard]] bool receive_reply(Peer peer, Reply reply);
    [[nodiscard]] bool transport_unavailable(const Receipt& receipt);

private:
    void restore_draft();
    [[nodiscard]] std::vector<Size> choices(bool encode) const;
    [[nodiscard]] std::optional<StreamPair> draft_pair() const;
    [[nodiscard]] std::optional<Request> send(Patch patch);

    Page page_{Page::video};
    Profile profile_{Profile::index};
    bool advanced_{};
    bool needs_readback_{};
    Epoch last_epoch_{};
    std::uint64_t next_id_{};
    std::optional<Snapshot> snapshot_;
    std::optional<Request> pending_;
    std::array<std::string, 4> dimensions_;
    std::string status_;
};

} // namespace steamvr_cloud::settings_ui
