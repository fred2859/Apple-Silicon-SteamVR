#pragma once

#include <steamvr_cloud/settings.hpp>

namespace steamvr_cloud::settings {

enum class SmoothingMode : std::uint8_t { global, force_on_adaptive, off, always_on };

struct CadenceRequest {
    std::uint32_t application_throttle_divisor{1};
    SmoothingMode smoothing{SmoothingMode::global};
};

struct AlwaysOnCadence {
    std::uint32_t real_frame_divisor{};
    Ratio planned_real_hz;
    Ratio planned_synthetic_hz;
};

enum class FullRatePolicy : std::uint8_t {
    trace_required,
    application_throttled,
    always_on_synthetic,
};

struct CadencePlan {
    ConfirmedRefresh refresh;
    SmoothingMode smoothing;
    Ratio throttle_setting_cap_hz;
    std::optional<AlwaysOnCadence> always_on;
    FullRatePolicy full_rate_policy;
};

// Compute policy targets from a confirmed H. A true lock requires downstream
// evidence of a new, timely, real frame at every intended target slot.
[[nodiscard]] std::optional<CadencePlan> plan_cadence(ConfirmedRefresh refresh, CadenceRequest request);

} // namespace steamvr_cloud::settings
