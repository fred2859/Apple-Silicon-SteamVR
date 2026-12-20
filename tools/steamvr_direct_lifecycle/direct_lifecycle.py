"""Synthetic one-layer lifecycle using the public Direct008 call sequence."""

from dataclasses import dataclass
from typing import Optional, Tuple


FULL_BOUNDS = (0, 0, 1, 1)  # uMin, vMin, uMax, vMax


def _handle(value):
    return type(value) is int and value > 0


@dataclass(frozen=True)
class Eye:
    texture: int
    bounds: tuple = FULL_BOUNDS
    depth_texture: Optional[int] = None


@dataclass(frozen=True)
class Batch:
    connection: str
    session: str
    generation: int
    number: int

    def __post_init__(self):
        if type(self.generation) is not int or not _handle(self.number):
            raise ValueError("expected integer generation and positive batch number")


@dataclass(frozen=True)
class FenceToken:
    batch: Batch
    slot: int
    sync_texture: int

    def __post_init__(self):
        if type(self.slot) is not int or self.slot < 0 or not _handle(self.sync_texture):
            raise ValueError("expected a nonnegative slot and positive sync handle")


@dataclass(frozen=True)
class PresentedStereo:
    fence: FenceToken
    eyes: Tuple[Eye, Eye]


class DirectLifecycle:
    """Track staged stereo and generation-scoped in-flight slots offline."""

    def __init__(self, slot_count=2):
        if not _handle(slot_count):
            raise ValueError("expected a positive slot count")
        self._slot_count = slot_count
        self._generation = -1
        self.close()

    def open_session(self, *, connection, session, generation):
        if not all(isinstance(value, str) and value for value in (connection, session)):
            raise ValueError("expected connection and session identifiers")
        if type(generation) is not int or generation <= self._generation:
            raise ValueError("expected a newer generation")
        self.close()
        self._connection = connection
        self._session = session
        self._generation = generation
        self._batch_number = 0

    def close(self):
        """Retire the session's entire slot namespace and clear publication."""
        self._connection = None
        self._batch = self._eyes = None
        self._in_flight = {}
        self._publication = None

    @property
    def publication(self):
        return self._publication

    @property
    def pinned(self):
        """Return the fence token holding each occupied slot."""
        return tuple(entry.fence for _, entry in sorted(self._in_flight.items()))

    def begin_batch(self):
        if self._connection is None:
            raise RuntimeError("open a session before beginning a batch")
        self._batch_number += 1
        self._batch = Batch(self._connection, self._session, self._generation, self._batch_number)
        self._eyes = None
        self._rejected = False
        return self._batch

    def submit_layer(self, batch, eyes):
        """Stage one ordered left/right pair. Any second layer poisons the batch."""
        if self._batch is None or batch != self._batch or self._rejected:
            return False
        if (
            self._eyes is not None
            or not isinstance(eyes, (tuple, list))
            or len(eyes) != 2
            or any(
                not isinstance(eye, Eye)
                or not _handle(eye.texture)
                or eye.bounds != FULL_BOUNDS
                or eye.depth_texture is not None
                for eye in eyes
            )
        ):
            self._eyes = None
            self._rejected = True
            return False
        self._eyes = tuple(eyes)
        return True

    def present(self, batch, *, sync_texture):
        """Pin a slot for a valid batch, or raise BlockingIOError for a retry."""
        if self._batch is None or batch != self._batch or self._rejected:
            return None
        if self._eyes is None or not _handle(sync_texture):
            self._eyes = None
            self._rejected = True
            return None
        slot = next((index for index in range(self._slot_count) if index not in self._in_flight), None)
        if slot is None:
            raise BlockingIOError("all slots are awaiting their fence callbacks")
        token = FenceToken(batch, slot, sync_texture)
        self._in_flight[slot] = PresentedStereo(token, self._eyes)
        self._batch = self._eyes = None
        return token

    def complete_fence(self, token):
        """Publish only on a matching, unconsumed fence from the active session."""
        if not isinstance(token, FenceToken):
            return False
        entry = self._in_flight.get(token.slot)
        if entry is None or entry.fence != token:
            return False
        del self._in_flight[token.slot]
        if self._publication is not None:
            if token.batch.number <= self._publication.fence.batch.number:
                return False
        self._publication = entry
        return True
