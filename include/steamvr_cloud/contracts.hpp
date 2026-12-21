#pragma once

#include <cstdint>

namespace steamvr_cloud {

using SessionId = std::uint64_t;
using Epoch = std::uint64_t;
using Revision = std::uint64_t;
using HostNs = std::uint64_t;

inline constexpr std::uint16_t protocol_major = 1;
inline constexpr std::uint16_t protocol_minor = 0;

enum class Route : std::uint8_t {
    index_native = 1,
    pico_physical = 2,
    index_pico_external = 3,
};

// A positive rational in Hz. The consumer validates the range and may
// normalize equivalent values. Zero in either field means unconfirmed.
struct Rate {
    std::uint32_t numerator{};
    std::uint32_t denominator{};

    [[nodiscard]] constexpr bool valid() const noexcept {
        return numerator != 0 && denominator != 0;
    }
};

} // namespace steamvr_cloud
