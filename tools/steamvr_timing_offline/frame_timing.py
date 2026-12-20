"""Summarize offline frame timings in milliseconds on a common clock."""

from bisect import bisect_right
from collections import Counter
from collections.abc import Mapping
from math import isfinite


TIMESTAMPS = (
    "target_ms", "commit_entry_ms", "commit_return_ms", "gpu_start_ms",
    "gpu_end_ms", "publish_ms",
)


def _is_slot(value):
    return type(value) is int


def _is_ms(value):
    return type(value) is int or (type(value) is float and isfinite(value))


def _unity_union(intervals):
    issues = []
    valid = []
    for index, interval in enumerate(intervals):
        if not isinstance(interval, (tuple, list)) or len(interval) != 2:
            issues.append((index, "expected a (start_ms, end_ms) pair"))
            continue
        start, end = interval
        if not (_is_ms(start) and _is_ms(end)) or end < start:
            issues.append((index, "invalid Unity endpoints"))
        elif start < end:
            valid.append((start, end))

    merged = []
    for start, end in sorted(valid):
        if merged and start <= merged[-1][1]:
            merged[-1] = (merged[-1][0], max(merged[-1][1], end))
        else:
            merged.append((start, end))
    return merged, [end for _, end in merged], issues


def _unity_overlap(start, end, intervals, ends):
    total = 0
    for index in range(bisect_right(ends, start), len(intervals)):
        left, right = intervals[index]
        if left >= end:
            break
        total += min(end, right) - max(start, left)
    return total


def _frame(row, index, counts, scheduled, unity):
    issues = []
    has_record = index is not None and isinstance(row, Mapping)
    if index is None:
        issues.append("missing frame record")
    elif not has_record:
        issues.append("missing frame record" if row is None else "malformed frame record")
        row = {}

    slot = row.get("slot")
    scheduled_target = scheduled.get(slot) if _is_slot(slot) else None
    if has_record:
        if slot is None:
            issues.append("missing slot")
        elif not _is_slot(slot):
            issues.append("invalid slot")
        elif counts[slot] > 1:
            issues.append("duplicate slot")

    raw = {field: row.get(field) for field in TIMESTAMPS}
    times = {}
    for field, value in raw.items():
        times[field] = value if _is_ms(value) else None
        if not has_record:
            continue
        if value is None and (field != "target_ms" or scheduled_target is None):
            issues.append(f"missing {field}")
        elif value is not None and times[field] is None:
            issues.append(f"invalid {field}")

    target, entry, returned, start, end, published = (times[key] for key in TIMESTAMPS)
    deadline = scheduled_target if scheduled_target is not None else target
    if scheduled_target is not None and target is not None and target != scheduled_target:
        issues.append("target_ms differs from scheduled deadline")

    inside = after = duration = overlap = None
    if entry is not None and returned is not None and returned < entry:
        issues.append("commit_return_ms precedes commit_entry_ms")
        returned = None
    if entry is not None and start is not None:
        if start < entry:
            issues.append("gpu_start_ms precedes commit_entry_ms")
        else:
            if returned is not None:
                split = min(start, returned)
                inside, after = split - entry, start - split
            if unity is not None:
                overlap = _unity_overlap(entry, start, *unity)
    if start is not None and end is not None:
        if end < start:
            issues.append("gpu_end_ms precedes gpu_start_ms")
        else:
            duration = end - start

    return {
        "source_index": index, "slot": slot, **raw, "deadline_ms": deadline,
        "inside_commit_ms": inside, "after_commit_ms": after,
        "gpu_duration_ms": duration,
        "gpu_lateness_ms": end - deadline if end is not None and deadline is not None else None,
        "publish_lateness_ms": (
            published - deadline if published is not None and deadline is not None else None
        ),
        "unity_overlap_ms": overlap, "issues": issues,
    }


def analyze_frames(frames, unity_intervals=None, *, deadlines=None):
    """Analyze frame mappings in input order, followed by missing scheduled slots.

    An optional {slot: target_ms} schedule supplies authoritative deadlines.
    Results retain the observed targets and the supplied schedule. Only explicit
    schedule entries can identify absent slots. Row and interval indices are zero-based.
    Lateness is event time minus deadline, with negative values for early events.
    Unity pairs are matched by time alone. Omit the capture for unknown overlap,
    or pass an empty iterable for zero overlap in a valid window. The overlap
    uses valid intervals. Missing metrics are None.
    """
    rows = list(frames)
    counts = Counter(
        row["slot"] for row in rows if isinstance(row, Mapping) and _is_slot(row.get("slot"))
    )
    schedule = {} if deadlines is None else dict(deadlines)
    scheduled = {}
    deadline_issues = []
    for slot, target in schedule.items():
        if not _is_slot(slot):
            deadline_issues.append((slot, "invalid schedule slot"))
        elif not _is_ms(target):
            deadline_issues.append((slot, "invalid scheduled deadline"))
        else:
            scheduled[slot] = target

    unity = None
    unity_issues = []
    if unity_intervals is not None:
        intervals, ends, unity_issues = _unity_union(unity_intervals)
        unity = intervals, ends

    results = [_frame(row, index, counts, scheduled, unity) for index, row in enumerate(rows)]
    results.extend(
        _frame({"slot": slot}, None, counts, scheduled, unity)
        for slot in schedule if _is_slot(slot) and slot not in counts
    )
    return {
        "frames": results, "deadlines": schedule,
        "deadline_issues": deadline_issues, "unity_issues": unity_issues,
    }
