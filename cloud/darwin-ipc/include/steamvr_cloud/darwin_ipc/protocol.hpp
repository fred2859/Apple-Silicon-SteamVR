#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>
#include <vector>

#include <steamvr_cloud/contracts.hpp>

namespace steamvr_cloud::darwin_ipc {

enum class Kind : std::uint16_t {
    open = 2,
    register_slot,
    submit_slot,
    release_slot,
    close,
};

enum class Status : std::uint16_t {
    ok,
    invalid_wire,
    unsupported_version,
    invalid_handles,
    invalid_identity,
    stale_epoch,
    wrong_peer,
    replay,
    busy,
    wrong_phase,
    rejected,
    disconnected,
    transport_failed,
};

inline constexpr std::size_t header_bytes = 48;
inline constexpr std::size_t selector_bytes = 4;
inline constexpr std::size_t max_metadata = 1024;
inline constexpr std::size_t max_frame = header_bytes + selector_bytes + max_metadata;
inline constexpr std::size_t max_slots = 16;

struct Request {
    Kind kind{};
    SessionId session{};
    Epoch epoch{};
    std::uint64_t sequence{};
    HostNs host_ns{};
    // Route for open, zero for close, or a slot index.
    std::uint32_t selector{};
    std::span<const std::byte> metadata;
};

// On success, request.metadata aliases the caller's frame.
[[nodiscard]] Status decode(std::span<const std::byte> frame, Request& request) noexcept;
[[nodiscard]] Status encode(const Request& request, std::vector<std::byte>& frame);

using Peer = std::uint64_t;

struct Owner {
    Peer peer{};
    SessionId session{};
    Epoch epoch{};
};

// Used by one serialized control dispatcher. Call commit only after a
// successful check and trusted delegate acceptance, without intervening calls.
class PeerGate {
public:
    explicit PeerGate(Route route) : route_(route) {}
    [[nodiscard]] Status check(Peer peer, const Request& request) const noexcept;
    [[nodiscard]] Status commit(Peer peer, const Request& request) noexcept;
    [[nodiscard]] Owner disconnect(Peer peer) noexcept;

private:
    Route route_;
    Owner owner_{};
    Epoch last_epoch_{};
    std::uint64_t last_sequence_{};
    std::array<bool, max_slots> registered_{};
};

} // namespace steamvr_cloud::darwin_ipc
