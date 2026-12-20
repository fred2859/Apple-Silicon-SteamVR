#include "timing.hpp"

#include <cassert>
#include <limits>

using steamvr_cloud::timing::Timebase;
using steamvr_cloud::timing::VblankSchedule;

int main() {
    constexpr Timebase timebase{125, 3};
    constexpr auto maximum = std::numeric_limits<std::uint64_t>::max();
    assert(timebase.nanoseconds(7) == 291);
    assert(timebase.ticks_at_or_after(291) == 7);
    assert(timebase.ticks_at_or_after(292) == 8);
    assert(timebase.ticks_at_or_after(250) == 6);
    assert(!timebase.nanoseconds(maximum));
    assert((!Timebase{1, 125}.ticks_at_or_after(maximum)));
    assert(!Timebase{}.nanoseconds(0));
    assert(!Timebase{}.ticks_at_or_after(0));

    const auto schedule = VblankSchedule::create(3, 5'000'000, {144, 1}, 2'000'000);
    assert(schedule);
    assert(!schedule->target(2));
    assert(schedule->target(3)->deadline_ns == 3'000'000);
    assert(schedule->target(4)->vblank_ns == 11'944'444);
    assert(schedule->target(5)->vblank_ns == 18'888'888);
    assert(schedule->target(3 + 43'200)->vblank_ns == 300'005'000'000);
    for (std::uint64_t slot = 4; slot < 3 + 43'200; ++slot) {
        const auto interval = schedule->target(slot)->vblank_ns - schedule->target(slot - 1)->vblank_ns;
        assert(interval == 6'944'444 || interval == 6'944'445);
    }

    const auto second_schedule = VblankSchedule::create(0, 0, {90, 1}, 0);
    assert(second_schedule->target(27'000)->vblank_ns == 300'000'000'000);
    const auto fractional = VblankSchedule::create(2, 1'000'000'000, {60'000, 1'001}, 1'000);
    assert(fractional->target(62)->vblank_ns == 2'001'000'000);

    assert(!VblankSchedule::create(0, 0, {0, 1}, 0));
    assert(!VblankSchedule::create(0, 0, {60, 0}, 0));
    assert(!VblankSchedule::create(0, 0, {4'000'000'000, 1}, 0));
    assert(!VblankSchedule::create(0, 1, {60, 1}, 2));
    assert(!VblankSchedule::create(0, 20'000'000, {60, 1}, 20'000'000));
    assert(!VblankSchedule::create(0, maximum - 1, {90, 1}, 0)->target(1));
    assert(!VblankSchedule::create(0, 0, {1, 4'000'000'000}, 0)->target(maximum));
}
