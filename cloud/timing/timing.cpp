#include "timing.hpp"

#include <limits>

namespace steamvr_cloud::timing {
namespace {

using Wide = __uint128_t;
constexpr std::uint64_t ns_per_second = 1'000'000'000;
constexpr auto max_tick = std::numeric_limits<std::uint64_t>::max();

std::optional<std::uint64_t> narrow(Wide value) noexcept {
    if (value > max_tick) {
        return std::nullopt;
    }
    return static_cast<std::uint64_t>(value);
}

} // namespace

std::optional<HostNs> Timebase::nanoseconds(std::uint64_t ticks) const noexcept {
    if (numerator == 0 || denominator == 0) {
        return std::nullopt;
    }
    return narrow(static_cast<Wide>(ticks) * numerator / denominator);
}

std::optional<std::uint64_t> Timebase::ticks_at_or_after(HostNs time) const noexcept {
    if (numerator == 0 || denominator == 0) {
        return std::nullopt;
    }
    return narrow((static_cast<Wide>(time) * denominator + numerator - 1) / numerator);
}

VblankSchedule::VblankSchedule(std::uint64_t slot, HostNs time, std::uint64_t period_numerator,
                               std::uint32_t period_denominator, HostNs output_lead) noexcept
    : anchor_slot_(slot), anchor_ns_(time), period_numerator_(period_numerator),
      period_denominator_(period_denominator), output_lead_ns_(output_lead) {}

std::optional<VblankSchedule> VblankSchedule::create(std::uint64_t anchor_slot, HostNs anchor_ns,
                                                    Rate refresh, HostNs output_lead_ns) noexcept {
    if (!refresh.valid()) {
        return std::nullopt;
    }
    const auto period_numerator = ns_per_second * refresh.denominator;
    const auto period = period_numerator / refresh.numerator;
    if (period == 0 || output_lead_ns >= period || output_lead_ns > anchor_ns) {
        return std::nullopt;
    }
    return VblankSchedule(anchor_slot, anchor_ns, period_numerator, refresh.numerator, output_lead_ns);
}

std::optional<Target> VblankSchedule::target(std::uint64_t slot) const noexcept {
    if (slot < anchor_slot_) {
        return std::nullopt;
    }
    const auto slots_elapsed = static_cast<Wide>(slot - anchor_slot_);
    const auto vblank = narrow(anchor_ns_ + slots_elapsed * period_numerator_ / period_denominator_);
    if (!vblank) {
        return std::nullopt;
    }
    return Target{slot, *vblank, *vblank - output_lead_ns_};
}

} // namespace steamvr_cloud::timing
