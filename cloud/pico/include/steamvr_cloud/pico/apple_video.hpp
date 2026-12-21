#pragma once

#include <cstdint>

namespace steamvr_cloud::pico::apple {

enum class Codec : std::uint8_t { h264, hevc };
enum class HardwareDecode : std::uint8_t { unavailable, reported_supported, reported_unsupported };

// Reports the local VideoToolbox codec-level query. This cannot enroll an
// endpoint or qualify a codec profile, frame layout, size, output or route.
[[nodiscard]] HardwareDecode query_hardware_decode(Codec codec) noexcept;

} // namespace steamvr_cloud::pico::apple
