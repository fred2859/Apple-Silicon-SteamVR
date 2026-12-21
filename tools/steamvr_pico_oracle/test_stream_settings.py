import unittest
from dataclasses import replace

from settings_oracle import INDEX_NATIVE, INDEX_VIA_PICO, PICO_OS
from stream_settings import (
    PACKED, PER_EYE, SettingsInputs, Size, StreamCapabilities, StreamPair, StreamSettings,
)


INDEX = StreamPair(Size(900, 1000, PACKED), Size(450, 500, PER_EYE))
SQUARE = StreamPair(Size(1000, 1000, PACKED), Size(500, 500, PER_EYE))
TYPED = StreamPair(Size(1401, 1201, PACKED), Size(701, 601, PER_EYE))


def capabilities(pairs=(INDEX, SQUARE, TYPED), rates=(72, 80, 120, 165)):
    return StreamCapabilities(
        PACKED, PER_EYE,
        {INDEX.encode, SQUARE.encode, TYPED.encode, Size(800, 800, PACKED)},
        {INDEX.decode, SQUARE.decode, TYPED.decode}, set(pairs), set(rates),
    )


def open_view(model, generation=1, *, profile="Custom", route=INDEX_VIA_PICO,
              endpoint="endpoint", session="session", caps=None):
    model.open_view(
        endpoint=endpoint, session=session, generation=generation, route=route,
        profile=profile, capabilities=caps if caps is not None else capabilities(),
    )


def edit_pair(model, pair):
    model.edit_typed_size("encode", pair.encode.width, pair.encode.height)
    model.edit_typed_size("decode", pair.decode.width, pair.decode.height)


