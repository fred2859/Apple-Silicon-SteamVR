import unittest
from fractions import Fraction
from random import Random

from settings_oracle import (
    DEVICE_OPTIONS, EXTERNAL, INDEX_NATIVE, INDEX_VIA_PICO, NATIVE_RATES,
    PICO_OS, SettingsOracle,
)


def settings(device="Index"):
    return SettingsOracle(device, native_index_rate=90, index_via_pico_rate=72)


class SettingsOracleTests(unittest.TestCase):
    def test_native_index_choices(self):
        model = settings()
        model.begin_session(INDEX_NATIVE)
        self.assertEqual(NATIVE_RATES, (80, 90, 120, 144))
        for hz in (80, 90, 120, 144):
            model.set_visual_rate(hz)
            self.assertEqual(model.visual_rate, hz)
        for hz in (72, 143, True):
            with self.assertRaises(ValueError):
                model.set_visual_rate(hz)
        self.assertEqual(model.visual_rate, 144)

    def test_index_saved_rates_are_independent(self):
        model = settings()
        model.begin_session(INDEX_NATIVE)
        model.save_index_rate(INDEX_VIA_PICO, "287/2")
        self.assertEqual(model.visual_rate, 90)
        model.begin_session(INDEX_VIA_PICO)
        self.assertEqual(model.visual_rate, Fraction(287, 2))
        model.set_visual_rate("75.5")
        model.begin_session(INDEX_NATIVE)
        self.assertEqual(model.visual_rate, 90)
        self.assertEqual(model.saved_index_rate(INDEX_VIA_PICO), Fraction(151, 2))

    def test_external_rate_is_read_only_and_session_scoped(self):
        model = settings()
        model.begin_session(INDEX_VIA_PICO)
        self.assertEqual(model.visual_rate, 72)
        first = model.begin_session(EXTERNAL)
        self.assertIsNone(model.visual_rate)
        model.observe_refresh(first, "steamvr", "89.91")
        with self.assertRaises(PermissionError):
            model.set_visual_rate(120)
        model.save_index_rate(INDEX_VIA_PICO, 120)
        self.assertEqual(model.visual_rate, Fraction(8991, 100))
        second = model.begin_session(EXTERNAL)
        self.assertIsNone(model.visual_rate)
        with self.assertRaises(ValueError):
            model.observe_refresh(first, "steamvr", 80)
        model.observe_refresh(second, "steamvr", 144)
        self.assertEqual(model.visual_rate, 144)
        model.end_session()
        self.assertIsNone(model.visual_rate)
        with self.assertRaises(ValueError):
            model.observe_refresh(second, "steamvr", 80)
        model.begin_session(INDEX_VIA_PICO)
        self.assertEqual(model.visual_rate, 120)

    def test_pico_os_keeps_refresh_ownership(self):
        model = settings("PICO 4")
        token = model.begin_session(PICO_OS)
        model.observe_refresh(token, "pico_os", 72)
        with self.assertRaises(PermissionError):
            model.observe_refresh(token, "steamvr", 144)
        with self.assertRaises(PermissionError):
            model.set_visual_rate(90)
        model.save_index_rate(INDEX_NATIVE, 144)
        model.save_index_rate(INDEX_VIA_PICO, 80)
        self.assertEqual(model.visual_rate, 72)
        model.observe_refresh(token, "pico_os", 90)
        self.assertEqual(model.visual_rate, 90)

    def test_physics_options_follow_exact_live_refresh(self):
        model = settings()
        model.set_advanced(True)
        token = model.begin_session(EXTERNAL)
        self.assertEqual(model.physics_options, ())
        self.assertIsNone(model.physics_rate)
        model.observe_refresh(token, "steamvr", 80)
        self.assertEqual(model.physics_options, (80, 40, Fraction(80, 3), 20))
        self.assertTrue(all(isinstance(rate, Fraction) for rate in model.physics_options))
        model.select_divisor(4)
        model.observe_refresh(token, "steamvr", "89.91")
        self.assertEqual(model.physics_rate, Fraction(8991, 400))
        self.assertEqual(model.physics_options[2], Fraction(2997, 100))

    def test_advanced_visibility_retains_divisor(self):
        model = settings()
        model.begin_session(INDEX_NATIVE)
        self.assertEqual(model.physics_options, ())
        self.assertEqual(model.divisor, 1)
        model.set_advanced(True)
        model.select_divisor(3)
        for divisor in (0, 5, True, 3.0):
            with self.assertRaises(ValueError):
                model.select_divisor(divisor)
        model.set_advanced(False)
        with self.assertRaises(PermissionError):
            model.select_divisor(2)
        model.set_visual_rate(80)
        self.assertEqual(model.physics_options, ())
        self.assertEqual(model.physics_rate, Fraction(80, 3))
        model.set_advanced(True)
        self.assertEqual(model.divisor, 3)
        self.assertEqual(model.physics_options[2], model.physics_rate)

    def test_device_is_required_and_supplies_default_aspect(self):
        for invalid in (None, "", "Other"):
            with self.assertRaises(ValueError):
                settings(invalid)
        model = settings()
        self.assertEqual(DEVICE_OPTIONS, ("Index", "PICO 4", "Custom"))
        self.assertEqual(model.default_aspect, (9, 10))
        for device in ("PICO 4", "Custom"):
            model.select_device(device)
            self.assertEqual((model.device, model.default_aspect), (device, (1, 1)))

    def test_encode_decode_text_and_sliders_are_independent(self):
        model = settings()
        model.set_typed_resolution("encode", "10001", 1801)
        model.set_slider("decode", "3/8")
        self.assertIsNone(model.resolution("encode").slider)
        self.assertIsNone(model.resolution("decode").typed_size)
        model.set_typed_resolution("decode", 1921, "1923")
        model.set_slider("encode", "5/4")
        model.select_device("Custom")
        with self.assertRaises(ValueError):
            model.set_typed_resolution("decode", 0, 200)
        encode, decode = (model.resolution(stage) for stage in ("encode", "decode"))
        self.assertEqual((encode.typed_size, encode.slider), ((10001, 1801), Fraction(5, 4)))
        self.assertEqual((decode.typed_size, decode.slider), ((1921, 1923), Fraction(3, 8)))

    def test_randomized_transitions(self):
        routes = (INDEX_NATIVE, INDEX_VIA_PICO, EXTERNAL, PICO_OS)
        stages = ("encode", "decode")
        aspects = {"Index": (9, 10), "PICO 4": (1, 1), "Custom": (1, 1)}
        for seed in (80, 90, 120, 144):
            rng, model = Random(seed), settings()
            saved = [90, 72]
            sizes, sliders = [None, None], [None, None]
            active, token, reported = None, None, None
            visible, divisor, device = False, 1, "Index"
            for step in range(1000):
                actions = [0, 1, 3, 4, 6, 7, 8]
                if active in (2, 3):
                    actions.append(2)
                if visible:
                    actions.append(5)
                action = rng.choice(actions)
                if action == 0:
                    active, reported = rng.randrange(4), None
                    token = model.begin_session(routes[active])
                elif action == 1:
                    model.end_session()
                    active, token, reported = None, None, None
                elif action == 2:
                    reported = Fraction(rng.randint(1, 400), rng.randint(1, 7))
                    model.observe_refresh(token, ("steamvr", "pico_os")[active - 2], reported)
                elif action == 3:
                    index = rng.randrange(2)
                    saved[index] = (
                        rng.choice((80, 90, 120, 144)) if index == 0
                        else Fraction(rng.randint(1, 400), rng.randint(1, 7))
                    )
                    model.save_index_rate(routes[index], saved[index])
                elif action == 4:
                    visible = not visible
                    model.set_advanced(visible)
                elif action == 5:
                    divisor = rng.randint(1, 4)
                    model.select_divisor(divisor)
                elif action == 6:
                    device = rng.choice(tuple(aspects))
                    model.select_device(device)
                elif action == 7:
                    index = rng.randrange(2)
                    sizes[index] = (rng.randint(1, 12000), rng.randint(1, 12000))
                    model.set_typed_resolution(stages[index], *map(str, sizes[index]))
                elif action == 8:
                    index = rng.randrange(2)
                    sliders[index] = Fraction(rng.randint(0, 200), 100)
                    model.set_slider(stages[index], sliders[index])

                visual = saved[active] if active in (0, 1) else reported
                physics = () if visual is None else tuple(
                    visual * factor for factor in (1, Fraction(1, 2), Fraction(1, 3), Fraction(1, 4))
                )
                with self.subTest(seed=seed, step=step, action=action):
                    self.assertEqual(model.visual_rate, visual)
                    self.assertEqual(model.physics_options, physics if visible else ())
                    self.assertEqual(model.divisor, divisor)
                    self.assertEqual(model.physics_rate, physics[divisor - 1] if physics else None)
                    self.assertEqual((model.device, model.default_aspect), (device, aspects[device]))
                    for index, stage in enumerate(stages):
                        self.assertEqual(model.saved_index_rate(routes[index]), saved[index])
                        profile = model.resolution(stage)
                        self.assertEqual((profile.typed_size, profile.slider), (sizes[index], sliders[index]))


if __name__ == "__main__":
    unittest.main()
