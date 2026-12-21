#include <steamvr_cloud/settings_ui/wire.hpp>

#include <type_traits>

namespace steamvr_cloud::settings_ui {
namespace {

constexpr std::uint32_t request_magic = 0x51524353; // SCRQ
constexpr std::uint32_t reply_magic = 0x50524353;   // SCRP
constexpr std::uint32_t snapshot_magic = 0x4e524353; // SCRN

class Writer {
public:
    template<typename Number>
    void put(Number value) {
        static_assert(std::is_unsigned_v<Number>);
        for (std::size_t byte = 0; byte < sizeof(Number); ++byte) {
            bytes_.push_back(static_cast<std::byte>((static_cast<std::uint64_t>(value) >> (8 * byte)) & 0xff));
        }
    }

    template<typename Value, typename WriteValue>
    void optional(const std::optional<Value>& value, WriteValue write_value) {
        put<std::uint8_t>(value ? 1 : 0);
        if (value) {
            write_value(*value);
        }
    }

    template<typename Value, typename WriteValue>
    void vector(const std::vector<Value>& values, std::size_t max, WriteValue write_value) {
        if (values.size() > max) {
            ok_ = false;
            return;
        }
        put<std::uint8_t>(static_cast<std::uint8_t>(values.size()));
        for (const auto& value : values) {
            write_value(value);
        }
    }

    void endpoint(std::string_view name) {
        if (name.empty() || name.size() > pico::max_endpoint_id_bytes) {
            ok_ = false;
            return;
        }
        put<std::uint8_t>(static_cast<std::uint8_t>(name.size()));
        for (const char byte : name) {
            put<std::uint8_t>(static_cast<std::uint8_t>(byte));
        }
    }

    [[nodiscard]] std::optional<WireBytes> finish() {
        return ok_ && bytes_.size() <= max_wire_bytes ? std::optional{std::move(bytes_)} : std::nullopt;
    }

private:
    WireBytes bytes_;
    bool ok_{true};
};

class Reader {
public:
    explicit Reader(std::span<const std::byte> bytes)
        : bytes_(bytes), ok_(!bytes.empty() && bytes.size() <= max_wire_bytes) {}

    template<typename Number>
    Number get() {
        static_assert(std::is_unsigned_v<Number>);
        if (!ok_ || bytes_.size() < sizeof(Number)) {
            ok_ = false;
            return 0;
        }
        std::uint64_t value{};
        for (std::size_t byte = 0; byte < sizeof(Number); ++byte) {
            value |= std::to_integer<std::uint64_t>(bytes_[byte]) << (8 * byte);
        }
        bytes_ = bytes_.subspan(sizeof(Number));
        return static_cast<Number>(value);
    }

    bool flag() {
        const auto value = get<std::uint8_t>();
        require(value <= 1);
        return value == 1;
    }

    template<typename ReadValue>
    auto optional(ReadValue read_value) -> std::optional<decltype(read_value())> {
        return flag() ? std::optional{read_value()} : std::nullopt;
    }

    template<typename ReadValue>
    auto vector(std::size_t max, ReadValue read_value) -> std::vector<decltype(read_value())> {
        const auto count = get<std::uint8_t>();
        require(count <= max);
        std::vector<decltype(read_value())> values;
        for (std::uint8_t i = 0; ok_ && i < count; ++i) {
            values.push_back(read_value());
        }
        return values;
    }

    std::string endpoint() {
        const auto size = get<std::uint8_t>();
        require(size != 0 && size <= pico::max_endpoint_id_bytes && size <= bytes_.size());
        std::string name;
        for (std::uint8_t i = 0; ok_ && i < size; ++i) {
            name.push_back(static_cast<char>(get<std::uint8_t>()));
        }
        return name;
    }

