"""Horizontal WGS84 positions, EGM96 conversion, and continuity checks."""

from functools import lru_cache
from pathlib import Path

import numpy as np

EARTH_RADIUS_M = 6_371_008.8


@lru_cache(maxsize=1)
def _grid() -> np.ndarray:
    with np.load(Path(__file__).with_name("data") / "egm96.npz") as grid:
        return grid["centimeters"]


def geoid_offset(lat: np.ndarray, lon: np.ndarray) -> np.ndarray:
    latitude = (np.clip(lat, -90, 90) + 90) * 4
    longitude = ((lon + 180) % 360) * 4
    row, column = latitude.astype(int), longitude.astype(int)
    dy, dx = latitude - row, longitude - column
    next_row, next_column = np.minimum(row + 1, 720), (column + 1) % 1440
    grid = _grid()
    return (
        (1 - dy) * ((1 - dx) * grid[row, column] + dx * grid[row, next_column])
        + dy * ((1 - dx) * grid[next_row, column] + dx * grid[next_row, next_column])
    ) / 100


def distance(lat_a, lon_a, lat_b, lon_b):
    phi_a, phi_b = np.radians(lat_a), np.radians(lat_b)
    delta_lon = np.radians(np.asarray(lon_b) - lon_a)
    hav = (
        np.sin((phi_b - phi_a) / 2) ** 2
        + np.cos(phi_a) * np.cos(phi_b) * np.sin(delta_lon / 2) ** 2
    )
    return 2 * EARTH_RADIUS_M * np.arcsin(np.sqrt(np.clip(hav, 0, 1)))


def trajectory(raw: np.ndarray, estimated: bool) -> tuple[np.ndarray, np.ndarray]:
    """Return t/lat/lon/MSL/home/ellipsoid/segment and horizontal edge lengths."""
    if not len(raw):
        return np.empty((0, 7)), np.empty(0)
    t, lat, lon, msl, home = raw[:, :5].T
    valid = np.isfinite(lat) & np.isfinite(lon)
    speed_limit = 160 if estimated else 120
    if len(raw) >= 3:
        edge = distance(lat[:-1], lon[:-1], lat[1:], lon[1:])
        dt = np.diff(t)
        skip = distance(lat[:-2], lon[:-2], lat[2:], lon[2:])
        isolated = (edge[:-1] > speed_limit * dt[:-1] + 25) & (edge[1:] > speed_limit * dt[1:] + 25)
        isolated &= skip <= speed_limit * (dt[:-1] + dt[1:]) + 25
        valid[1:-1] &= ~isolated
    indices = np.flatnonzero(valid)
    t, lat, lon, msl, home = (field[indices] for field in (t, lat, lon, msl, home))
    edge = distance(lat[:-1], lon[:-1], lat[1:], lon[1:])
    dt = np.diff(t)
    # Invalid coordinate/fix records break the path. A removed isolated spike also leaves a break.
    breaks = (dt > 5) | (np.diff(indices) > 1) | (edge > speed_limit * dt + 25)
    segments = np.cumsum(np.r_[False, breaks]) if len(t) else np.empty(0)
    return np.column_stack((t, lat, lon, msl, home, msl + geoid_offset(lat, lon), segments)), np.r_[
        0, np.where(breaks, np.nan, edge)
    ][: len(t)]
