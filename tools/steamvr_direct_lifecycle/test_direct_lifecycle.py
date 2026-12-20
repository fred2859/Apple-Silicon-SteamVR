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
        self.assertFalse(model.commit(fence))
        self.assertIsNone(model.acquire(fence))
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
                self.assertFalse(model.commit(wrong))
                self.assertIsNone(model.publication)
                self.assertEqual(model.pinned, (fence,))
        self.assertTrue(model.complete_fence(fence))
        self.assertEqual(model.pinned, (fence,))
        self.assertIsNone(model.publication)
        self.assertIsNone(model.acquire(fence))
        self.assertFalse(model.complete_fence(fence))
        self.assertTrue(model.commit(fence))
        self.assertEqual(model.pinned, (fence,))
        published = model.publication
        self.assertEqual((published.fence, published.eyes), (fence, STEREO))
        self.assertFalse(model.complete_fence(fence))
        self.assertFalse(model.commit(fence))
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
                fence = model.present(replacement, sync_texture=110)
                self.assertTrue(model.complete_fence(fence))
                self.assertTrue(model.commit(fence))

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
        self.assertTrue(model.commit(fence))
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
        with self.assertRaises(BlockingIOError):
            model.present(retry, sync_texture=111)
        self.assertTrue(model.commit(first))
        published = model.publication
        with self.assertRaises(BlockingIOError):
            model.present(retry, sync_texture=111)
        receipt = model.acquire(first)
        self.assertIs(receipt.fence, first)
        self.assertIsNone(model.acquire(first))
        with self.assertRaises(BlockingIOError):
            model.present(retry, sync_texture=111)
        self.assertEqual(model.pinned, (first,))
        self.assertTrue(model.release(receipt))
        self.assertFalse(model.release(receipt))
        self.assertEqual(model.pinned, ())
        second = model.present(retry, sync_texture=111)
        self.assertEqual(second.slot, first.slot)
        self.assertEqual(model.pinned, (second,))
        self.assertIs(model.publication, published)
        self.assertFalse(model.complete_fence(first))
        self.assertFalse(model.release(receipt))
        self.assertEqual(model.pinned, (second,))
        self.assertTrue(model.complete_fence(second))
        self.assertTrue(model.commit(second))
        self.assertEqual(model.publication.eyes, (Eye(103), Eye(104)))
        second_receipt = model.acquire(second)
        self.assertFalse(model.release(receipt))
        self.assertEqual(model.pinned, (second,))
        self.assertTrue(model.release(second_receipt))

    def test_out_of_order_ready_reservation_cannot_replace_newer_publication(self):
        model = start()
        first = model.present(submit(model), sync_texture=110)
        second = model.present(submit(model), sync_texture=111)
        self.assertEqual(model.pinned, (first, second))
        self.assertTrue(model.complete_fence(second))
        self.assertTrue(model.commit(second))
        self.assertTrue(model.complete_fence(first))
        self.assertEqual(model.pinned, (first, second))
        self.assertFalse(model.commit(first))
        self.assertEqual(model.pinned, (second,))
        self.assertEqual(model.publication.fence, second)
        self.assertFalse(model.complete_fence(first))
        self.assertIsNone(model.acquire(first))

    def test_broker_backpressure_keeps_ready_reservation_for_retry(self):
        model = start()
        first = model.present(submit(model), sync_texture=110)
        second = model.present(submit(model), sync_texture=111)
        self.assertTrue(model.complete_fence(first))
        self.assertTrue(model.commit(first))
        published = model.publication
        self.assertTrue(model.complete_fence(second))
        for _ in range(2):
            with self.assertRaises(BlockingIOError):
                model.commit(second)
            self.assertIs(model.publication, published)
            self.assertEqual(model.pinned, (first, second))
            self.assertIsNone(model.acquire(second))
        self.assertFalse(model.complete_fence(second))
        first_receipt = model.acquire(first)
        self.assertTrue(model.commit(second))
        self.assertFalse(model.commit(second))
        self.assertIs(model.publication.fence, second)
        self.assertEqual(model.pinned, (first, second))
        second_receipt = model.acquire(second)
        self.assertTrue(model.release(second_receipt))
        self.assertFalse(model.release(second_receipt))
        self.assertEqual(model.pinned, (first,))
        self.assertTrue(model.release(first_receipt))
        self.assertEqual(model.pinned, ())

    def test_terminal_requires_original_receipt_with_all_identities(self):
        model = start()
        token = model.present(submit(model), sync_texture=110)
        self.assertTrue(model.complete_fence(token))
        self.assertTrue(model.commit(token))
        receipt = model.acquire(token)
        self.assertIsNotNone(receipt)
        for wrong in (
            token,
            replace(receipt),
            replace(receipt, broker_instance=object()),
            replace(receipt, fence=replace(token, slot=1)),
            replace(receipt, fence=replace(token, sync_texture=111)),
            *(
                replace(receipt, fence=replace(token, batch=replace(token.batch, **changes)))
                for changes in (
                    {"connection": "other"}, {"session": "other"}, {"generation": 2}, {"number": 2},
                )
            ),
        ):
            with self.subTest(receipt=wrong):
                self.assertFalse(model.release(wrong))
                self.assertEqual(model.pinned, (token,))
        self.assertTrue(model.release(receipt))
        self.assertFalse(model.release(receipt))
        self.assertEqual(model.pinned, ())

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
                self.assertFalse(model.commit(stale))
                self.assertIsNone(model.acquire(stale))
                self.assertEqual(model.pinned, (fence,))
                self.assertIsNone(model.publication)
                self.assertTrue(model.complete_fence(fence))

    def test_close_cancels_pending_ready_and_unacquired_frames(self):
        for phase in ("pending", "ready", "published"):
            with self.subTest(phase=phase):
                model = start()
                fence = model.present(submit(model), sync_texture=110)
                if phase != "pending":
                    self.assertTrue(model.complete_fence(fence))
                if phase == "published":
                    self.assertTrue(model.commit(fence))
                staged = submit(model)
                model.close()
                self.assertIsNone(model.publication)
                self.assertEqual(model.pinned, ())
                self.assertEqual(model.quarantined, ())
                self.assertFalse(model.complete_fence(fence))
                self.assertFalse(model.commit(fence))
                self.assertIsNone(model.acquire(fence))
                self.assertFalse(model.submit_layer(staged, STEREO))
                self.assertIsNone(model.present(staged, sync_texture=111))
                with self.assertRaises(RuntimeError):
                    model.begin_batch()
                with self.assertRaises(ValueError):
                    model.open_session(connection="connection", session="session", generation=1)
                model.open_session(connection="connection", session="session", generation=2)
                replacement = model.present(submit(model), sync_texture=110)
                self.assertEqual(replacement.slot, fence.slot)
                self.assertFalse(model.complete_fence(fence))
                self.assertFalse(model.commit(fence))
                self.assertIsNone(model.acquire(fence))
                self.assertEqual(model.pinned, (replacement,))

    def test_close_quarantines_acquired_storage_until_old_terminal_arrives(self):
        model = start()
        old = model.present(submit(model), sync_texture=110)
        self.assertTrue(model.complete_fence(old))
        self.assertTrue(model.commit(old))
        old_receipt = model.acquire(old)
        pending = model.present(submit(model), sync_texture=111)
        model.close()
        self.assertIsNone(model.publication)
        self.assertEqual(model.pinned, (old,))
        self.assertEqual(model.quarantined, (old_receipt,))
        self.assertFalse(model.complete_fence(pending))
        self.assertIsNone(model.acquire(old))

        model.open_session(connection="connection", session="session", generation=2)
        newer = model.present(submit(model), sync_texture=111)
        self.assertEqual(newer.slot, pending.slot)
        self.assertTrue(model.complete_fence(newer))
        self.assertTrue(model.commit(newer))
        newer_receipt = model.acquire(newer)
        self.assertIsNot(old_receipt.broker_instance, newer_receipt.broker_instance)
        self.assertFalse(model.complete_fence(pending))
        self.assertFalse(model.commit(old))
        self.assertIsNone(model.acquire(old))
        staged = submit(model)
        with self.assertRaises(BlockingIOError):
            model.present(staged, sync_texture=110)
        for forged in (
            replace(old_receipt),
            replace(old_receipt, broker_instance=newer_receipt.broker_instance),
            replace(old_receipt, fence=replace(old, batch=replace(old.batch, generation=2))),
        ):
            self.assertFalse(model.release(forged))
            self.assertEqual(model.quarantined, (old_receipt,))
            self.assertEqual(model.pinned, (old, newer))

        publication = model.publication
        self.assertTrue(model.release(old_receipt))
        self.assertEqual(model.quarantined, ())
        self.assertEqual(model.pinned, (newer,))
        self.assertIs(model.publication, publication)
        reused = model.present(staged, sync_texture=110)
        self.assertEqual(reused.slot, old.slot)
        self.assertTrue(model.complete_fence(reused))
        self.assertTrue(model.commit(reused))
        reused_receipt = model.acquire(reused)
        self.assertFalse(model.release(old_receipt))
        self.assertEqual(model.pinned, (reused, newer))
        self.assertTrue(model.release(reused_receipt))
        self.assertTrue(model.release(newer_receipt))
