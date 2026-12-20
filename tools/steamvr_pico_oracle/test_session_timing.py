import unittest
from fractions import Fraction

from session_timing import SessionTiming
from settings_oracle import EXTERNAL, INDEX_VIA_PICO, PICO_OS


def pose(model, predicted, *, route=EXTERNAL, generation=1, visual_hz=72):
    return model.submit_pose(
        route=route, generation=generation, visual_hz=visual_hz,
        predicted_seconds=predicted,
    )


class SessionTimingTests(unittest.TestCase):
    def test_collision_interval_uses_display_hz_at_both_pose_cadences(self):
        for display_hz, pose_hz in ((72, 90), (90, 72)):
            for divisor in (1, 2, 3, 4):
                with self.subTest(display_hz=display_hz, pose_hz=pose_hz, divisor=divisor):
                    model = SessionTiming(divisor)
                    model.confirm_session(route=EXTERNAL, generation=1, visual_hz=display_hz)
                    self.assertEqual(model.collision_interval, Fraction(divisor, display_hz))
                    self.assertIsNone(pose(model, 100, visual_hz=pose_hz))
                    self.assertIsNone(model.publication)
                    seed = pose(model, 10, visual_hz=display_hz)
                    self.assertEqual((seed.steps, seed.debt_seconds), (0, 0))

                    steps = 0
                    for index in range(1, pose_hz // 6 + 1):
                        elapsed = Fraction(index, pose_hz)
                        result = pose(model, 10 + elapsed, visual_hz=display_hz)
                        steps += result.steps
                        self.assertEqual(steps, int(elapsed * display_hz / divisor))
                        self.assertEqual(
                            result.debt_seconds, elapsed - steps * Fraction(divisor, display_hz)
                        )

    def test_irregular_timestamps_allow_zero_or_multiple_steps(self):
        model = SessionTiming(2)
        model.confirm_session(route=INDEX_VIA_PICO, generation=1, visual_hz="89.91")
        interval = Fraction(200, 8991)
        seed = pose(model, "-1/2", route=INDEX_VIA_PICO, visual_hz=Fraction(8991, 100))
        self.assertEqual((seed.steps, seed.debt_seconds), (0, 0))

        for elapsed, steps, debt in (
            (interval / 4, 0, interval / 4),
            (interval, 1, 0),
            (7 * interval / 2, 2, interval / 2),
            (4 * interval, 1, 0),
        ):
            timestamp = Fraction(-1, 2) + elapsed
            result = pose(model, timestamp, route=INDEX_VIA_PICO, visual_hz="89.91")
            self.assertEqual(
                (result.predicted_seconds, result.steps, result.debt_seconds),
                (timestamp, steps, debt),
            )

    def test_unqualified_samples_leave_publication_and_clock_untouched(self):
        model = SessionTiming(1)
        self.assertIsNone(pose(model, 0))
        model.confirm_session(route=EXTERNAL, generation=1, visual_hz=72)
        pose(model, 10)
        last = pose(model, 10 + Fraction(1, 144))
        self.assertEqual(last.debt_seconds, Fraction(1, 144))

        for timestamp, qualifiers in (
            (last.predicted_seconds, {}),
            (10, {}),
            (100, {"generation": 0}),
            (100, {"generation": 2}),
            (100, {"generation": True}),
            (100, {"route": PICO_OS}),
            (100, {"route": None}),
            (100, {"visual_hz": 90}),
            (100, {"visual_hz": None}),
            ("1/0", {}),
        ):
            with self.subTest(timestamp=timestamp, qualifiers=qualifiers):
                self.assertIsNone(pose(model, timestamp, **qualifiers))
                self.assertIs(model.publication, last)

        result = pose(model, 10 + Fraction(1, 72))
        self.assertEqual((result.steps, result.debt_seconds), (1, 0))

    def test_same_hz_renewal_discards_debt_without_waiting_for_a_pose(self):
        model = SessionTiming(2)
        model.confirm_session(route=EXTERNAL, generation=1, visual_hz=72)
        pose(model, 10)
        last = pose(model, 10 + Fraction(1, 48))
        self.assertEqual((last.steps, last.debt_seconds), (0, Fraction(1, 48)))

        model.confirm_session(route=EXTERNAL, generation=2, visual_hz=72)
        self.assertIsNone(model.publication)
        self.assertEqual(model.collision_interval, Fraction(1, 36))
        self.assertIsNone(pose(model, 100, generation=1))
        self.assertIsNone(model.publication)
        seed = pose(model, 0, generation=2)
        self.assertEqual((seed.generation, seed.steps, seed.debt_seconds), (2, 0, 0))
        self.assertIsNone(pose(model, 100, generation=1))
        self.assertIs(model.publication, seed)
        result = pose(model, Fraction(1, 144), generation=2)
        self.assertEqual((result.steps, result.debt_seconds), (0, Fraction(1, 144)))
        result = pose(model, Fraction(1, 36), generation=2)
        self.assertEqual((result.steps, result.debt_seconds), (1, 0))

    def test_detach_and_authority_loss_invalidate_without_waiting_for_a_pose(self):
        for event in ("detach", "lose_authority"):
            with self.subTest(event=event):
                model = SessionTiming(4)
                model.confirm_session(route=EXTERNAL, generation=1, visual_hz=72)
                pose(model, 10)
                pending = pose(model, 10 + Fraction(1, 24))
                self.assertEqual(pending.debt_seconds, Fraction(1, 24))
                getattr(model, event)()
                self.assertIsNone(model.publication)
                self.assertIsNone(model.collision_interval)
                self.assertIsNone(pose(model, 11))
                with self.assertRaises(ValueError):
                    model.confirm_session(route=EXTERNAL, generation=1, visual_hz=72)

                model.confirm_session(route=PICO_OS, generation=2, visual_hz=90)
                self.assertIsNone(pose(model, 100, generation=2, visual_hz=90))
                seed = pose(model, 0, route=PICO_OS, generation=2, visual_hz=90)
                self.assertEqual((seed.route, seed.steps, seed.debt_seconds), (PICO_OS, 0, 0))
                result = pose(model, Fraction(1, 90), route=PICO_OS, generation=2, visual_hz=90)
                self.assertEqual((result.steps, result.debt_seconds), (0, Fraction(1, 90)))

    def test_confirmation_requires_explicit_route_generation_and_rate(self):
        for divisor in (None, 0, 5, True, 3.0):
            with self.subTest(divisor=divisor), self.assertRaises(ValueError):
                SessionTiming(divisor)
        model = SessionTiming(1)
        model.confirm_session(route=EXTERNAL, generation=1, visual_hz=72)
        last = pose(model, 0)
        for overrides in (
            {"route": None}, {"route": "unknown"}, {"generation": None},
            {"generation": 0}, {"generation": 1}, {"generation": True},
            {"visual_hz": None}, {"visual_hz": 0}, {"visual_hz": -90},
            {"visual_hz": "1/0"}, {"visual_hz": True},
        ):
            confirmed = {"route": EXTERNAL, "generation": 2, "visual_hz": 72, **overrides}
            with self.subTest(confirmed=confirmed), self.assertRaises(ValueError):
                model.confirm_session(**confirmed)
            self.assertIs(model.publication, last)
            self.assertEqual(model.collision_interval, Fraction(1, 72))
        model.confirm_session(route=EXTERNAL, generation=2, visual_hz=72)
        self.assertIsNone(model.publication)