    void require(bool condition) { ok_ = ok_ && condition; }
    [[nodiscard]] bool done() const { return ok_ && bytes_.empty(); }

private:
    std::span<const std::byte> bytes_;
    bool ok_;
};

void put_scope(Writer& out, Scope scope) {
    out.put(static_cast<std::uint8_t>(scope.route));
    out.put(scope.session);
    out.put(scope.epoch);
}

Scope get_scope(Reader& in) {
    const auto route = static_cast<Route>(in.get<std::uint8_t>());
    const Scope scope{route, in.get<SessionId>(), in.get<Epoch>()};
    in.require((route == Route::index_native || route == Route::pico_physical || route == Route::index_pico_external)
               && scope.session != 0 && scope.epoch != 0);
    return scope;
}

void put_receipt(Writer& out, const Receipt& receipt) {
    put_scope(out, receipt.scope);
    out.endpoint(receipt.endpoint);
    out.put(receipt.id);
    out.put(receipt.expected);
    out.put(receipt.app_id);
}

Receipt get_receipt(Reader& in) {
    Receipt result{get_scope(in), in.endpoint(), in.get<std::uint64_t>(), in.get<Revision>(), in.get<std::uint32_t>()};
    in.require(result.id != 0);
    return result;
}

void put_size(Writer& out, Size size) {
    out.put(size.width);
    out.put(size.height);
    out.put(static_cast<std::uint8_t>(size.unit));
}

Size get_size(Reader& in) {
    const Size size{in.get<std::uint32_t>(), in.get<std::uint32_t>(), static_cast<SizeUnit>(in.get<std::uint8_t>())};
    in.require(size.width != 0 && size.height != 0 && (size.unit == SizeUnit::per_eye || size.unit == SizeUnit::packed));
    return size;
}

void put_pair(Writer& out, StreamPair pair) {
    put_size(out, pair.encode);
    put_size(out, pair.decode);
}

StreamPair get_pair(Reader& in) {
    return {get_size(in), get_size(in)};
}

Profile get_profile(Reader& in) {
    const auto value = static_cast<Profile>(in.get<std::uint8_t>());
    in.require(value <= Profile::custom);
    return value;
}

Fov get_fov(Reader& in) {
    const auto value = static_cast<Fov>(in.get<std::uint8_t>());
    in.require(value == Fov::standard || value == Fov::letterbox);
    return value;
}

void put_snapshot(Writer& out, const Snapshot& view) {
    const auto u32 = [&](std::uint32_t value) { out.put(value); };
    const auto pair = [&](StreamPair value) { put_pair(out, value); };
    const auto fov = [&](Fov value) { out.put(static_cast<std::uint8_t>(value)); };
    put_scope(out, view.scope);
    out.endpoint(view.endpoint);
    out.put(view.revision);
    out.put<std::uint8_t>(view.refresh_locked ? 1 : 0);
    out.vector(view.mode_choices, 4, u32);
    out.optional(view.refresh, [&](Rate rate) { out.put(rate.numerator); out.put(rate.denominator); });
    out.optional(view.effective_mode, u32);
    out.optional(view.restart_mode, u32);
    out.optional(view.stream, pair);
    out.vector(view.stream_choices, pico::max_capability_choices, pair);
    out.optional(view.saved.mode, u32);
    for (const auto& value : view.saved.streams) {
        out.optional(value, pair);
    }
    out.optional(view.saved.active_profile, [&](Profile profile) { out.put(static_cast<std::uint8_t>(profile)); });
    out.put(view.video.app_id);
    out.vector(view.video.scales, 32, u32);
    out.optional(view.video.scale, u32);
    out.vector(view.video.fov_choices, 2, fov);
    out.optional(view.video.fov, fov);
    out.put(view.physics.divisor);
    out.put(view.physics.revision);
}

Snapshot get_snapshot(Reader& in) {
    const auto u32 = [&] { return in.get<std::uint32_t>(); };
    const auto pair = [&] { return get_pair(in); };
    const auto fov = [&] { return get_fov(in); };
    Snapshot view{};
    view.scope = get_scope(in);
    view.endpoint = in.endpoint();
    view.revision = in.get<Revision>();
    view.refresh_locked = in.flag();
    view.mode_choices = in.vector(4, u32);
    view.refresh = in.optional([&] {
        const Rate rate{u32(), u32()};
        in.require(rate.valid());
        return rate;
    });
    view.effective_mode = in.optional(u32);
    view.restart_mode = in.optional(u32);
    view.stream = in.optional(pair);
    view.stream_choices = in.vector(pico::max_capability_choices, pair);
    view.saved.mode = in.optional(u32);
    for (auto& value : view.saved.streams) {
        value = in.optional(pair);
    }
    view.saved.active_profile = in.optional([&] { return get_profile(in); });
    view.video.app_id = u32();
    view.video.scales = in.vector(32, u32);
    view.video.scale = in.optional(u32);
    view.video.fov_choices = in.vector(2, fov);
    view.video.fov = in.optional(fov);
    view.physics = {u32(), in.get<Revision>()};
    in.require(view.physics.divisor >= 1 && view.physics.divisor <= 4);
    return view;
}

enum class Tag : std::uint8_t { mode = 1, stream, physics, scale, fov };

void put_patch(Writer& out, const Patch& patch) {
    std::visit([&](const auto& edit) {
        using Edit = std::decay_t<decltype(edit)>;
        if constexpr (std::is_same_v<Edit, SetMode>) {
            out.put(static_cast<std::uint8_t>(Tag::mode));
            out.put(edit.hz);
        } else if constexpr (std::is_same_v<Edit, SetStream>) {
            out.put(static_cast<std::uint8_t>(Tag::stream));
            out.put(static_cast<std::uint8_t>(edit.profile));
            put_pair(out, edit.pair);
        } else if constexpr (std::is_same_v<Edit, SetPhysics>) {
            out.put(static_cast<std::uint8_t>(Tag::physics));
            out.put(edit.divisor);
            out.put(edit.expected);
        } else if constexpr (std::is_same_v<Edit, SetScale>) {
            out.put(static_cast<std::uint8_t>(Tag::scale));
            out.put(edit.percent);
        } else {
            out.put(static_cast<std::uint8_t>(Tag::fov));
            out.put(static_cast<std::uint8_t>(edit.value));
        }
    }, patch);
}

Patch get_patch(Reader& in) {
    switch (static_cast<Tag>(in.get<std::uint8_t>())) {
    case Tag::mode: {
        const auto hz = in.get<std::uint32_t>();
        in.require(hz != 0);
        return SetMode{hz};
    }
    case Tag::stream: return SetStream{get_profile(in), get_pair(in)};
    case Tag::physics: {
        const SetPhysics physics{in.get<std::uint32_t>(), in.get<Revision>()};
        in.require(physics.divisor >= 1 && physics.divisor <= 4);
        return physics;
    }
    case Tag::scale: {
        const auto scale = in.get<std::uint32_t>();
        in.require(scale != 0);
        return SetScale{scale};
    }
    case Tag::fov: return SetFov{get_fov(in)};
    }
    in.require(false);
    return SetMode{};
}

bool valid_version(std::uint16_t major, std::uint16_t minor) {
    return major == version_major && minor == version_minor;
}

} // namespace

std::optional<WireBytes> encode_request(const Request& request) {
    Writer out;
    out.put(request_magic);
    out.put(request.major);
    out.put(request.minor);
    put_receipt(out, request.receipt);
    out.put(static_cast<std::uint8_t>(request.page));
    put_patch(out, request.patch);
    return out.finish();
}

std::optional<WireBytes> encode_reply(const Reply& reply) {
    Writer out;
    out.put(reply_magic);
    out.put(reply.major);
    out.put(reply.minor);
    put_receipt(out, reply.receipt);
    out.put(static_cast<std::uint8_t>(reply.outcome));
    out.optional(reply.readback, [&](const auto& view) { put_snapshot(out, view); });
    return out.finish();
}

std::optional<WireBytes> encode_snapshot(const Snapshot& snapshot) {
    Writer out;
    out.put(snapshot_magic);
    out.put(version_major);
    out.put(version_minor);
    put_snapshot(out, snapshot);
    return out.finish();
}

std::optional<Request> decode_request(std::span<const std::byte> bytes) {
    Reader in(bytes);
    in.require(in.get<std::uint32_t>() == request_magic);
    const auto major = in.get<std::uint16_t>();
    const auto minor = in.get<std::uint16_t>();
    in.require(valid_version(major, minor));
    auto receipt = get_receipt(in);
    const auto page = static_cast<Page>(in.get<std::uint8_t>());
    in.require(page == Page::video || page == Page::pico_connect);
    auto patch = get_patch(in);
    return in.done() ? std::optional{Request{major, minor, std::move(receipt), page, std::move(patch)}} : std::nullopt;
}

std::optional<Reply> decode_reply(std::span<const std::byte> bytes) {
    Reader in(bytes);
    in.require(in.get<std::uint32_t>() == reply_magic);
    const auto major = in.get<std::uint16_t>();
    const auto minor = in.get<std::uint16_t>();
    in.require(valid_version(major, minor));
    auto receipt = get_receipt(in);
    const auto outcome = static_cast<Outcome>(in.get<std::uint8_t>());
    in.require(outcome <= Outcome::unavailable);
    auto readback = in.optional([&] { return get_snapshot(in); });
    in.require(readback.has_value() == (outcome == Outcome::applied || outcome == Outcome::restart_required));
    return in.done() ? std::optional{Reply{major, minor, std::move(receipt), outcome, std::move(readback)}} : std::nullopt;
}

std::optional<Snapshot> decode_snapshot(std::span<const std::byte> bytes) {
    Reader in(bytes);
    in.require(in.get<std::uint32_t>() == snapshot_magic);
    const auto major = in.get<std::uint16_t>();
    const auto minor = in.get<std::uint16_t>();
    in.require(valid_version(major, minor));
    auto snapshot = get_snapshot(in);
    return in.done() ? std::optional{std::move(snapshot)} : std::nullopt;
}

void dispatch_wire(Peer authenticated_peer, Owner& owner,
                   std::span<const std::byte> bytes, WireReplyCallback complete) {
    if (auto request = decode_request(bytes)) {
        dispatch(authenticated_peer, owner, std::move(*request), [complete = std::move(complete)](Reply reply) {
            complete(encode_reply(reply));
        });
    } else {
        complete(std::nullopt);
    }
}

} // namespace steamvr_cloud::settings_ui
