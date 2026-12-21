#include "trace.hpp"

#include <algorithm>
#include <cassert>

using namespace steamvr_cloud::timing;

namespace {

void expect(const TraceResult& result, TraceIssue issue, std::uint64_t slot) {
    assert(std::ranges::any_of(result.issues, [&](const SlotIssue& found) {
        return found.issue == issue && found.slot == slot;
    }));
}

} // namespace

int main() {
    using Path = EvidencePath;
    constexpr std::uint64_t first = 5;
    constexpr std::size_t slots = 43'200;
    const auto schedule = VblankSchedule::create(first, 2'000'000, {144, 1}, 500'000);
    std::vector<ExpectedSlot> expected;
    std::vector<FrameEvidence> frames;
    for (std::uint64_t slot = first; slot < first + slots; ++slot) {
        const auto target = *schedule->target(slot);
        const auto submitted = target.deadline_ns;
        expected.push_back({target, target.vblank_ns + 10'000});
        frames.push_back({slot, slot, slot, slot, FrameKind::real, Presentation::presented,
                          submitted - 1'000, submitted, submitted + 1'000, submitted + 2'000,
                          submitted + 3'000, target.vblank_ns, target.vblank_ns + 12'000});
    }
    std::ranges::reverse(frames);
    const auto synthetic_capture = audit_full_rate(Path::simulated, expected, frames);
    assert(synthetic_capture.complete());
    assert(synthetic_capture.path == Path::simulated);

    auto duplicate = frames.back();
    frames.back().record_slot = 0;
    frames.push_back(duplicate);
    frames.push_back(duplicate);
    frames[5].intended_slot += 1;
    frames[6].feedback_slot += 1;
    frames[7].kind = FrameKind::synthetic;
    frames[8].source_id = frames[7].source_id;
    frames[9].actual_present_ns += 11'000;
    frames[10].gpu_start_ns = 0;
    frames[11].presentation = Presentation::dropped;
    const auto broken = audit_full_rate(Path::simulated, expected, frames);
    expect(broken, TraceIssue::unexpected, 0);
    expect(broken, TraceIssue::duplicate, first);
    expect(broken, TraceIssue::mistargeted, frames[5].record_slot);
    expect(broken, TraceIssue::mistargeted, frames[6].record_slot);
    expect(broken, TraceIssue::synthetic, frames[7].record_slot);
    expect(broken, TraceIssue::repeated_source, frames[7].record_slot);
    expect(broken, TraceIssue::late, frames[9].record_slot);
    expect(broken, TraceIssue::invalid_timing, frames[10].record_slot);
    expect(broken, TraceIssue::failed_presentation, frames[11].record_slot);

    frames.erase(frames.begin() + 12);
    const auto incomplete = audit_full_rate(Path::simulated, expected, frames);
    expect(incomplete, TraceIssue::missing, first + slots - 1 - 12);
    expect(audit_full_rate(Path::simulated, {}, {}), TraceIssue::invalid_schedule, 0);
    expected[2].expected.slot += 1;
    expect(audit_full_rate(Path::simulated, expected, frames), TraceIssue::invalid_schedule, first + 3);
}
