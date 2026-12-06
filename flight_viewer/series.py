"""Full-resolution numeric storage and bounded visual series."""

from array import array

import numpy as np

NAN = float("nan")


class Series:
    def __init__(self, *fields: str):
        self.fields = fields
        self.values = array("d")

    def add(self, time: float, *values: float | None) -> None:
        self.values.append(time)
        self.values.extend(NAN if value is None else value for value in values)

    def matrix(self, offset: float) -> np.ndarray:
        data = np.frombuffer(self.values, dtype=np.float64).reshape(-1, len(self.fields) + 1)
        if not len(data):
            return data
        if not np.all(np.diff(data[:, 0]) > 0):
            data = data[np.argsort(data[:, 0], kind="stable")]
            data = data[np.r_[np.diff(data[:, 0]) != 0, True]]
        data[:, 0] -= offset
        return data


def subset(rows: np.ndarray, start: float, end: float) -> np.ndarray:
    times = rows[:, 0]
    return rows[np.searchsorted(times, start) : np.searchsorted(times, end, side="right")]


def indices(
    rows: np.ndarray, budget: int, columns: list[int], anchors=(), segment=None
) -> np.ndarray:
    """Keep packet boundaries, requested times, and bucket extrema."""
    count = len(rows)
    if count <= budget:
        return np.arange(count)
    bounds = np.linspace(0, count, max(2, budget // (2 + 2 * len(columns))) + 1, dtype=int)
    keep = {0, count - 1}
    times = rows[:, 0]
    for anchor in anchors:
        ix = int(np.searchsorted(times, anchor))
        keep.update(i for i in (ix - 1, ix) if 0 <= i < count)
    if segment is not None:
        for point_index in np.flatnonzero(np.diff(rows[:, segment])):
            keep.update((int(point_index), int(point_index) + 1))
    for col in columns:
        values = rows[:, col]
        for point_index in np.flatnonzero(np.isfinite(values[1:]) != np.isfinite(values[:-1])):
            keep.update((int(point_index), int(point_index) + 1))
    for left, right in zip(bounds[:-1], bounds[1:], strict=True):
        keep.update((int(left), int(right - 1)))
        for col in columns:
            values = rows[left:right, col]
            if np.isfinite(values).any():
                keep.update((int(left + np.nanargmin(values)), int(left + np.nanargmax(values))))
    return np.array(sorted(keep))


def json_rows(rows: np.ndarray) -> list:
    values = rows.astype(object)
    values[~np.isfinite(rows)] = None
    return values.tolist()


def rounded(value: float) -> float | None:
    return round(float(value), 3) if np.isfinite(value) else None
