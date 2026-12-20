"""Synthetic one-layer lifecycle using the public Direct008 call sequence."""

from dataclasses import dataclass
from enum import Enum, auto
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


@dataclass(frozen=True)
class ConsumerReceipt:
    broker_instance: object
    fence: FenceToken


class _Phase(Enum):
    PRODUCER_PENDING = auto()
    READY = auto()
    PUBLISHED = auto()
    ACQUIRED = auto()


@dataclass
class _Reservation:
    stereo: PresentedStereo
    phase: _Phase = _Phase.PRODUCER_PENDING
    receipt: Optional[ConsumerReceipt] = None


class DirectLifecycle:
    """Track synthetic producer, broker, and consumer ownership of stereo slots."""

    def __init__(self, slot_count=2):
        if not _handle(slot_count):
            raise ValueError("expected a positive slot count")
        self._slot_count = slot_count
        self._generation = -1
        self._in_flight = {}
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
        self._broker_instance = object()

    def close(self):
        """Cancel producer and broker work, quarantining all acquired slots."""
        self._connection = None
        self._broker_instance = None
        self._batch = self._eyes = None
        self._in_flight = {
            slot: entry for slot, entry in self._in_flight.items()
            if entry.phase is _Phase.ACQUIRED
        }
        self._publication = None

    @property
    def publication(self):
        return self._publication

    @property
    def pinned(self):
        """Return the fence token holding each occupied slot."""
        return tuple(entry.stereo.fence for _, entry in sorted(self._in_flight.items()))

    @property
    def quarantined(self):
        """Return receipts holding storage from retired broker instances."""
        return tuple(
            entry.receipt for _, entry in sorted(self._in_flight.items())
            if entry.receipt is not None
            and entry.receipt.broker_instance is not self._broker_instance
        )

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
            raise BlockingIOError("all stereo slots are pinned")
        token = FenceToken(batch, slot, sync_texture)
        self._in_flight[slot] = _Reservation(PresentedStereo(token, self._eyes))
        self._batch = self._eyes = None
        return token

    def _find_reservation(self, token, phase):
        if not isinstance(token, FenceToken):
            return None
        entry = self._in_flight.get(token.slot)
        if entry is not None and entry.stereo.fence is token and entry.phase is phase:
            return entry
        return None

    def complete_fence(self, token):
        """Verify producer readiness once, keeping the reservation pinned."""
        entry = self._find_reservation(token, _Phase.PRODUCER_PENDING)
        if entry is None:
            return False
        entry.phase = _Phase.READY
        return True

    def commit(self, token):
        """Publish a ready reservation, or raise BlockingIOError for a retry."""
        entry = self._find_reservation(token, _Phase.READY)
        if entry is None:
            return False
        if (
            self._publication is not None
            and token.batch.number <= self._publication.fence.batch.number
        ):
            del self._in_flight[token.slot]
            return False
        if any(item.phase is _Phase.PUBLISHED for item in self._in_flight.values()):
            raise BlockingIOError("broker publication is awaiting consumer acquire")
        entry.phase = _Phase.PUBLISHED
        self._publication = entry.stereo
        return True

    def acquire(self, token):
        """Transfer a published slot once and issue its terminal receipt."""
        entry = self._find_reservation(token, _Phase.PUBLISHED)
        if entry is None:
            return None
        receipt = ConsumerReceipt(self._broker_instance, token)
        entry.receipt = receipt
        entry.phase = _Phase.ACQUIRED
        return receipt

    def release(self, receipt):
        """Accept an exact terminal receipt once, even for quarantined storage."""
        if not isinstance(receipt, ConsumerReceipt):
            return False
        entry = self._find_reservation(receipt.fence, _Phase.ACQUIRED)
        if entry is None or entry.receipt is not receipt:
            return False
        del self._in_flight[receipt.fence.slot]
        return True
