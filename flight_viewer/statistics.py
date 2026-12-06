"""Statistics use unsampled data and do not integrate across telemetry gaps."""

from collections import defaultdict

import numpy as np

from .series import rounded, subset


def extreme(values: np.ndarray, minimum=False) -> float | None:
    finite = values[np.isfinite(values)]
    return rounded((np.min if minimum else np.max)(finite)) if len(finite) else None


def average(rows: np.ndarray, column: int) -> float | None:
    times, values = rows[:, 0], rows[:, column]
    dt = np.diff(times)
    good = (dt <= 5) & np.isfinite(values[:-1]) & np.isfinite(values[1:])
    if good.any():
        return rounded(np.average((values[:-1][good] + values[1:][good]) / 2, weights=dt[good]))
    finite = values[np.isfinite(values)]
    return rounded(np.mean(finite)) if len(finite) else None


def counter(values: np.ndarray) -> float | None:
    # An unavailable sample or counter reset opens a new interval.
    delta = np.diff(values)
    good = np.isfinite(delta) & (delta >= 0)
    return rounded(np.sum(delta[good])) if good.any() else None


def battery(rows: np.ndarray) -> dict:
    voltage = rows[:, 1]
    valid = voltage[np.isfinite(voltage)]
    return {
        "start_v": rounded(valid[0]) if len(valid) else None,
        "end_v": rounded(valid[-1]) if len(valid) else None,
        "min_v": extreme(voltage, minimum=True),
        "max_a": extreme(rows[:, 2]),
        "avg_a": average(rows, 2),
        "capacity_mah": counter(rows[:, 3]),
        "energy_wh": counter(rows[:, 4]),
    }


def gnss(rows: np.ndarray, windows: list[tuple[float, float]]) -> dict:
    held: dict[int, float] = defaultdict(float)
    observed: set[int] = set()
    selected: list[np.ndarray] = []
    times, fixes = rows[:, 0], rows[:, 7]
    for start, end in windows:
        values = subset(rows, start, end)
        if len(values):
            selected.append(values)
            observed.update(int(value) for value in values[:, 7] if np.isfinite(value))
        left = max(0, int(np.searchsorted(times, start, side="right")) - 1)
        right = min(len(times) - 1, int(np.searchsorted(times, end)))
        for ix in range(left, right):
            if np.isfinite(fixes[ix]) and times[ix + 1] - times[ix] <= 5:
                dt = min(end, times[ix + 1]) - max(start, times[ix])
                if dt > 0:
                    held[int(fixes[ix])] += dt
                    observed.add(int(fixes[ix]))
    coverage = sum(held.values())
    duration = sum(end - start for start, end in windows)
    data = np.concatenate(selected) if selected else rows[:0]
    states = data[:, 7][np.isfinite(data[:, 7])]
    return {
        "fix_percent": {
            str(state): rounded(100 * span / duration) for state, span in sorted(held.items())
        }
        if duration
        else {},
        "coverage_percent": rounded(100 * coverage / duration) if duration else None,
        "last_fix": int(states[-1]) if len(states) else None,
        "max_satellites": extreme(data[:, 8]),
        "min_hdop": extreme(data[:, 9], minimum=True),
        "rtk_float": 5 in observed if observed else None,
        "rtk_fixed": 6 in observed if observed else None,
    }
