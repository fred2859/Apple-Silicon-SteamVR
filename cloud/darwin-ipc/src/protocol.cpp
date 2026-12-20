#include <steamvr_cloud/darwin_ipc/protocol.hpp>
#include <steamvr_cloud/core/wire.hpp>

#include <algorithm>
#include <utility>

namespace steamvr_cloud::darwin_ipc {
namespace {

static_assert(header_bytes == core::header_size);

template <typename UInt>
UInt read(std::span<const std::byte> bytes, std::size_t offset) noexcept {
    std::uint64_t result{};
    for (std::size_t index = 0; index < sizeof(UInt); ++index) {
        result |= std::to_integer<std::uint64_t>(bytes[offset + index]) << (8 * index);
    }
    return static_cast<UInt>(result);
}

template <typename UInt>
void write(std::span<std::byte> bytes, std::size_t offset, UInt value) noexcept {
    for (std::size_t index = 0; index < sizeof(UInt); ++index) {
        bytes[offset + index] = std::byte((value >> (8 * index)) & 0xff);
    }
}

Status validate(const Request& request) noexcept {
    if (request.session == 0 || request.epoch == 0 || request.sequence == 0) {
        return Status::invalid_identity;
    }
    if (request.metadata.size() > max_metadata) {
        return Status::invalid_wire;
    }
    switch (request.kind) {
    case Kind::open:
        if (!request.metadata.empty() ||
            (request.selector != static_cast<std::uint32_t>(Route::index_native) &&
             request.selector != static_cast<std::uint32_t>(Route::pico_physical) &&
             request.selector != static_cast<std::uint32_t>(Route::index_pico_external))) {
            return Status::invalid_wire;
        }
        break;
    case Kind::register_slot:
    case Kind::submit_slot:
    case Kind::release_slot:
        if (request.selector >= max_slots) {
            return Status::invalid_wire;
        }
        break;
    case Kind::close:
        if (!request.metadata.empty() || request.selector != 0) {
            return Status::invalid_wire;
        }
        break;
    default:
        return Status::invalid_wire;
    }
    return Status::ok;
}

} // namespace

Status decode(std::span<const std::byte> frame, Request& request) noexcept {
    if (frame.size() < header_bytes + selector_bytes || frame.size() > max_frame ||
        read<std::uint32_t>(frame, 0) != core::wire_magic ||
        read<std::uint32_t>(frame, 12) != frame.size() ||
        read<std::uint16_t>(frame, 10) != 0) {
        return Status::invalid_wire;
    }
    if (read<std::uint16_t>(frame, 4) != protocol_major ||
        read<std::uint16_t>(frame, 6) != protocol_minor) {
        return Status::unsupported_version;
    }
    const Request decoded{
        static_cast<Kind>(read<std::uint16_t>(frame, 8)),
        read<SessionId>(frame, 16),
        read<Epoch>(frame, 24),
        read<std::uint64_t>(frame, 32),
        read<HostNs>(frame, 40),
        read<std::uint32_t>(frame, header_bytes),
        frame.subspan(header_bytes + selector_bytes),
    };
    const auto status = validate(decoded);
    if (status == Status::ok) {
        request = decoded;
    }
    return status;
}

Status encode(const Request& request, std::vector<std::byte>& frame) {
    const auto status = validate(request);
    if (status != Status::ok) {
        return status;
    }
    std::vector<std::byte> encoded(header_bytes + selector_bytes + request.metadata.size());
    write(encoded, 0, core::wire_magic);
    write(encoded, 4, protocol_major);
    write(encoded, 6, protocol_minor);
    write(encoded, 8, static_cast<std::uint16_t>(request.kind));
    write(encoded, 12, static_cast<std::uint32_t>(encoded.size()));
    write(encoded, 16, request.session);
    write(encoded, 24, request.epoch);
    write(encoded, 32, request.sequence);
    write(encoded, 40, request.host_ns);
    write(encoded, header_bytes, request.selector);
    std::ranges::copy(request.metadata, encoded.begin() + header_bytes + selector_bytes);
    frame = std::move(encoded);
    return Status::ok;
}

Status PeerGate::check(Peer peer, const Request& request) const noexcept {
    if (peer == 0) {
        return Status::wrong_peer;
    }
    if (const auto status = validate(request); status != Status::ok) {
        return status;
    }
    if (request.kind == Kind::open) {
        if (owner_.peer != 0) {
            return Status::busy;
        }
        if (request.selector != static_cast<std::uint32_t>(route_)) {
            return Status::wrong_peer;
        }
        return request.epoch > last_epoch_ ? Status::ok : Status::stale_epoch;
    }
    if (owner_.peer != peer || owner_.session != request.session) {
        return Status::wrong_peer;
    }
    if (owner_.epoch != request.epoch) {
        return Status::stale_epoch;
    }
    if (request.sequence <= last_sequence_) {
        return Status::replay;
    }
    if (request.kind == Kind::close) {
        return Status::ok;
    }
    const bool needs_registration = request.kind == Kind::register_slot;
    return registered_[request.selector] == needs_registration ? Status::wrong_phase : Status::ok;
}

Status PeerGate::commit(Peer peer, const Request& request) noexcept {
    if (const auto status = check(peer, request); status != Status::ok) {
        return status;
    }
    last_sequence_ = request.sequence;
    switch (request.kind) {
    case Kind::open:
        owner_ = {peer, request.session, request.epoch};
        last_epoch_ = request.epoch;
        break;
    case Kind::register_slot:
        registered_[request.selector] = true;
        break;
    case Kind::close:
        (void)disconnect(peer);
        break;
    case Kind::submit_slot:
    case Kind::release_slot:
        break;
    }
    return Status::ok;
}

Owner PeerGate::disconnect(Peer peer) noexcept {
    if (peer == 0 || owner_.peer != peer) {
        return {};
    }
    const auto disconnected = owner_;
    owner_ = {};
    registered_.fill(false);
    last_sequence_ = 0;
    return disconnected;
}

} // namespace steamvr_cloud::darwin_ipc
