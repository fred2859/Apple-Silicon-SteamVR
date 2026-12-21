"""Offline reference for collision timing from confirmed display sessions."""

from dataclasses import dataclass
from fractions import Fraction

from settings_oracle import DIVISORS, EXTERNAL, INDEX_NATIVE, INDEX_VIA_PICO, PICO_OS


_ROUTES = (INDEX_NATIVE, INDEX_VIA_PICO, EXTERNAL, PICO_OS)


def _exact(value):
    if type(value) is int or isinstance(value, (str, Fraction)):
        return Fraction(value)
    raise ValueError("use an integer, exact string, or Fraction")


@dataclass(frozen=True)
class TimingPublication:
    route: str
    generation: int
    predicted_seconds: Fraction
    steps: int
    debt_seconds: Fraction


class SessionTiming:
    """Count fixed collision steps using accepted predicted pose timestamps."""

    def __init__(self, divisor):
        if type(divisor) is not int or divisor not in DIVISORS:
            raise ValueError("expected a saved divisor from 1 to 4")
        self._divisor = divisor
        self._generation = -1
        self.lose_authority()

    def confirm_session(self, *, route, generation, visual_hz):
        """Set the authority for a strictly newer generation and clear history."""
        if not isinstance(route, str) or route not in _ROUTES:
            raise ValueError("expected a confirmed route")
        if type(generation) is not int or generation <= self._generation:
            raise ValueError("expected an increasing session generation")
        try:
            rate = _exact(visual_hz)
        except (ValueError, ZeroDivisionError):
            raise ValueError("expected a positive exact visual rate") from None
        if rate <= 0:
            raise ValueError("expected a positive exact visual rate")
        self._route = route
        self._generation = generation
        self._visual_hz = rate
        self._publication = None

    def lose_authority(self):
        """Clear the current authority and publication, keeping the generation."""
        self._route = None
        self._visual_hz = None
        self._publication = None

    def detach(self):
        """Invalidate the session immediately when its source detaches."""
        self.lose_authority()

    @property
    def collision_interval(self):
        if self._visual_hz is not None:
            return self._divisor / self._visual_hz
        return None

    @property
    def publication(self):
        """The latest accepted pose result, or None until the session is seeded."""
        return self._publication

    def submit_pose(self, *, route, generation, visual_hz, predicted_seconds):
        """Accept a matching newer pose, or return None without changing state."""
        if (
            self._route is None
            or not isinstance(route, str)
            or route != self._route
            or type(generation) is not int
            or generation != self._generation
        ):
            return None
        try:
            rate = _exact(visual_hz)
            predicted = _exact(predicted_seconds)
        except (ValueError, ZeroDivisionError):
            return None
        if rate != self._visual_hz:
            return None

        previous = self._publication
        steps, debt = 0, Fraction(0)
        if previous is not None:
            elapsed = predicted - previous.predicted_seconds
            if elapsed <= 0:
                return None
            steps, debt = divmod(previous.debt_seconds + elapsed, self.collision_interval)
        self._publication = TimingPublication(route, generation, predicted, steps, debt)
        return self._publication
