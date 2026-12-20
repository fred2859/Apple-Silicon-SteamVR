#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <span>

#include <steamvr_cloud/contracts.hpp>

namespace steamvr_cloud::core {

// The wire layout is defined by the codec, independently of C++ object layout.
inline constexpr std::uint32_t wire_magic = 0x43525653; // SVRC in little endian
inline constexpr std::size_t header_size = 48;
inline constexpr std::size_t pose_payload_size = 88;
inline constexpr std::size_t pose_message_size = header_size + pose_payload_size;

enum class MessageKind : std::uint16_t {
    pose = 1,
};

struct Header {
    std::uint32_t magic{wire_magic};
    std::uint16_t major{protocol_major};
    std::uint16_t minor{protocol_minor};
    MessageKind kind{MessageKind::pose};
    std::uint16_t flags{};
    std::uint32_t bytes{pose_message_size};
    SessionId session_id{};
    Epoch epoch{};
    std::uint64_t sequence{};
    HostNs host_ns{};
};

struct PosePayload {
    std::uint32_t device{};
    std::uint32_t space{};
    std::uint32_t validity{};
    std::uint32_t origin_revision{};
    HostNs sample_ns{};
    HostNs target_ns{};
    std::array<float, 3> position{};
    std::array<float, 4> orientation_xyzw{};
    std::array<float, 3> linear{};
    std::array<float, 3> angular{};
    std::uint32_t reserved{};
};

struct PoseMessage {
    Header header{};
    PosePayload pose{};
};

using PoseBytes = std::array<std::byte, pose_message_size>;

struct MinorVersionPolicy {
    std::uint16_t negotiated_minor{protocol_minor};
};

enum class WireError : std::uint8_t {
    none,
    truncated_header,
    invalid_magic,
    unsupported_major,
    unsupported_minor,
    unsupported_kind,
    unsupported_flags,
    invalid_length,
    nonzero_reserved,
    nonfinite_pose,
};

struct PoseDecodeResult {
    WireError error{};
    PoseMessage message{};

    [[nodiscard]] explicit operator bool() const noexcept {
        return error == WireError::none;
    }
};

// Encoding always emits v1.0. Output is left untouched on failure.
[[nodiscard]] WireError encode_pose(const PoseMessage& message, PoseBytes& output) noexcept;

// A negotiated newer minor permits only an appended tail on a known v1 message.
[[nodiscard]] PoseDecodeResult decode_pose(
    std::span<const std::byte> bytes,
    MinorVersionPolicy policy = {}) noexcept;

} // namespace steamvr_cloud::core
