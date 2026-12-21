import unittest
from random import Random

from frame_timing import analyze_frames


def frame(**changes):
    return {
        "slot": 7, "target_ms": 110, "commit_entry_ms": 100,
        "commit_return_ms": 102, "gpu_start_ms": 105, "gpu_end_ms": 109.5,
        "publish_ms": 111, **changes,
    }


def capture_at_scale():
    """Generate one minute at 144 Hz with known per-slot overlap."""
    offsets = (
        (-0.5, 0.5), (0.25, 1), (0.5, 0.75), (0.25, 1),
        (2, 2.5), (2.5, 3), (4.5, 5.25), (5.5, 5.75),
    )
    frames = []
    intervals = []
    deadlines = {}
    for slot in range(8640):
        entry = slot * 1000 / 144
        target = entry + 6.25
        frames.append(frame(
            slot=slot, target_ms=target, commit_entry_ms=entry,
            commit_return_ms=entry + (2 if slot % 2 == 0 else 6),
            gpu_start_ms=entry + 5, gpu_end_ms=entry + 6, publish_ms=entry + 6.5,
        ))
        deadlines[slot] = target
        intervals.extend((entry + left, entry + right) for left, right in offsets)
        if slot < 3585:
            intervals.append((entry + 3.5, entry + 3.75))
    Random(72705).shuffle(intervals)
    return frames, intervals, deadlines


