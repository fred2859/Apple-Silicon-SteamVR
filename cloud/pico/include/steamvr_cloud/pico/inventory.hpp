#pragma once

#include <cstdint>
#include <span>
#include <string_view>

#include "steamvr_cloud/contracts.hpp"

namespace steamvr_cloud::pico {

enum class Build : std::uint8_t { connect_10_6_6, connect_10_6_7 };

enum class Prerequisite : std::uint8_t {
    authorized_build,
    mac_modules,
    endpoint,
    route_authority,
    settings_readback,
    clock,
    pose,
    audio,
    video,
    driver,
    haptics,
    decoder,
    count,
};

using PrerequisiteMask = std::uint32_t;

[[nodiscard]] constexpr PrerequisiteMask bit(Prerequisite value) noexcept {
    auto index = static_cast<std::uint8_t>(value);
    return index < static_cast<std::uint8_t>(Prerequisite::count)
               ? PrerequisiteMask{1} << index
               : 0;
}

inline constexpr auto all_prerequisites =
    (PrerequisiteMask{1} << static_cast<std::uint8_t>(Prerequisite::count)) - 1;

enum class EvidenceState : std::uint8_t { missing, offline_reference, reviewed };

struct InventoryRecord {
    Route route;
    Prerequisite prerequisite;
    EvidenceState state;
    std::string_view source;
    std::string_view locator;
    std::string_view observation;
    std::string_view reviewed_at_utc;
};

struct BuildInventory {
    Build build;
    std::string_view version;
    std::span<const InventoryRecord> records;
};

enum class ReviewStatus : std::uint8_t {
    unsupported_route,
    unsupported_build,
    missing_evidence,
    evidence_reviewed,
};

struct Review {
    ReviewStatus status;
    PrerequisiteMask missing;
};

[[nodiscard]] constexpr bool is_external(Route route) noexcept {
    return route == Route::pico_physical || route == Route::index_pico_external;
}

[[nodiscard]] std::span<const BuildInventory> inventory() noexcept;
[[nodiscard]] Review review_live(Route route, Build build) noexcept;

} // namespace steamvr_cloud::pico
