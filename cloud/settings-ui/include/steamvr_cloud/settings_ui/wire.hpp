#pragma once

#include <steamvr_cloud/settings_ui/model.hpp>

#include <cstddef>
#include <span>

namespace steamvr_cloud::settings_ui {

inline constexpr std::size_t max_wire_bytes = 4096;
using WireBytes = std::vector<std::byte>;
using WireReplyCallback = std::function<void(std::optional<WireBytes>)>;

// Transport adapters use this bounded, little-endian request/reply format.
[[nodiscard]] std::optional<WireBytes> encode_request(const Request& request);
[[nodiscard]] std::optional<WireBytes> encode_reply(const Reply& reply);
[[nodiscard]] std::optional<WireBytes> encode_snapshot(const Snapshot& snapshot);
[[nodiscard]] std::optional<Request> decode_request(std::span<const std::byte> bytes);
[[nodiscard]] std::optional<Reply> decode_reply(std::span<const std::byte> bytes);
[[nodiscard]] std::optional<Snapshot> decode_snapshot(std::span<const std::byte> bytes);

// A malformed message produces an empty transport reply and never reaches the owner.
void dispatch_wire(Peer authenticated_peer, Owner& owner,
                   std::span<const std::byte> bytes, WireReplyCallback complete);

} // namespace steamvr_cloud::settings_ui