class FrameTimingTests(unittest.TestCase):
    def test_split_lateness_and_union(self):
        result = analyze_frames(
            [frame()], [(104, 109), (99, 101), (100, 102), (100, 102), (105, 106)]
        )
        row = result["frames"][0]
        self.assertEqual(row["inside_commit_ms"], 2)
        self.assertEqual(row["after_commit_ms"], 3)
        self.assertEqual(row["gpu_duration_ms"], 4.5)
        self.assertEqual(row["gpu_lateness_ms"], -0.5)
        self.assertEqual(row["publish_lateness_ms"], 1)
        self.assertEqual(row["unity_overlap_ms"], 3)
        self.assertEqual(row["issues"], [])

    def test_start_before_commit_return_and_zero_window(self):
        rows = analyze_frames(
            [frame(commit_return_ms=106), frame(slot=8, gpu_start_ms=100, publish_ms=110)],
            [(99, 108)],
        )["frames"]
        self.assertEqual((rows[0]["inside_commit_ms"], rows[0]["after_commit_ms"]), (5, 0))
        self.assertEqual(rows[0]["unity_overlap_ms"], 5)
        self.assertEqual(rows[1]["inside_commit_ms"], 0)
        self.assertEqual(rows[1]["after_commit_ms"], 0)
        self.assertEqual(rows[1]["unity_overlap_ms"], 0)
        self.assertEqual(rows[1]["publish_lateness_ms"], 0)

    def test_preserves_deadlines_and_flags_missing_and_duplicate_rows(self):
        schedule = {7: 112, 8: 120}
        result = analyze_frames([frame(), frame(target_ms=None)], deadlines=schedule)
        first, duplicate, missing = result["frames"]
        self.assertEqual(result["deadlines"], schedule)
        self.assertEqual((first["target_ms"], first["deadline_ms"]), (110, 112))
        self.assertEqual(first["publish_lateness_ms"], -1)
        self.assertIn("target_ms differs from scheduled deadline", first["issues"])
        self.assertIn("duplicate slot", first["issues"])
        self.assertEqual(duplicate["issues"], ["duplicate slot"])
        self.assertEqual((missing["slot"], missing["deadline_ms"]), (8, 120))
        self.assertIsNone(missing["source_index"])
        self.assertIsNone(missing["gpu_lateness_ms"])
        self.assertEqual(missing["issues"], ["missing frame record"])

    def test_partial_metrics_and_invalid_input(self):
        result = analyze_frames(
            [frame(commit_return_ms=None, gpu_end_ms=float("nan")),
             frame(slot=8, commit_entry_ms=106, commit_return_ms=103, gpu_end_ms=104),
             None, "bad row"],
            [(101, 103), (102, 101), None],
        )
        partial, reversed_row, missing, malformed = result["frames"]
        self.assertEqual(partial["issues"], ["missing commit_return_ms", "invalid gpu_end_ms"])
        self.assertIsNone(partial["inside_commit_ms"])
        self.assertIsNone(partial["gpu_duration_ms"])
        self.assertEqual(partial["publish_lateness_ms"], 1)
        self.assertEqual(partial["unity_overlap_ms"], 2)
        self.assertEqual([index for index, _ in result["unity_issues"]], [1, 2])
        self.assertEqual(reversed_row["issues"], [
            "commit_return_ms precedes commit_entry_ms",
            "gpu_start_ms precedes commit_entry_ms",
            "gpu_end_ms precedes gpu_start_ms",
        ])
        self.assertIsNone(reversed_row["after_commit_ms"])
        self.assertIsNone(reversed_row["unity_overlap_ms"])
        self.assertEqual(missing["issues"], ["missing frame record"])
        self.assertEqual(malformed["issues"], ["malformed frame record"])

    def test_omitted_vs_empty_unity_capture(self):
        self.assertIsNone(analyze_frames([frame()])["frames"][0]["unity_overlap_ms"])
        self.assertEqual(analyze_frames([frame()], [])["frames"][0]["unity_overlap_ms"], 0)

    def test_seeded_comparison_with_tick_oracle(self):
        rng = Random(144)
        for batch in range(256):
            # A set of quarter-millisecond ticks measures coverage without merging.
            intervals = []
            for _ in range(24):
                left = rng.randint(-100, 150)
                intervals.append((left, left + rng.randint(-4, 32)))
            intervals.extend([intervals[0], (0, 0)])
            rng.shuffle(intervals)
            busy_ticks = {tick for left, right in intervals for tick in range(left, right)}
            frames = []
            expected = []
            for slot in range(12):
                entry = rng.randint(-80, 100)
                returned = entry + rng.randint(0, 36)
                start = entry + rng.randint(0, 32)
                end = start + rng.randint(0, 16)
                target = entry + rng.randint(-8, 48)
                published = entry + rng.randint(0, 64)
                window = range(entry, start)
                frames.append(frame(
                    slot=slot, target_ms=target / 4, commit_entry_ms=entry / 4,
                    commit_return_ms=returned / 4, gpu_start_ms=start / 4,
                    gpu_end_ms=end / 4, publish_ms=published / 4,
                ))
                expected.append({
                    "inside_commit_ms": sum(tick < returned for tick in window) / 4,
                    "after_commit_ms": sum(tick >= returned for tick in window) / 4,
                    "gpu_duration_ms": len(range(start, end)) / 4,
                    "gpu_lateness_ms": (end - target) / 4,
                    "publish_lateness_ms": (published - target) / 4,
                    "unity_overlap_ms": len(busy_ticks.intersection(window)) / 4,
                })

            result = analyze_frames(frames, [(left / 4, right / 4) for left, right in intervals])
            self.assertEqual(len(result["frames"]), len(expected))
            self.assertEqual(
                [index for index, _ in result["unity_issues"]],
                [index for index, (left, right) in enumerate(intervals) if right < left],
            )
            for slot, (row, metrics) in enumerate(zip(result["frames"], expected)):
                with self.subTest(batch=batch, slot=slot):
                    self.assertEqual((row["slot"], row["source_index"]), (slot, slot))
                    self.assertEqual(row["deadline_ms"], frames[slot]["target_ms"])
                    self.assertEqual(row["issues"], [])
                    self.assertEqual({key: row[key] for key in metrics}, metrics)

    def test_8640_slots_with_72705_unity_intervals(self):
        frames, intervals, deadlines = capture_at_scale()
        self.assertEqual(len(intervals), 72705)
        result = analyze_frames(frames, intervals, deadlines=deadlines)
        self.assertEqual(len(result["frames"]), 8640)
        self.assertEqual(result["deadlines"], deadlines)
        self.assertEqual(result["deadline_issues"], [])
        self.assertEqual(result["unity_issues"], [])
        for slot, row in enumerate(result["frames"]):
            with self.subTest(slot=slot):
                self.assertEqual((row["slot"], row["source_index"]), (slot, slot))
                self.assertEqual(row["target_ms"], deadlines[slot])
                self.assertEqual(row["deadline_ms"], deadlines[slot])
                self.assertEqual(row["issues"], [])
                self.assertAlmostEqual(row["inside_commit_ms"], 2 if slot % 2 == 0 else 5)
                self.assertAlmostEqual(row["after_commit_ms"], 3 if slot % 2 == 0 else 0)
                self.assertAlmostEqual(row["gpu_duration_ms"], 1)
                self.assertAlmostEqual(row["gpu_lateness_ms"], -0.25)
                self.assertAlmostEqual(row["publish_lateness_ms"], 0.25)
                self.assertAlmostEqual(row["unity_overlap_ms"], 2.75 if slot < 3585 else 2.5)
