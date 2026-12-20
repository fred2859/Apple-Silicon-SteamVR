"""Capability-aware PICO Connect settings contract for offline tests."""

from dataclasses import dataclass, replace
from fractions import Fraction
from typing import FrozenSet, Optional

from settings_oracle import (
    DEVICE_OPTIONS, EXTERNAL, INDEX_NATIVE, INDEX_VIA_PICO, NATIVE_RATES, PICO_OS,
    _DEVICE_ASPECTS, _dimension, _exact,
)


PER_EYE = "per_eye"
PACKED = "packed"


@dataclass(frozen=True, order=True)
class Size:
    width: int
    height: int
    unit: str

    def __post_init__(self):
        if (
            type(self.width) is not int or self.width <= 0
            or type(self.height) is not int or self.height <= 0
            or self.unit not in (PER_EYE, PACKED)
        ):
            raise ValueError("expected positive whole dimensions and a declared unit")


@dataclass(frozen=True, order=True)
class StreamPair:
    encode: Size
    decode: Size


@dataclass(frozen=True)
class StreamCapabilities:
    encode_unit: str
    decode_unit: str
    encode_sizes: FrozenSet[Size]
    decode_sizes: FrozenSet[Size]
    pairs: FrozenSet[StreamPair]
    index_rates: FrozenSet[int] = frozenset()

    def __post_init__(self):
        for field in ("encode_sizes", "decode_sizes", "pairs", "index_rates"):
            object.__setattr__(self, field, frozenset(getattr(self, field)))
        for unit, sizes in (
            (self.encode_unit, self.encode_sizes), (self.decode_unit, self.decode_sizes)
        ):
            if unit not in (PER_EYE, PACKED) or any(size.unit != unit for size in sizes):
                raise ValueError("sizes must use their stage's declared unit")
        if any(pair.encode not in self.encode_sizes or pair.decode not in self.decode_sizes
               for pair in self.pairs):
            raise ValueError("pairs must use declared encode and decode sizes")
        if any(type(rate) is not int or rate <= 0 for rate in self.index_rates):
            raise ValueError("expected positive integer Index capability rates")


@dataclass(frozen=True)
class SettingsInputs:
    encode: Optional[Size] = None
    decode: Optional[Size] = None
    refresh_hz: Optional[Fraction] = None


@dataclass(frozen=True)
class ReadbackReceipt:
    endpoint: str
    session: str
    generation: int
    sequence: int

    def __post_init__(self):
        if type(self.generation) is not int or type(self.sequence) is not int:
            raise ValueError("generation and sequence must be integers")


class StreamSettings:
    """Model view-local edits and readbacks alongside saved endpoint inputs."""

    def __init__(self):
        self._generation = -1
        self._saved_pairs = {}
        self._saved_rates = {}
        self.close_view()

    def open_view(self, *, endpoint, session, generation, route, profile, capabilities):
        if not all(isinstance(value, str) and value for value in (endpoint, session)):
            raise ValueError("expected an endpoint and session")
        if type(generation) is not int or generation <= self._generation:
            raise ValueError("expected a newer view generation")
        if route not in (INDEX_NATIVE, INDEX_VIA_PICO, PICO_OS, EXTERNAL):
            raise ValueError("unknown endpoint route")
        if profile not in DEVICE_OPTIONS or not isinstance(capabilities, StreamCapabilities):
            raise ValueError("expected a profile and endpoint capabilities")
        self.close_view()
        self._endpoint = endpoint
        self._session = session
        self._generation = generation
        self._route = route
        self._profile = profile
        self._caps = capabilities
        self._sequence = 0

    def close_view(self):
        self._endpoint = None
        self._pending = None
        self._edits = SettingsInputs()
        self._initial = self._effective = None

    def _require_view(self):
        if self._endpoint is None:
            raise RuntimeError("open a settings view first")

    @property
    def refresh_options(self):
        self._require_view()
        if self._route in (INDEX_NATIVE, INDEX_VIA_PICO):
            return tuple(rate for rate in NATIVE_RATES if rate in self._caps.index_rates)
        return ()

    @property
    def has_index_selector(self):
        return bool(self.refresh_options)

    @property
    def slider_pairs(self):
        self._require_view()
        width, height = _DEVICE_ASPECTS[self._profile]
        return tuple(sorted(
            pair for pair in self._caps.pairs
            if pair.encode.width * height == pair.encode.height * width
            and pair.decode.width * height == pair.decode.height * width
        ))

    def slider_stops(self, stage):
        if stage not in ("encode", "decode"):
            raise ValueError("expected encode or decode")
        return tuple(sorted({getattr(pair, stage) for pair in self.slider_pairs}))

    @property
    def edits(self):
        return self._edits

    @property
    def initial_readback(self):
        return self._initial

    @property
    def effective(self):
        return self._effective

    @property
    def persisted(self):
        self._require_view()
        endpoint_route = (self._endpoint, self._route)
        pair = self._saved_pairs.get((*endpoint_route, self._profile))
        return SettingsInputs(
            pair.encode if pair else None, pair.decode if pair else None,
            self._saved_rates.get(endpoint_route),
        )

    def edit_refresh(self, hz):
        rate = _exact(hz)
        if rate not in self.refresh_options:
            raise ValueError("refresh is not an endpoint-supported Index choice")
        self._edits = replace(self._edits, refresh_hz=rate)

    def edit_slider_pair(self, pair):
        if pair not in self.slider_pairs:
            raise ValueError("unsupported slider pair for this profile")
        self._edits = replace(self._edits, encode=pair.encode, decode=pair.decode)

    def edit_typed_size(self, stage, width, height):
        self._require_view()
        if self._profile != "Custom" or stage not in ("encode", "decode"):
            raise ValueError("typed dimensions require a Custom encode or decode stage")
        size = Size(_dimension(width), _dimension(height), getattr(self._caps, stage + "_unit"))
        if size not in getattr(self._caps, stage + "_sizes"):
            raise ValueError("unsupported dimensions")
        edits = replace(self._edits, **{stage: size})
        if edits.encode is not None and edits.decode is not None:
            self._validate_pair(edits.encode, edits.decode)
        self._edits = edits

    def _validate_pair(self, encode, decode):
        pair = StreamPair(encode, decode)
        if pair not in self._caps.pairs:
            raise ValueError("unsupported encode/decode pair")
        return pair

    def save(self):
        saved = self.persisted
        endpoint_route = (self._endpoint, self._route)
        if self._edits.encode is not None or self._edits.decode is not None:
            pair = self._validate_pair(
                self._edits.encode or saved.encode, self._edits.decode or saved.decode
            )
            self._saved_pairs[(*endpoint_route, self._profile)] = pair
        if self._edits.refresh_hz is not None:
            self._saved_rates[endpoint_route] = self._edits.refresh_hz
        self._edits = SettingsInputs()
        return self.persisted

    def request_readback(self):
        self._require_view()
        self._sequence += 1
        self._pending = ReadbackReceipt(
            self._endpoint, self._session, self._generation, self._sequence
        )
        return self._pending

    def receive_readback(self, receipt, *, pair, refresh_hz):
        """Accept the latest outstanding receipt once, without changing inputs."""
        if self._pending is None or receipt != self._pending:
            return False
        try:
            rate = None if refresh_hz is None else _exact(refresh_hz)
        except (ValueError, ZeroDivisionError):
            return False
        if pair not in self._caps.pairs or (rate is not None and rate <= 0):
            return False
        self._effective = SettingsInputs(pair.encode, pair.decode, rate)
        if self._initial is None:
            self._initial = self._effective
        self._pending = None
        return True
