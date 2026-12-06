"""Independent DataFlash analysis API. Desktop code depends on this module."""

from collections import defaultdict
from collections.abc import Callable
from dataclasses import asdict, dataclass
from datetime import UTC, datetime
from pathlib import Path
from statistics import median
from typing import Any, TypedDict

import numpy as np

from .dataflash import Cancelled, DataFlash, LogError
from .geography import distance, trajectory
from .interpret import Messages, mode_name
from .segments import Interval, infer_airborne, intervals, modes
from .series import indices, json_rows, rounded, subset
from .statistics import average, battery, extreme, gnss

TRACK_FIELDS = ["time_s", "lat", "lon", "alt_msl_m", "alt_home_m", "alt_ellipsoid_m", "segment"]


class SeriesPayload(TypedDict):
    label: str
    fields: list[str]
    rows: list[list[float | None]]


class Payload(TypedDict):
    metadata: dict[str, Any]
    warnings: list[str]
    overview: dict[str, Any]
    flights: list[dict[str, Any]]
    tracks: dict[str, SeriesPayload]
    series: dict[str, SeriesPayload]
    events: list[dict[str, Any]]
    parameters: dict[str, list[dict[str, Any]]]
    messages: list[dict[str, Any]]


@dataclass
class Analysis:
    payload: Payload
    tracks: dict[str, np.ndarray]
    series: dict[str, tuple[list[str], np.ndarray]]


def sampled(
    label: str, fields: list[str], rows: np.ndarray, anchors=(), track=False
) -> SeriesPayload:
    columns = list(range(1, rows.shape[1] - int(track)))
    selected = indices(rows, 4800 if track else 3600, columns, anchors, 6 if track else None)
    if not track and "fix" in fields and len(rows):
        column = fields.index("fix")
        fix = np.nan_to_num(rows[:, column], nan=-1)
        changes = np.flatnonzero(np.diff(fix))
        selected = np.unique(np.r_[selected, changes, changes + 1])
    return {"label": label, "fields": fields, "rows": json_rows(rows[selected])}


def utc_timestamp(timestamp: float | None) -> str | None:
    return (
        datetime.fromtimestamp(timestamp, UTC)
        .isoformat(timespec="milliseconds")
        .replace("+00:00", "Z")
        if timestamp is not None
        else None
    )


def _window(
    start,
    end,
    armed,
    airborne,
    track,
    edges,
    gps_rows,
    primary,
    battery_rows,
    speed,
    mode_records,
    homes,
    terrain,
    label,
    source,
) -> dict:
    path = subset(track, start, end)
    speeds = subset(speed, start, end)
    mode_segments = modes(mode_records, start, end)
    mode_time: dict[str, float] = defaultdict(float)
    for mode in mode_segments:
        mode_time[mode["mode"]] += mode["end_s"] - mode["start_s"]

    home = next((item for item in reversed(homes) if item[0] <= start), None)
    local_homes = ([home] if home is not None else []) + [
        item for item in homes if start < item[0] <= end
    ]
    greatest = []
    relative = path[:, 4].copy()
    for ix, home_record in enumerate(local_homes):
        time, lat, lon, height = home_record
        next_time = local_homes[ix + 1][0] if ix + 1 < len(local_homes) else np.inf
        mask = (path[:, 0] >= time) & (path[:, 0] < next_time)
        if mask.any():
            greatest.append(np.max(distance(path[mask, 1], path[mask, 2], lat, lon)))
            missing = mask & ~np.isfinite(relative)
            if height is not None:
                relative[missing] = path[missing, 3] - height

    stats_rows = subset(np.column_stack((track[:, 0], edges)), start, end)[1:, 1]
    climb = speeds[:, 2]
    gnss_windows = [(item.start, item.end) for item in airborne] or [(start, end)]
    return {
        "label": label,
        "start_s": start,
        "end_s": end,
        "source": source,
        "armed_s": rounded(sum(w.end - w.start for w in armed)) if armed else None,
        "airborne_s": rounded(sum(w.end - w.start for w in airborne)) if airborne else None,
        "airborne_intervals": [asdict(w) for w in airborne],
        "armed_intervals": [asdict(w) for w in armed],
        "distance_m": rounded(np.nansum(stats_rows)) if np.isfinite(stats_rows).any() else None,
        "max_home_distance_m": rounded(max(greatest)) if greatest else None,
        "max_home_alt_m": extreme(relative),
        "max_msl_alt_m": extreme(path[:, 3]),
        "max_agl_alt_m": extreme(subset(terrain, start, end)[:, 1]),
        "max_speed_mps": extreme(speeds[:, 1]),
        "avg_speed_mps": average(speeds, 1),
        "max_climb_mps": extreme(climb[climb > 0]),
        "max_descent_mps": extreme(-climb[climb < 0]),
        "home": [home[1], home[2], home[3]]
        if home is not None
        else (list(local_homes[0][1:]) if local_homes else None),
        "modes": mode_segments,
        "mode_time_s": dict(mode_time),
        "battery": {str(i): battery(subset(rows, start, end)) for i, rows in battery_rows.items()},
        "gnss": {str(i): gnss(rows, gnss_windows) for i, rows in gps_rows.items()},
        "gnss_basis": "Airborne intervals" if airborne else "Selected log interval",
        "primary_gnss": primary,
    }