class StreamSettingsTests(unittest.TestCase):
    def test_endpoint_route_and_capabilities_determine_refresh_controls(self):
        for profile in ("Index", "PICO 4", "Custom"):
            with self.subTest(profile=profile):
                model = StreamSettings()
                open_view(model, profile=profile, route=PICO_OS)
                self.assertFalse(model.has_index_selector)
                self.assertEqual(model.refresh_options, ())
                with self.assertRaises(ValueError):
                    model.edit_refresh(80)
                open_view(model, 2, profile=profile)
                self.assertTrue(model.has_index_selector)
                self.assertEqual(model.refresh_options, (80, 120))
                for rate in (72, 90, 144, 165, True):
                    with self.assertRaises(ValueError):
                        model.edit_refresh(rate)
                model.edit_refresh("120")
                self.assertEqual(model.edits.refresh_hz, 120)
                open_view(model, 3, profile=profile, caps=capabilities(rates=(72,)))
                self.assertFalse(model.has_index_selector)

    def test_exact_aspect_and_supported_pairs_determine_slider_stops(self):
        model = StreamSettings()
        for generation, profile, pair in (
            (1, "Index", INDEX), (2, "PICO 4", SQUARE), (3, "Custom", SQUARE),
        ):
            with self.subTest(profile=profile):
                open_view(model, generation, profile=profile)
                self.assertEqual(model.slider_pairs, (pair,))
                self.assertEqual(model.slider_stops("encode"), (pair.encode,))
                self.assertEqual(model.slider_stops("decode"), (pair.decode,))
                model.edit_slider_pair(pair)
                self.assertEqual(model.save(), SettingsInputs(pair.encode, pair.decode))
        mixed = StreamPair(INDEX.encode, SQUARE.decode)
        open_view(model, 4, profile="Index", caps=capabilities(pairs=(mixed,)))
        self.assertEqual(model.slider_pairs, ())
        self.assertEqual(model.slider_stops("encode"), ())
        self.assertEqual(model.slider_stops("decode"), ())
        with self.assertRaises(ValueError):
            model.edit_slider_pair(mixed)

    def test_typed_dimensions_keep_units_and_reject_incompatible_pair(self):
        model = StreamSettings()
        open_view(model)
        for width, height in ((True, 1201), (0, 1201), (-1, 1201), (1401, 0),
                              (1401.0, 1201), ("1401.5", 1201), ("", 1201), (1400, 1201)):
            with self.subTest(width=width, height=height), self.assertRaises(ValueError):
                model.edit_typed_size("encode", width, height)
        model.edit_typed_size("encode", "1401", 1201)
        self.assertEqual(model.edits, SettingsInputs(encode=TYPED.encode))
        model.edit_typed_size("decode", 500, 500)
        self.assertEqual(model.edits, SettingsInputs(TYPED.encode, SQUARE.decode))
        with self.assertRaisesRegex(ValueError, "unsupported encode/decode pair"):
            model.save()
        self.assertEqual(model.persisted, SettingsInputs())
        model.edit_typed_size("decode", 701, "601")
        model.edit_refresh(80)
        previous = model.save()
        self.assertEqual(previous, SettingsInputs(TYPED.encode, TYPED.decode, 80))
        self.assertEqual(model.edits, SettingsInputs())
        model.edit_typed_size("encode", 1000, 1000)
        model.edit_refresh(120)
        with self.assertRaises(ValueError):
            model.save()
        self.assertEqual(model.persisted, previous)
        model.edit_typed_size("decode", 500, 500)
        self.assertEqual(model.save(), SettingsInputs(SQUARE.encode, SQUARE.decode, 120))

    def test_editing_either_stage_can_transition_between_disjoint_pairs(self):
        for first, second in (("encode", "decode"), ("decode", "encode")):
            with self.subTest(first=first):
                model = StreamSettings()
                open_view(model, caps=capabilities(pairs=(TYPED, SQUARE)))
                edit_pair(model, TYPED)
                model.edit_refresh(80)
                saved = model.save()
                receipt = model.request_readback()
                self.assertTrue(model.receive_readback(receipt, pair=TYPED, refresh_hz=90))
                readback = model.effective
                pending = model.request_readback()

                edit_pair(model, TYPED)
                model.edit_refresh(120)
                size = getattr(SQUARE, first)
                model.edit_typed_size(first, size.width, size.height)
                draft = replace(SettingsInputs(TYPED.encode, TYPED.decode, 120), **{first: size})
                self.assertEqual(model.edits, draft)
                for invalid_width in (0, size.width + 1):
                    with self.assertRaises(ValueError):
                        model.edit_typed_size(first, invalid_width, size.height)
                    self.assertEqual(model.edits, draft)

                with self.assertRaisesRegex(ValueError, "unsupported encode/decode pair"):
                    model.save()
                self.assertEqual(model.edits, draft)
                self.assertEqual(model.persisted, saved)
                self.assertIs(model.effective, readback)
                self.assertIs(model.initial_readback, readback)
                self.assertTrue(model.receive_readback(pending, pair=TYPED, refresh_hz=72))

                size = getattr(SQUARE, second)
                model.edit_typed_size(second, size.width, size.height)
                self.assertEqual(model.save(), SettingsInputs(SQUARE.encode, SQUARE.decode, 120))
                self.assertEqual(model.edits, SettingsInputs())
                self.assertEqual(model.effective, SettingsInputs(TYPED.encode, TYPED.decode, 72))

    def test_index_selector_is_hidden_after_detach_and_pico_reconnect(self):
        model = StreamSettings()
        open_view(model, profile="Index")
        self.assertTrue(model.has_index_selector)
        self.assertEqual(model.refresh_options, (80, 120))
        model.edit_refresh(120)
        model.save()
        stale = model.request_readback()
        model.close_view()

        self.assertFalse(model.has_index_selector)
        self.assertEqual(model.refresh_options, ())
        for edit, args in (
            (model.edit_refresh, (80,)),
            (model.edit_slider_pair, (INDEX,)),
            (model.edit_typed_size, ("encode", 900, 1000)),
            (model.save, ()),
        ):
            with self.subTest(edit=edit.__name__), self.assertRaisesRegex(
                RuntimeError, "open a settings view first"
            ):
                edit(*args)
        self.assertFalse(model.receive_readback(stale, pair=INDEX, refresh_hz=72))

        open_view(model, 2, profile="Index", route=PICO_OS)
        current = model.request_readback()
        self.assertFalse(model.has_index_selector)
        self.assertEqual(model.refresh_options, ())
        self.assertIsNone(model.persisted.refresh_hz)
        with self.assertRaisesRegex(ValueError, "endpoint-supported Index choice"):
            model.edit_refresh(120)
        self.assertFalse(model.receive_readback(stale, pair=INDEX, refresh_hz=72))
        self.assertTrue(model.receive_readback(current, pair=SQUARE, refresh_hz=90))

        open_view(model, 3, profile="Index")
        self.assertTrue(model.has_index_selector)
        self.assertEqual(model.persisted.refresh_hz, 120)

    def test_persistence_is_independent_across_routes_profiles_and_endpoints(self):
        model = StreamSettings()
        fixtures = (
            (INDEX_VIA_PICO, "endpoint", TYPED, 120),
            (INDEX_NATIVE, "endpoint", INDEX, 80),
            (PICO_OS, "endpoint", SQUARE, None),
            (INDEX_VIA_PICO, "other", INDEX, 80),
        )
        for generation, (route, endpoint, pair, rate) in enumerate(fixtures, 1):
            open_view(model, generation, route=route, endpoint=endpoint)
            self.assertEqual(model.persisted, SettingsInputs())
            edit_pair(model, pair)
            if rate is not None:
                model.edit_refresh(rate)
            model.save()
        for generation, (route, endpoint, pair, rate) in enumerate(fixtures, 5):
            open_view(model, generation, route=route, endpoint=endpoint)
            self.assertEqual(model.persisted, SettingsInputs(pair.encode, pair.decode, rate))
        open_view(model, 9, profile="Index")
        self.assertEqual(model.persisted, SettingsInputs(refresh_hz=120))
        model.edit_slider_pair(INDEX)
        model.save()
        open_view(model, 10)
        self.assertEqual(model.persisted, SettingsInputs(TYPED.encode, TYPED.decode, 120))

    def test_initial_readback_is_independent_of_edits_and_persistence(self):
        model = StreamSettings()
        open_view(model)
        first = model.request_readback()
        self.assertTrue(model.receive_readback(first, pair=INDEX, refresh_hz=72))
        initial = SettingsInputs(INDEX.encode, INDEX.decode, 72)
        self.assertEqual(model.initial_readback, initial)
        self.assertEqual(model.effective, initial)
        self.assertEqual(model.edits, SettingsInputs())
        self.assertEqual(model.persisted, SettingsInputs())
        edit_pair(model, TYPED)
        model.edit_refresh(120)
        later = model.request_readback()
        self.assertTrue(model.receive_readback(later, pair=SQUARE, refresh_hz=90))
        self.assertEqual(model.initial_readback, initial)
        self.assertEqual(model.persisted, SettingsInputs())
        self.assertEqual(model.save(), SettingsInputs(TYPED.encode, TYPED.decode, 120))
        self.assertEqual(model.effective, SettingsInputs(SQUARE.encode, SQUARE.decode, 90))

    def test_readbacks_reject_older_duplicate_mismatched_and_late_receipts(self):
        model = StreamSettings()
        open_view(model)
        older = model.request_readback()
        expected = model.request_readback()
        for receipt in (
            older, replace(expected, endpoint="other"), replace(expected, session="other"),
            replace(expected, generation=2), replace(expected, sequence=3),
        ):
            self.assertFalse(model.receive_readback(receipt, pair=INDEX, refresh_hz=72))
            self.assertIsNone(model.effective)
        wrong_units = StreamPair(Size(900, 1000, PER_EYE), INDEX.decode)
        self.assertFalse(model.receive_readback(expected, pair=wrong_units, refresh_hz=72))
        self.assertTrue(model.receive_readback(expected, pair=INDEX, refresh_hz=72))
        self.assertFalse(model.receive_readback(expected, pair=SQUARE, refresh_hz=90))
        self.assertEqual(model.effective, SettingsInputs(INDEX.encode, INDEX.decode, 72))

        late = model.request_readback()
        model.close_view()
        self.assertFalse(model.receive_readback(late, pair=INDEX, refresh_hz=72))
        with self.assertRaises(ValueError):
            open_view(model)
        open_view(model, 2)
        current = model.request_readback()
        self.assertFalse(model.receive_readback(late, pair=INDEX, refresh_hz=72))
        self.assertIsNone(model.initial_readback)
        self.assertTrue(model.receive_readback(current, pair=SQUARE, refresh_hz=90))
