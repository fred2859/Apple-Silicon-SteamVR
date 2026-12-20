#include <steamvr_cloud/core/wire.hpp>

#include <algorithm>
#include <bit>
#include <cmath>
#include <limits>

namespace steamvr_cloud::core {
namespace {

static_assert(sizeof(float) == sizeof(std::uint32_t));
static_assert(std::numeric_limits<float>::is_iec559 && std::numeric_limits<float>::digits == 24);

template <typename UInt>
UInt read_integer(std::span<const std::byte> bytes, std::size_t offset) noexcept {
    std::uint64_t value = 0;
    for (std::size_t index = 0; index < sizeof(UInt); ++index) {
        value |= std::to_integer<std::uint64_t>(bytes[offset + index]) << (8 * index);
    }
    return static_cast<UInt>(value);
}

template <typename UInt>
void write_integer(std::span<std::byte> bytes, std::size_t offset, UInt value) noexcept {
    for (std::size_t index = 0; index < sizeof(UInt); ++index) {
        bytes[offset + index] = std::byte((value >> (8 * index)) & 0xff);
    }
}

template <std::size_t Count>
void read_floats(std::span<const std::byte> bytes, std::size_t offset,
                 std::array<float, Count>& values) noexcept {
    for (auto& value : values) {
        value = std::bit_cast<float>(read_integer<std::uint32_t>(bytes, offset));
        offset += sizeof(float);
    }
}

template <std::size_t Count>
void write_floats(std::span<std::byte> bytes, std::size_t offset,
                  const std::array<float, Count>& values) noexcept {
    for (float value : values) {
        write_integer(bytes, offset, std::bit_cast<std::uint32_t>(value));
        offset += sizeof(float);
    }
}

WireError validate_header(const Header& header, std::size_t received,
                          MinorVersionPolicy policy) noexcept {
    if (header.magic != wire_magic) {
        return WireError::invalid_magic;
    }
    if (header.major != protocol_major) {
        return WireError::unsupported_major;
    }
    const auto allowed_minor = std::max(protocol_minor, policy.negotiated_minor);
    if (header.minor != protocol_minor && header.minor != allowed_minor) {
        return WireError::unsupported_minor;
    }
    if (header.kind != MessageKind::pose) {
        return WireError::unsupported_kind;
    }
    if (header.flags != 0) {
        return WireError::unsupported_flags;
    }
    if (header.bytes != received || received < pose_message_size ||
        (header.minor == protocol_minor && received != pose_message_size)) {
        return WireError::invalid_length;
    }
    return WireError::none;
}

WireError validate_pose(const PosePayload& pose) noexcept {
    if (pose.reserved != 0) {
        return WireError::nonzero_reserved;
    }
    const auto finite = [](float value) { return std::isfinite(value); };
    if (!std::ranges::all_of(pose.position, finite) ||
        !std::ranges::all_of(pose.orientation_xyzw, finite) ||
        !std::ranges::all_of(pose.linear, finite) ||
        !std::ranges::all_of(pose.angular, finite)) {
        return WireError::nonfinite_pose;
    }
    return WireError::none;
}

} // namespace

WireError encode_pose(const PoseMessage& message, PoseBytes& output) noexcept {
    const auto& header = message.header;
    const auto& pose = message.pose;
    const auto header_error = validate_header(header, output.size(), {});
    if (header_error != WireError::none) {
        return header_error;
    }
    const auto pose_error = validate_pose(pose);
    if (pose_error != WireError::none) {
        return pose_error;
    }

    write_integer(output, 0, header.magic);
    write_integer(output, 4, header.major);
    write_integer(output, 6, header.minor);
    write_integer(output, 8, static_cast<std::uint16_t>(header.kind));
    write_integer(output, 10, header.flags);
    write_integer(output, 12, header.bytes);
    write_integer(output, 16, header.session_id);
    write_integer(output, 24, header.epoch);
    write_integer(output, 32, header.sequence);
    write_integer(output, 40, header.host_ns);

    const auto payload = std::span(output).subspan<header_size>();
    write_integer(payload, 0, pose.device);
    write_integer(payload, 4, pose.space);
    write_integer(payload, 8, pose.validity);
    write_integer(payload, 12, pose.origin_revision);
    write_integer(payload, 16, pose.sample_ns);
    write_integer(payload, 24, pose.target_ns);
    write_floats(payload, 32, pose.position);
    write_floats(payload, 44, pose.orientation_xyzw);
    write_floats(payload, 60, pose.linear);
    write_floats(payload, 72, pose.angular);
    write_integer(payload, 84, pose.reserved);
    return WireError::none;
}

PoseDecodeResult decode_pose(std::span<const std::byte> bytes, MinorVersionPolicy policy) noexcept {
    if (bytes.size() < header_size) {
        return {WireError::truncated_header};
    }
    const Header header{
        read_integer<std::uint32_t>(bytes, 0),
        read_integer<std::uint16_t>(bytes, 4),
        read_integer<std::uint16_t>(bytes, 6),
        static_cast<MessageKind>(read_integer<std::uint16_t>(bytes, 8)),
        read_integer<std::uint16_t>(bytes, 10),
        read_integer<std::uint32_t>(bytes, 12),
        read_integer<SessionId>(bytes, 16),
        read_integer<Epoch>(bytes, 24),
        read_integer<std::uint64_t>(bytes, 32),
        read_integer<HostNs>(bytes, 40),
    };
    const auto header_error = validate_header(header, bytes.size(), policy);
    if (header_error != WireError::none) {
        return {header_error};
    }

    const auto payload = bytes.subspan(header_size, pose_payload_size);
    PosePayload pose{};
    pose.device = read_integer<std::uint32_t>(payload, 0);
    pose.space = read_integer<std::uint32_t>(payload, 4);
    pose.validity = read_integer<std::uint32_t>(payload, 8);
    pose.origin_revision = read_integer<std::uint32_t>(payload, 12);
    pose.sample_ns = read_integer<HostNs>(payload, 16);
    pose.target_ns = read_integer<HostNs>(payload, 24);
    read_floats(payload, 32, pose.position);
    read_floats(payload, 44, pose.orientation_xyzw);
    read_floats(payload, 60, pose.linear);
    read_floats(payload, 72, pose.angular);
    pose.reserved = read_integer<std::uint32_t>(payload, 84);
    const auto pose_error = validate_pose(pose);
    if (pose_error != WireError::none) {
        return {pose_error};
    }
    return {WireError::none, {header, pose}};
}

} // namespace steamvr_cloud::core