def _windows(armed: list[Interval], airborne: list[Interval]):
    windows: list[tuple[float, float, list[Interval], list[Interval], str]] = []
    used: set[Interval] = set()
    for arm in armed:
        flight = [w for w in airborne if arm.start <= w.start <= arm.end]
        used.update(flight)
        if not flight:
            windows.append((arm.start, arm.end, [arm], [], "armed session"))
        elif len(flight) == 1:
            windows.append((arm.start, arm.end, [arm], flight, flight[0].source))
        else:
            for ix, air in enumerate(flight):
                start = arm.start if ix == 0 else (flight[ix - 1].end + air.start) / 2
                end = arm.end if ix + 1 == len(flight) else (air.end + flight[ix + 1].start) / 2
                windows.append(
                    (
                        start,
                        end,
                        [
                            Interval(
                                start,
                                end,
                                arm.source,
                                arm.complete if ix + 1 == len(flight) else True,
                            )
                        ],
                        [air],
                        air.source,
                    )
                )
    for air in airborne:
        if air not in used:
            windows.append((air.start, air.end, [], [air], air.source))
    return sorted(windows, key=lambda item: item[0])


def _normalise(messages: Messages, offset: float, duration: float, warnings: list[str]):
    arm_changes = messages.arm
    air_changes = messages.air
    arm_source, air_source = "ARM / EV", "logged EV"
    if messages.vehicle == "Plane" and messages.plane_status:
        if not arm_changes:
            arm_changes = [
                (time, bool(row["Armed"]))
                for time, row in messages.plane_status
                if row.get("Armed") in (0, 1)
            ]
            arm_source = "Plane STAT.Armed"
        if not air_changes:
            air_source = "Plane STAT.isFlying estimate"
            air_changes = []
            last = None
            for time, row in sorted(messages.plane_status, key=lambda item: item[0]):
                active = row.get("isFlying")
                if active not in (0, 1) or active == last:
                    continue
                air_changes.append((time, bool(active)))
                if last is not None:
                    kind, label = (
                        ("take-off", "Aircraft reported flying")
                        if active
                        else ("landing", "Aircraft reported on ground")
                    )
                    messages.event(time, kind, label, row, source=air_source)
                last = active
            if air_changes and air_changes[0][1]:
                warnings.append("Plane was already flying at the first status sample.")
    armed = intervals([(t - offset, active) for t, active in arm_changes], duration, arm_source)
    air = intervals([(t - offset, active) for t, active in air_changes], duration, air_source)
    # A disarm is a bound on a logged open airborne interval, not a recorded landing.
    clipped = []
    for item in air:
        arm = next((window for window in armed if window.start <= item.start <= window.end), None)
        if arm and arm.end < item.end:
            item = Interval(item.start, arm.end, item.source, False)
        if item.end > item.start:
            clipped.append(item)
    air = clipped
    altitude = messages.altitude.matrix(offset)
    for arm in armed:
        if (
            messages.vehicle == "Copter"
            and len(altitude)
            and not any(arm.start <= w.start <= arm.end for w in air)
        ):
            air.extend(infer_airborne(arm, altitude))
    air.sort(key=lambda item: item.start)
    if any(w.source.startswith("inferred") for w in air):
        warnings.append("Some airborne intervals are inferred from Copter relative altitude.")
    if any(not w.complete for w in [*armed, *air]):
        warnings.append(
            "An armed or airborne interval has no observed end. Its duration is a bound."
        )
    return armed, air


