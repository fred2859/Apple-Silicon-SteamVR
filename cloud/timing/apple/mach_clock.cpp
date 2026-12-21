#include "mach_clock.hpp"

#include <mach/mach_time.h>

namespace steamvr_cloud::timing {

std::optional<MachClock> MachClock::create() noexcept {
    mach_timebase_info_data_t info{};
    if (mach_timebase_info(&info) != KERN_SUCCESS || info.numer == 0 || info.denom == 0) {
        return std::nullopt;
    }
    return MachClock(Timebase{info.numer, info.denom});
}

std::optional<HostNs> MachClock::now() const noexcept {
    return timebase_.nanoseconds(mach_absolute_time());
}

kern_return_t MachClock::wait_until(HostNs deadline) const noexcept {
    const auto ticks = timebase_.ticks_at_or_after(deadline);
    if (!ticks) {
        return KERN_INVALID_ARGUMENT;
    }
    return mach_wait_until(*ticks);
}

} // namespace steamvr_cloud::timing
