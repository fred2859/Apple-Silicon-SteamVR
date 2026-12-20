#pragma once

#include "timing.hpp"

#include <span>
#include <vector>

namespace steamvr_cloud::timing {

enum class EvidencePath : std::uint8_t {
    simulated,
    direct_hardware,
    external_device,
};

enum class FrameKind : std::uint8_t { real, repeated, synthetic };
enum class Presentation : std::uint8_t { presented, late, dropped, failed };

struct ExpectedSlot {
    Target expected;
    HostNs last_feedback_present_ns{};
};

struct FrameEvidence {
    std::uint64_t record_slot{};
    std::uint64_t intended_slot{};
    std::uint64_t feedback_slot{};
    std::uint64_t source_id{};
    FrameKind kind{};
    Presentation presentation{};
    HostNs pose_sample_ns{};
    HostNs submitted_ns{};
    HostNs gpu_start_ns{};
    HostNs gpu_end_ns{};
    HostNs published_ns{};
    HostNs actual_present_ns{};
    HostNs feedback_ns{};
};

enum class TraceIssue : std::uint8_t {
    invalid_schedule,
    missing,
    duplicate,
    unexpected,
    mistargeted,
    invalid_timing,
    late,
    failed_presentation,
    repeated_source,
    synthetic,
};

struct SlotIssue {
    TraceIssue issue;
    std::uint64_t slot;
};

struct TraceResult {
    EvidencePath path;
    std::vector<SlotIssue> issues;

    [[nodiscard]] bool complete() const noexcept { return issues.empty(); }
};

// Audit a completed capture off the timing thread. The caller supplies the
// authoritative slot range, latest permitted presentation times, and evidence
// path. A successful audit covers this trace and does not authenticate its origin.
[[nodiscard]] TraceResult audit_full_rate(
    EvidencePath path, std::span<const ExpectedSlot> schedule,
    std::span<const FrameEvidence> capture);

} // namespace steamvr_cloud::timing
