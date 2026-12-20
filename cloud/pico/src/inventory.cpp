#include "steamvr_cloud/pico/inventory.hpp"

#include <array>

namespace steamvr_cloud::pico {
namespace {

constexpr InventoryRecord missing(Route route, Prerequisite prerequisite,
                                  std::string_view observation) {
    return {route, prerequisite, EvidenceState::missing, {}, {}, observation, {}};
}

constexpr std::array missing_build_records = {
    missing(Route::pico_physical, Prerequisite::authorized_build,
            "Authorized exact version and artifact identity unavailable"),
    missing(Route::pico_physical, Prerequisite::mac_modules,
            "Signed Mac application, modules, helpers and entitlements unavailable"),
    missing(Route::pico_physical, Prerequisite::endpoint,
            "Authorized physical PICO discovery and endpoint identity unavailable"),
    missing(Route::pico_physical, Prerequisite::route_authority,
            "PICO OS rate authority and physical attach, loss and detach events unavailable"),
    InventoryRecord{Route::pico_physical, Prerequisite::settings_readback,
                    EvidenceState::offline_reference, "tools/steamvr_pico_oracle",
                    "stream_settings.py, settings_oracle.py",
                    "Synthetic pairs, edits and effective readback rules", {}},
    InventoryRecord{Route::pico_physical, Prerequisite::clock,
                    EvidenceState::offline_reference, "tools/steamvr_pico_oracle",
                    "session_timing.py", "Synthetic timing from a common predicted-time clock", {}},
    missing(Route::pico_physical, Prerequisite::pose,
            "Authorized pose schema, space, timing and delivery endpoint unavailable"),
    missing(Route::pico_physical, Prerequisite::audio,
            "Authorized audio endpoints, directions, formats and clock behavior unavailable"),
    missing(Route::pico_physical, Prerequisite::video,
            "Authorized encode formats, transport framing and negotiated sizes unavailable"),
    missing(Route::pico_physical, Prerequisite::driver,
            "Authorized Mac/SteamVR driver entry points and lifecycle bindings unavailable"),
    missing(Route::pico_physical, Prerequisite::haptics,
            "Authorized target capabilities, bindings and lifecycle behavior unavailable"),
    missing(Route::pico_physical, Prerequisite::decoder,
            "Authorized decoder endpoint, codec profiles, dimensions and timestamps unavailable"),
    missing(Route::index_pico_external, Prerequisite::authorized_build,
            "Authorized exact version and artifact identity unavailable"),
    missing(Route::index_pico_external, Prerequisite::mac_modules,
            "Signed Mac application, modules, helpers and entitlements unavailable"),
    missing(Route::index_pico_external, Prerequisite::endpoint,
            "Authorized external Index discovery and endpoint identity unavailable"),
    missing(Route::index_pico_external, Prerequisite::route_authority,
            "External Index ownership, effective display rate and attachment events unavailable"),
    InventoryRecord{Route::index_pico_external, Prerequisite::settings_readback,
                    EvidenceState::offline_reference, "tools/steamvr_pico_oracle",
                    "stream_settings.py, settings_oracle.py",
                    "Synthetic endpoint-scoped Index preference and effective readback rules", {}},
    InventoryRecord{Route::index_pico_external, Prerequisite::clock,
                    EvidenceState::offline_reference, "tools/steamvr_pico_oracle",
                    "session_timing.py", "Synthetic timing from a common predicted-time clock", {}},
    missing(Route::index_pico_external, Prerequisite::pose,
            "Authorized external Index tracking bindings, timing and delivery endpoint unavailable"),
    missing(Route::index_pico_external, Prerequisite::audio,
            "Authorized external audio endpoints, directions and formats unavailable"),
    missing(Route::index_pico_external, Prerequisite::video,
            "Authorized external video formats, transport and size negotiation unavailable"),
    missing(Route::index_pico_external, Prerequisite::driver,
            "Authorized external Index driver ownership, presentation and shutdown unavailable"),
    missing(Route::index_pico_external, Prerequisite::haptics,
            "Authorized external Index controller targets and bindings unavailable"),
    missing(Route::index_pico_external, Prerequisite::decoder,
            "Authorized external decoder placement, profiles and output capabilities unavailable"),
};

constexpr auto records_10_6_6 = missing_build_records;
constexpr auto records_10_6_7 = missing_build_records;

constexpr std::array builds = {
    BuildInventory{Build::connect_10_6_6, "10.6.6", records_10_6_6},
    BuildInventory{Build::connect_10_6_7, "10.6.7", records_10_6_7},
};

} // namespace

std::span<const BuildInventory> inventory() noexcept {
    return builds;
}

Review review_live(Route route, Build build) noexcept {
    if (!is_external(route)) {
        return {ReviewStatus::unsupported_route, all_prerequisites};
    }
    for (const auto& version : inventory()) {
        if (version.build != build) {
            continue;
        }
        auto outstanding = all_prerequisites;
        PrerequisiteMask seen = 0;
        for (const auto& record : version.records) {
            if (record.route != route) {
                continue;
            }
            const auto requirement = bit(record.prerequisite);
            if (requirement == 0 || (seen & requirement) != 0) {
                return {ReviewStatus::missing_evidence, all_prerequisites};
            }
            seen |= requirement;
            if (record.state == EvidenceState::reviewed && !record.source.empty() &&
                !record.locator.empty() && !record.observation.empty() &&
                !record.reviewed_at_utc.empty()) {
                outstanding &= ~requirement;
            }
        }
        return {outstanding == 0 ? ReviewStatus::evidence_reviewed : ReviewStatus::missing_evidence,
                outstanding};
    }
    return {ReviewStatus::unsupported_build, all_prerequisites};
}

} // namespace steamvr_cloud::pico