def _speed(track: np.ndarray, edges: np.ndarray, gps: np.ndarray | None) -> tuple[np.ndarray, str]:
    gps_speed = gps[:, [0, 5, 6]] if gps is not None and np.isfinite(gps[:, 5]).any() else None
    if gps_speed is not None and np.isfinite(gps_speed[:, 2]).any():
        return gps_speed, "GNSS speed"
    if len(track) < 2:
        return (
            (gps_speed, "GNSS ground speed")
            if gps_speed is not None
            else (np.empty((0, 3)), "Speed")
        )
    dt = np.diff(track[:, 0])
    contiguous = np.isfinite(edges[1:]) & (dt >= 0.05)
    vertical = np.where(contiguous, np.diff(track[:, 3]) / dt, np.nan)
    if gps_speed is not None:
        # Assign an estimated vertical speed only inside the same valid position edge.
        index = np.minimum(np.searchsorted(track[1:, 0], gps_speed[:, 0]), len(track) - 2)
        inside = (track[index, 0] <= gps_speed[:, 0]) & (track[index + 1, 0] >= gps_speed[:, 0])
        gps_speed[inside, 2] = vertical[index[inside]]
        return gps_speed, "GNSS ground speed · vertical speed derived from position"
    return np.column_stack(
        (track[1:, 0], np.where(contiguous, edges[1:] / dt, np.nan), vertical)
    ), "Speed derived from position"


