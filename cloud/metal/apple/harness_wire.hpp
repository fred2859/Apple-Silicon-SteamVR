#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <span>

#include <steamvr_cloud/metal/stereo_pool.hpp>

namespace steamvr_cloud::metal::harness {

enum class Operation : std::uint16_t {
    register_slot = 1,
    reserve_submit,
    producer_completed,
    release,
    producer_failed,
    producer_device_removed,
};

struct Record {
    Operation operation;
    Frame frame;
    Geometry geometry;
};

using Bytes = std::array<std::byte, 96>;

[[nodiscard]] Bytes encode(const Record& record) noexcept;
[[nodiscard]] std::optional<Record> decode(std::span<const std::byte> bytes) noexcept;

} // namespace steamvr_cloud::metal::harness
