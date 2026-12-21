#pragma once

#include <optional>
#include <steamvr_cloud/contracts.hpp>

namespace steamvr_cloud::timing {

struct Timebase {
    std::uint32_t numerator{};
    std::uint32_t denominator{};

    [[nodiscard]] std::optional<HostNs> nanoseconds(std::uint64_t ticks) const noexcept;
    [[nodiscard]] std::optional<std::uint64_t> ticks_at_or_after(HostNs time) const noexcept;
};

struct Target {
    std::uint64_t slot{};
    HostNs vblank_ns{};
    HostNs deadline_ns{};
};

// The caller supplies an anchor and output lead established for the active
// route. A target is a scheduled instant and contains no presentation feedback.
class VblankSchedule {
public:
    [[nodiscard]] static std::optional<VblankSchedule> create(
        std::uint64_t anchor_slot, HostNs anchor_ns, Rate refresh, HostNs output_lead_ns) noexcept;

    [[nodiscard]] std::optional<Target> target(std::uint64_t slot) const noexcept;

private:
    VblankSchedule(std::uint64_t slot, HostNs time, std::uint64_t period_numerator,
                   std::uint32_t period_denominator, HostNs output_lead) noexcept;

    std::uint64_t anchor_slot_;
    HostNs anchor_ns_;
    std::uint64_t period_numerator_;
    std::uint32_t period_denominator_;
    HostNs output_lead_ns_;
};

} // namespace steamvr_cloud::timing
