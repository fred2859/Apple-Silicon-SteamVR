import unittest
from dataclasses import replace

from direct_lifecycle import DirectLifecycle, Eye


STEREO = (Eye(101), Eye(102))


def start(*, slots=2):
    model = DirectLifecycle(slots)
    model.open_session(connection="connection", session="session", generation=1)
    return model


def submit(model, eyes=STEREO):
    batch = model.begin_batch()
    if not model.submit_layer(batch, eyes):
        raise AssertionError("expected a complete stereo layer")
    return batch


class DirectLifecycleTests(unittest.TestCase):
    def test_publication_requires_the_exact_fence_once(self):
        model = start()
        batch = submit(model)
        self.assertIsNone(model.publication)
        fence = model.present(batch, sync_texture=110)
        self.assertEqual(fence.batch, batch)
        self.assertEqual(model.pinned, (fence,))
        self.assertIsNone(model.publication)
        for wrong in (
            replace(fence, batch=replace(batch, connection="other")),
            replace(fence, batch=replace(batch, session="other")),
            replace(fence, batch=replace(batch, generation=2)),
            replace(fence, batch=replace(batch, number=2)),
            replace(fence, slot=1),
            replace(fence, sync_texture=111),
        ):
            with self.subTest(fence=wrong):
                self.assertFalse(model.complete_fence(wrong))
                self.assertIsNone(model.publication)
                self.assertEqual(model.pinned, (fence,))
        self.assertTrue(model.complete_fence(fence))
        self.assertEqual(model.pinned, ())
        published = model.publication
        self.assertEqual((published.fence, published.eyes), (fence, STEREO))
        self.assertFalse(model.complete_fence(fence))
        self.assertIs(model.publication, published)

    def test_unsupported_layer_poisons_the_batch(self):
        for eyes in (
            (Eye(101),),
            (Eye(101), Eye(102, depth_texture=201)),
            (Eye(101, bounds=(0, 0, 0.5, 1)), Eye(102)),
            (Eye(101), Eye(0)),
        ):
            with self.subTest(layer=eyes):
                model = start()
                batch = model.begin_batch()
                self.assertFalse(model.submit_layer(batch, eyes))
                self.assertFalse(model.submit_layer(batch, STEREO))
                self.assertIsNone(model.present(batch, sync_texture=110))
                self.assertEqual(model.pinned, ())
                self.assertIsNone(model.publication)
                replacement = submit(model)
                self.assertTrue(model.complete_fence(model.present(replacement, sync_texture=110)))

    def test_second_submit_poisons_the_whole_batch_even_if_it_is_a_duplicate(self):
        model = start()
        batch = submit(model)
        self.assertFalse(model.submit_layer(batch, STEREO))
        self.assertFalse(model.submit_layer(batch, (Eye(103), Eye(104))))
        self.assertIsNone(model.present(batch, sync_texture=110))
        self.assertIsNone(model.publication)
        self.assertEqual(model.pinned, ())

    def test_duplicate_present_and_late_submit_cannot_change_a_sealed_batch(self):
        model = start()
        batch = submit(model)
        fence = model.present(batch, sync_texture=110)
        self.assertIsNone(model.present(batch, sync_texture=110))
        self.assertFalse(model.submit_layer(batch, (Eye(103), Eye(104))))
        self.assertEqual(model.pinned, (fence,))
        self.assertTrue(model.complete_fence(fence))
        self.assertIsNone(model.present(batch, sync_texture=110))
        self.assertEqual(model.publication.eyes, STEREO)

    def test_present_without_stereo_rejects_later_submit_to_same_batch(self):
        model = start()
        batch = model.begin_batch()
        self.assertIsNone(model.present(batch, sync_texture=110))
        self.assertFalse(model.submit_layer(batch, STEREO))
        self.assertIsNone(model.present(batch, sync_texture=110))
        self.assertEqual(model.pinned, ())

    def test_backpressure_leaves_prepared_batch_available_for_retry(self):
        model = start(slots=1)
        first = model.present(submit(model), sync_texture=110)
        retry = submit(model, (Eye(103), Eye(104)))
        for _ in range(2):
            with self.assertRaises(BlockingIOError):
                model.present(retry, sync_texture=111)
            self.assertEqual(model.pinned, (first,))
            self.assertIsNone(model.publication)
        self.assertFalse(model.complete_fence(replace(first, sync_texture=999)))
        self.assertEqual(model.pinned, (first,))
        self.assertTrue(model.complete_fence(first))
        second = model.present(retry, sync_texture=111)
        self.assertEqual(second.slot, first.slot)
        self.assertEqual(model.pinned, (second,))
        self.assertEqual(model.publication.fence, first)
        self.assertFalse(model.complete_fence(first))
        self.assertEqual(model.pinned, (second,))
        self.assertTrue(model.complete_fence(second))
        self.assertEqual(model.publication.eyes, (Eye(103), Eye(104)))

    def test_out_of_order_completions_release_only_the_verified_slot(self):
        model = start()
        first = model.present(submit(model), sync_texture=110)
        second = model.present(submit(model), sync_texture=111)
        self.assertEqual(model.pinned, (first, second))
        self.assertTrue(model.complete_fence(second))
        self.assertEqual(model.pinned, (first,))
        self.assertFalse(model.complete_fence(first))
        self.assertEqual(model.pinned, ())
        self.assertEqual(model.publication.fence, second)
        self.assertFalse(model.complete_fence(first))

    def test_replacement_and_reconnect_reject_stale_tokens_at_reused_slot(self):
        for reconnect in (False, True):
            with self.subTest(reconnect=reconnect):
                model = start(slots=1)
                stale = model.present(submit(model), sync_texture=110)
                if reconnect:
                    model.close()
                model.open_session(
                    connection="connection" if reconnect else "replacement",
                    session="session", generation=2,
                )
                current = model.begin_batch()
                wrong_generation = replace(current, generation=1)
                self.assertFalse(model.submit_layer(wrong_generation, STEREO))
                self.assertIsNone(model.present(wrong_generation, sync_texture=110))
                self.assertTrue(model.submit_layer(current, STEREO))
                fence = model.present(current, sync_texture=110)
                self.assertEqual((fence.slot, fence.batch.number), (stale.slot, stale.batch.number))
                self.assertFalse(model.complete_fence(stale))
                self.assertEqual(model.pinned, (fence,))
                self.assertIsNone(model.publication)
                self.assertTrue(model.complete_fence(fence))

    def test_close_before_or_after_publication_invalidates_session(self):
        for completed in (False, True):
            with self.subTest(completed=completed):
                model = start()
                fence = model.present(submit(model), sync_texture=110)
                if completed:
                    self.assertTrue(model.complete_fence(fence))
                staged = submit(model)
                model.close()
                self.assertIsNone(model.publication)
                self.assertEqual(model.pinned, ())
                self.assertFalse(model.complete_fence(fence))
                self.assertFalse(model.submit_layer(staged, STEREO))
                self.assertIsNone(model.present(staged, sync_texture=111))
                with self.assertRaises(RuntimeError):
                    model.begin_batch()
                with self.assertRaises(ValueError):
                    model.open_session(connection="connection", session="session", generation=1)
