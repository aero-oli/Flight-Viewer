"""Derive armed and airborne intervals from independent evidence."""

from dataclasses import dataclass

import numpy as np

from .series import subset


@dataclass(frozen=True)
class Interval:
    start: float
    end: float
    source: str
    complete: bool = True


def intervals(changes: list[tuple[float, bool]], duration: float, source: str) -> list[Interval]:
    output = []
    start = None
    for time, state in sorted(changes, key=lambda change: change[0]):
        if state and start is None:
            start = time
        elif not state and start is not None:
            output.append(Interval(start, time, source))
            start = None
    if start is not None:
        output.append(Interval(start, duration, source, False))
    return [window for window in output if window.end > window.start]


def infer_airborne(armed: Interval, altitude: np.ndarray) -> list[Interval]:
    """Conservative Copter-only fallback. A crossing must persist for a second."""
    rows = subset(altitude, armed.start, armed.end)
    changes: list[tuple[float, bool]] = []
    candidate = None
    previous = None
    airborne = False
    for time, height in rows:
        if previous is not None and time - previous > 2:
            if airborne:
                changes.append((previous, False))
                airborne = False
            candidate = None
        previous = time
        qualifies = np.isfinite(height) and (height <= 0.7 if airborne else height >= 2)
        if not qualifies:
            candidate = None
            continue
        if candidate is None:
            candidate = time
        if time - candidate >= 1:
            airborne = not airborne
            changes.append((candidate, airborne))
            candidate = None
    windows = intervals(changes, armed.end, "inferred from relative altitude")
    if previous is not None:
        windows = [Interval(w.start, min(w.end, previous), w.source, w.complete) for w in windows]
    return windows


def modes(changes: dict[float, str], start: float, end: float) -> list[dict]:
    entries = sorted(changes.items())
    name = next((mode for time, mode in reversed(entries) if time <= start), "Unknown")
    starts = [(start, name), *((time, mode) for time, mode in entries if start < time < end)]
    result: list[dict] = []
    for (time, mode), stop in zip(starts, [item[0] for item in starts[1:]] + [end], strict=True):
        if result and result[-1]["mode"] == mode:
            result[-1]["end_s"] = stop
        elif stop > time:
            result.append({"start_s": time, "end_s": stop, "mode": mode})
    return result