def analyze(
    path: str | Path,
    progress: Callable[[float], None] = lambda _: None,
    cancelled: Callable[[], bool] = lambda: False,
) -> Analysis:
    """Read a log without changing it. Progress is a fraction from 0 to 1."""
    path = Path(path)
    reader = DataFlash(path)
    messages = Messages()
    for name, row in reader.records(progress, cancelled):
        messages.consume(name, row)
    if reader.first_us is None or reader.last_us is None:
        raise LogError("DataFlash messages were found, but no valid onboard timestamps remain.")
    offset = reader.first_us / 1e6
    duration = reader.last_us / 1e6 - offset
    warnings = []
    if reader.corrupt_bytes or reader.malformed or reader.truncated:
        warnings.append(
            f"Partial log recovered. {reader.corrupt_bytes:,} unrecognised bytes, "
            f"{reader.malformed:,} invalid definitions"
            f"{', truncated packet' if reader.truncated else ''}."
        )
    if not duration:
        warnings.append("Only one log timestamp is available.")
    gps_rows = {i: value.matrix(offset) for i, value in messages.gps.items()}
    battery_rows = {i: value.matrix(offset) for i, value in messages.batteries.items()}
    terrain = messages.terrain.matrix(offset)
    direct_heights = {}
    for i, value in messages.gps_vertical.items():
        if i not in gps_rows:
            continue
        vertical = value.matrix(offset)
        raw = gps_rows[i]
        # GPS and GPA normally share one packet timestamp. Avoid attributing a previous fix's height.
        if not len(vertical):
            continue
        matched = np.minimum(np.searchsorted(vertical[:, 0], raw[:, 0]), len(vertical) - 1)
        same = np.abs(vertical[matched, 0] - raw[:, 0]) <= 0.005
        raw[same & (vertical[matched, 1] == 0), 6] = np.nan
        valid = same & np.isfinite(vertical[matched, 2]) & (raw[:, 7] >= 3)
        direct_heights[f"GPS {i + 1}"] = (raw[valid, 0], vertical[matched[valid], 2])
    tracks = {}
    track_edges = {}
    for name, raw in (
        ("POS", messages.position.matrix(offset)),
        ("AHR2", messages.secondary.matrix(offset)),
        *((f"GPS {i + 1}", raw) for i, raw in gps_rows.items()),
    ):
        if cancelled():
            raise Cancelled
        track, edges = trajectory(raw, name in ("POS", "AHR2"))
        if len(track):
            if name in direct_heights:
                times, heights = direct_heights[name]
                target = np.searchsorted(track[:, 0], times)
                exact = (target < len(track)) & (
                    track[np.minimum(target, len(track) - 1), 0] == times
                )
                track[target[exact], 5] = heights[exact]
            tracks[name], track_edges[name] = track, edges
    primary = max(
        gps_rows,
        key=lambda i: (
            np.count_nonzero(gps_rows[i][:, 10] == 1),
            np.count_nonzero(np.isfinite(gps_rows[i][:, 1])),
            -i,
        ),
        default=None,
    )
    ordering = ["POS", "AHR2", f"GPS {(primary or 0) + 1}", *tracks]
    track_name = next(
        (name for name in ordering if name in tracks and len(tracks[name]) >= 2),
        next((name for name in ordering if name in tracks), None),
    )
    track = tracks[track_name] if track_name else np.empty((0, 7))
    edges = track_edges[track_name] if track_name else np.empty(0)
    if not len(track):
        warnings.append("No usable geographic positions are available.")
    elif np.isnan(edges).any():
        warnings.append("The trajectory has discontinuities. Distance excludes those gaps.")
    speed, speed_label = _speed(
        track, edges, gps_rows.get(primary) if primary is not None else None
    )
    homes = sorted((time - offset, lat, lon, height) for time, lat, lon, height in messages.homes)
    if len(track) and homes:
        home_times = np.asarray([item[0] for item in homes])
        home_altitudes = np.asarray([item[3] for item in homes], dtype=float)
        home_ix = np.searchsorted(home_times, track[:, 0], side="right") - 1
        missing = (home_ix >= 0) & ~np.isfinite(track[:, 4])
        track[missing, 4] = track[missing, 3] - home_altitudes[home_ix[missing]]
    armed, air = _normalise(messages, offset, duration, warnings)
    mode_records = {}
    for time, (code, label, row) in messages.mode_records.items():
        mode = mode_name(messages.vehicle, code, label)
        mode_records[time - offset] = mode
        messages.event(time, "mode", mode, row)
    for window in air:
        if window.source.startswith("inferred"):
            messages.event(
                window.start + offset, "take-off", "Take-off inferred", {}, source=window.source
            )
            if window.complete:
                messages.event(
                    window.end + offset, "landing", "Landing inferred", {}, source=window.source
                )
    for event in messages.events:
        event["time_s"] -= offset
        time = event["time_s"]
        nearby = subset(track, time - 3, time + 3)
        if len(nearby):
            point = nearby[np.argmin(abs(nearby[:, 0] - time))]
            event["point"] = json_rows(point.reshape(1, -1))[0]
    events = sorted(messages.events, key=lambda event: event["time_s"])
    for history in messages.parameters.values():
        for entry in history:
            if entry["time_s"] is not None:
                entry["time_s"] -= offset

    timestamp = None
    anchors = messages.anchors.get(primary, []) if primary is not None else []
    if not anchors:
        anchors = next((series for series in messages.anchors.values() if series), [])
    if anchors:
        candidates = [date.timestamp() - time + offset for time, date in anchors]
        centre = median(candidates)
        supported = [candidate for candidate in candidates if abs(candidate - centre) <= 2]
        if len(supported) > len(candidates) / 2:
            timestamp = median(supported)
        if len(supported) != len(candidates):
            warnings.append(
                "GNSS time anchors disagree. The UTC date uses consistent anchors when possible."
            )
    if timestamp is None:
        warnings.append(
            "No trustworthy GNSS time anchor. Times are elapsed from the start of the log."
        )
    if cancelled():
        raise Cancelled
    progress(0.92)

    windows = _windows(armed, air)
    args = (track, edges, gps_rows, primary, battery_rows, speed, mode_records, homes, terrain)
    overview = _window(0, duration, armed, air, *args, "Complete log", "log")
    flights = []
    flight_no = session_no = 0
    for start, end, arm, airborne, source in windows:
        if cancelled():
            raise Cancelled
        if airborne:
            flight_no += 1
            label = f"Flight {flight_no}"
        else:
            session_no += 1
            label = f"Armed session {session_no}"
        flights.append(_window(start, end, arm, airborne, *args, label, source))
    for item in [overview, *flights]:
        matching = [
            e for e in events if item["start_s"] <= e["time_s"] <= item["end_s"] and e.get("point")
        ]
        item["takeoff"] = next((e["point"][1:4] for e in matching if e["type"] == "take-off"), None)
        item["landing"] = next(
            (
                e["point"][1:4]
                for e in reversed(matching)
                if e["type"] == "landing"
                and any(
                    w["complete"] and abs(w["end"] - e["time_s"]) < 0.01
                    for w in item["airborne_intervals"]
                )
            ),
            None,
        )

    series: dict[str, tuple[list[str], np.ndarray]] = {
        "speed": (["time_s", "speed_mps", "climb_mps"], speed),
        "terrain": (["time_s", "alt_agl_m"], terrain),
        "attitude": (["time_s", *messages.attitude.fields], messages.attitude.matrix(offset)),
    }
    for i, rows in gps_rows.items():
        series[f"gnss:{i}"] = (["time_s", *messages.gps[i].fields[6:9]], rows[:, [0, 7, 8, 9]])
    for i, value in messages.accuracy.items():
        series[f"accuracy:{i}"] = (["time_s", *value.fields], value.matrix(offset))
    for i, rows in battery_rows.items():
        series[f"battery:{i}"] = (["time_s", *messages.batteries[i].fields], rows)
    anchor_times = [event["time_s"] for event in events if event["type"] != "message"]
    coverage = []
    for key, fmt in reader.formats.items():
        unit_ids = reader.unit_ids.get(key, "")
        mult_ids = reader.multi_ids.get(key, "")
        coverage.append(
            {
                "name": fmt.name,
                "id": key,
                "count": reader.counts[fmt.name],
                "fields": sorted(reader.fields[fmt.name]),
                "instance_field": fmt.columns[unit_ids.index("#")]
                if "#" in unit_ids and unit_ids.index("#") < len(fmt.columns)
                else None,
                "units": {
                    col: reader.unit_codes.get(ord(unit_ids[i]), "")
                    for i, col in enumerate(fmt.columns)
                    if i < len(unit_ids)
                },
                "multipliers": {
                    col: reader.multipliers.get(ord(mult_ids[i]))
                    for i, col in enumerate(fmt.columns)
                    if i < len(mult_ids)
                },
            }
        )
    payload: Payload = {
        "metadata": {
            "filename": path.name,
            "size_bytes": reader.size,
            "duration_s": duration,
            "start_utc": utc_timestamp(timestamp),
            "end_utc": utc_timestamp(timestamp + duration if timestamp is not None else None),
            "vehicle": messages.vehicle,
            "firmware": messages.firmware,
            "hardware": messages.hardware,
            "flight_count": flight_no if air else None,
            "primary_track": track_name,
            "speed_source": speed_label,
            "records": sum(reader.counts.values()),
        },
        "warnings": warnings,
        "overview": overview,
        "flights": flights,
        "tracks": {
            name: sampled(name, TRACK_FIELDS, values, anchor_times, True)
            for name, values in tracks.items()
        },
        "series": {
            key: sampled(speed_label if key == "speed" else key, fields, values, anchor_times)
            for key, (fields, values) in series.items()
        },
        "events": events,
        "parameters": dict(messages.parameters),
        "messages": sorted(coverage, key=lambda item: item["name"]),
    }
    if cancelled():
        raise Cancelled
    progress(1)
    return Analysis(payload, tracks, series)
