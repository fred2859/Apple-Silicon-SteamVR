#include "trace.hpp"

#include <unordered_set>

namespace steamvr_cloud::timing {

TraceResult audit_full_rate(EvidencePath path, std::span<const ExpectedSlot> schedule,
                            std::span<const FrameEvidence> capture) {
    TraceResult result{path, {}};
    if (schedule.empty()) {
        result.issues.push_back({TraceIssue::invalid_schedule, 0});
        return result;
    }
    const auto first_slot = schedule.front().expected.slot;

    for (std::size_t index = 0; index < schedule.size(); ++index) {
        const auto& [target, last_present] = schedule[index];
        if (target.slot < first_slot || target.slot - first_slot != index
            || target.deadline_ns > target.vblank_ns || target.vblank_ns > last_present
            || (index != 0 && schedule[index - 1].last_feedback_present_ns >= target.vblank_ns)) {
            result.issues.push_back({TraceIssue::invalid_schedule, target.slot});
        }
    }
    if (!result.complete()) {
        return result;
    }

    std::vector<const FrameEvidence*> by_slot(schedule.size());
    for (const auto& frame : capture) {
        if (frame.record_slot < first_slot || frame.record_slot - first_slot >= by_slot.size()) {
            result.issues.push_back({TraceIssue::unexpected, frame.record_slot});
            continue;
        }
        auto& entry = by_slot[frame.record_slot - first_slot];
        if (entry != nullptr) {
            result.issues.push_back({TraceIssue::duplicate, frame.record_slot});
            continue;
        }
        entry = &frame;
    }

    std::unordered_set<std::uint64_t> sources;
    for (std::size_t index = 0; index < by_slot.size(); ++index) {
        const auto& [target, last_present] = schedule[index];
        const auto issue = [&](TraceIssue code) { result.issues.push_back({code, target.slot}); };
        if (by_slot[index] == nullptr) {
            issue(TraceIssue::missing);
            continue;
        }

        const auto& frame = *by_slot[index];
        if (frame.feedback_slot != target.slot || frame.intended_slot != target.slot) {
            issue(TraceIssue::mistargeted);
        }
        if (frame.source_id == 0 || frame.pose_sample_ns > frame.submitted_ns
            || frame.submitted_ns > frame.gpu_start_ns || frame.gpu_start_ns > frame.gpu_end_ns
            || frame.gpu_end_ns > frame.published_ns || frame.published_ns > frame.actual_present_ns
            || frame.actual_present_ns < target.vblank_ns || frame.actual_present_ns > frame.feedback_ns
            || (frame.kind != FrameKind::real && frame.kind != FrameKind::repeated
                && frame.kind != FrameKind::synthetic)) {
            issue(TraceIssue::invalid_timing);
        }
        if (frame.submitted_ns > target.deadline_ns || frame.actual_present_ns > last_present
            || frame.presentation == Presentation::late) {
            issue(TraceIssue::late);
        }
        if (frame.presentation != Presentation::presented && frame.presentation != Presentation::late) {
            issue(TraceIssue::failed_presentation);
        }
        const bool new_source = sources.insert(frame.source_id).second;
        if (frame.kind == FrameKind::repeated || !new_source) {
            issue(TraceIssue::repeated_source);
        }
        if (frame.kind == FrameKind::synthetic) {
            issue(TraceIssue::synthetic);
        }
    }
    return result;
}

} // namespace steamvr_cloud::timing
