#pragma once

#include "../timing.hpp"

#if !defined(__APPLE__) || !defined(__aarch64__)
#error The Mach clock adapter requires Apple silicon macOS.
#endif

#include <TargetConditionals.h>
#include <mach/kern_return.h>

#if !TARGET_OS_OSX
#error The Mach clock adapter targets macOS.
#endif

namespace steamvr_cloud::timing {

class MachClock {
public:
    [[nodiscard]] static std::optional<MachClock> create() noexcept;
    [[nodiscard]] std::optional<HostNs> now() const noexcept;
    [[nodiscard]] kern_return_t wait_until(HostNs deadline) const noexcept;

private:
    explicit MachClock(Timebase timebase) noexcept : timebase_(timebase) {}
    Timebase timebase_;
};

} // namespace steamvr_cloud::timing
