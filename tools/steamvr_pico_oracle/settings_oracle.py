"""Offline settings model. Rates are Hz and aspects are width to height."""

from dataclasses import dataclass, replace
from fractions import Fraction
from typing import Optional, Tuple


INDEX_NATIVE = "index_native"
INDEX_VIA_PICO = "index_via_pico"
EXTERNAL = "external"
PICO_OS = "pico_os"
NATIVE_RATES = (80, 90, 120, 144)
DIVISORS = (1, 2, 3, 4)
_DEVICE_ASPECTS = {"Index": (9, 10), "PICO 4": (1, 1), "Custom": (1, 1)}
DEVICE_OPTIONS = tuple(_DEVICE_ASPECTS)
_REPORTED_BY = {EXTERNAL: "steamvr", PICO_OS: "pico_os"}


def _exact(value):
    if type(value) is int or isinstance(value, (str, Fraction)):
        return Fraction(value)
    raise ValueError("use an integer, exact string, or Fraction")


def _dimension(value):
    if isinstance(value, str) and value.strip().isdecimal():
        value = int(value)
    if type(value) is not int or value <= 0:
        raise ValueError("dimensions must be positive integers")
    return value


@dataclass(frozen=True)
class Resolution:
    typed_size: Optional[Tuple[int, int]] = None
    slider: Optional[Fraction] = None


class SettingsOracle:
    """Store Index preferences and track the visual rate of one active session.

    Choose the session route according to its refresh owner. For EXTERNAL and
    PICO_OS the visual rate is unknown until the matching owner reports it.
    A dropdown choice supplies a default aspect for either resolution stage.
    Typed dimensions and slider values are independent committed inputs.
    """

    def __init__(self, device, *, native_index_rate, index_via_pico_rate):
        self.select_device(device)
        self._index_rates = {}
        self.save_index_rate(INDEX_NATIVE, native_index_rate)
        self.save_index_rate(INDEX_VIA_PICO, index_via_pico_rate)
        self._resolutions = {"encode": Resolution(), "decode": Resolution()}
        self._advanced = False
        self._divisor = 1
        self.end_session()

    def begin_session(self, route):
        if route not in self._index_rates and route not in _REPORTED_BY:
            raise ValueError("unknown refresh route")
        self._route = route
        self._observed_rate = None
        self._session = object()
        return self._session

    def end_session(self):
        self._session = self._route = self._observed_rate = None

    def save_index_rate(self, route, hz):
        if route not in (INDEX_NATIVE, INDEX_VIA_PICO):
            raise PermissionError("only Index preferences can be saved here")
        rate = _exact(hz)
        if rate <= 0 or (route == INDEX_NATIVE and rate not in NATIVE_RATES):
            raise ValueError("unsupported refresh rate for this route")
        self._index_rates[route] = rate

    def saved_index_rate(self, route):
        return self._index_rates[route]

    def set_visual_rate(self, hz):
        self.save_index_rate(self._route, hz)

    def observe_refresh(self, session, owner, hz):
        if session is None or session is not self._session:
            raise ValueError("expected the active session token")
        if self._route not in _REPORTED_BY or owner != _REPORTED_BY[self._route]:
            raise PermissionError("refresh report must come from the session owner")
        rate = _exact(hz)
        if rate <= 0:
            raise ValueError("refresh rate must be positive")
        self._observed_rate = rate

    @property
    def visual_rate(self):
        return self._index_rates.get(self._route, self._observed_rate)

    def set_advanced(self, visible):
        if type(visible) is not bool:
            raise ValueError("advanced visibility must be a bool")
        self._advanced = visible

    def select_divisor(self, divisor):
        if not self._advanced:
            raise PermissionError("show advanced settings to select a divisor")
        if type(divisor) is not int or divisor not in DIVISORS:
            raise ValueError("expected a divisor from 1 to 4")
        self._divisor = divisor

    @property
    def divisor(self):
        return self._divisor

    @property
    def physics_options(self):
        rate = self.visual_rate
        if self._advanced and rate is not None:
            return tuple(rate / divisor for divisor in DIVISORS)
        return ()

    @property
    def physics_rate(self):
        rate = self.visual_rate
        return None if rate is None else rate / self._divisor

    def select_device(self, device):
        if not isinstance(device, str) or device not in _DEVICE_ASPECTS:
            raise ValueError("select Index, PICO 4, or Custom")
        self._device = device

    @property
    def device(self):
        return self._device

    @property
    def default_aspect(self):
        return _DEVICE_ASPECTS[self._device]

    def resolution(self, stage):
        return self._resolutions[stage]

    def set_typed_resolution(self, stage, width, height):
        state = self.resolution(stage)
        size = (_dimension(width), _dimension(height))
        self._resolutions[stage] = replace(state, typed_size=size)

    def set_slider(self, stage, value):
        state = self.resolution(stage)
        self._resolutions[stage] = replace(state, slider=_exact(value))
