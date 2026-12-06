import hashlib
import json
import threading
import time
from datetime import UTC, datetime
from urllib.error import HTTPError
from urllib.request import Request, urlopen

import numpy as np
import pytest

from flight_viewer.analysis import _speed, analyze
from flight_viewer.dataflash import Cancelled, LogError
from flight_viewer.exports import export
from flight_viewer.geography import distance, geoid_offset, trajectory
from flight_viewer.jobs import Jobs
from flight_viewer.local_assets import Settings, maps_server
from flight_viewer.series import indices
from flight_viewer.timebase import GPS_LEAPS, gps_utc
from tests.synthetic import definition, fixture, packet


def test_binary_recovery_and_scoped_statistics(tmp_path):
    path = fixture(tmp_path / "Flight – 日本語.BIN", corruption=True)
    original = hashlib.sha256(path.read_bytes()).digest()
    progress = []
    result = analyze(path, progress.append)
    assert hashlib.sha256(path.read_bytes()).digest() == original
    assert progress[-1] == 1 and progress == sorted(progress)
    data = result.payload
    assert "Partial log recovered" in data["warnings"][0]
    assert data["metadata"]["duration_s"] == 180
    assert data["metadata"]["vehicle"] == "Copter"
    assert data["metadata"]["hardware"] == "SIM-BOARD"
    assert data["metadata"]["flight_count"] == 2
    assert data["metadata"]["primary_track"] == "POS"
    assert data["metadata"]["start_utc"] == "2025-12-01T00:00:00.000Z"
    overview = data["overview"]
    assert overview["armed_s"] == 162
    assert overview["airborne_s"] == 144
    assert overview["distance_m"] > 1500
    assert overview["max_home_distance_m"] > 300
    assert overview["max_home_alt_m"] > 35
    assert overview["max_msl_alt_m"] > 120
    assert overview["max_speed_mps"] == 8
    assert overview["takeoff"] is not None and overview["landing"] is not None
    assert {"LOITER", "AUTO", "RTL"}.issubset(overview["mode_time_s"])
    assert {"0", "1"} == overview["battery"].keys()
    assert overview["battery"]["0"]["capacity_mah"] == 360
    assert overview["battery"]["0"]["energy_wh"] == pytest.approx(6.48, abs=0.001)
    assert overview["gnss"]["0"]["rtk_fixed"] is True
    assert overview["gnss"]["0"]["rtk_float"] is True
    assert overview["gnss"]["1"]["fix_percent"]["1"] > 0
    assert data["parameters"]["LOG_DISARMED"][0]["value"] == 1
    assert sum(e["type"] == "failsafe" for e in data["events"]) == 4
    assert len(set(result.tracks["GPS 2"][:, 6])) == 3
    assert data["flights"][1]["start_s"] == 94
    assert data["flights"][0]["battery"]["0"]["capacity_mah"] == 162


def test_partial_no_gps_no_battery_no_fabricated_flight(tmp_path):
    path = tmp_path / "partial.BIN"
    path.write_bytes(
        definition(1, "MSG", "QZ", "TimeUS,Message", "Q64s")
        + packet("MSG", 100, b"ArduPlane V4.6.0")
        + packet("MSG", 1_000_100, b"Boot complete")
    )
    data = analyze(path).payload
    assert data["metadata"]["start_utc"] is None
    assert data["metadata"]["flight_count"] is None
    assert data["overview"]["armed_s"] is None
    assert data["overview"]["distance_m"] is None
    assert data["overview"]["battery"] == {}
    assert data["overview"]["gnss"] == {}
    assert data["metadata"]["duration_s"] == pytest.approx(1)
    assert not data["tracks"]


@pytest.mark.parametrize(
    "name,data", [("bogus.BIN", b"\xff" * 200), ("short.BIN", b"\xa3\x95\x80"), ("nope.txt", b"")]
)
def test_invalid_files(tmp_path, name, data):
    path = tmp_path / name
    path.write_bytes(data)
    with pytest.raises(LogError):
        analyze(path)


def test_gps_leap_and_invalid_time():
    week, milliseconds = divmod(int(GPS_LEAPS[-1] * 1000), 604_800_000)
    assert gps_utc(week, milliseconds) == datetime(2017, 1, 1, tzinfo=UTC)
    assert gps_utc(week, milliseconds - 1000) is None
    assert gps_utc(0, 0) is None
    assert gps_utc(2395, 604_800_000) is None


def test_geography_and_discontinuities():
    assert distance(0, 179.999, 0, -179.999) == pytest.approx(222.39, abs=0.01)
    assert geoid_offset(np.array([0.0]), np.array([0.0]))[0] == pytest.approx(17.16, abs=0.06)
    raw = np.array(
        [
            [0, 2, 1, 30, 0],
            [1, 2.0001, 1, 31, 1],
            [2, 50, 20, 30, 0],
            [3, 2.0003, 1, 33, 3],
            [4, 2.0004, 1, 34, 4],
            [14, 3, 1, 31, 1],
        ]
    )
    track, edge = trajectory(raw, False)
    assert track[:, 0].tolist() == [0, 1, 3, 4, 14]
    assert track[:, 6].tolist() == [0, 0, 1, 1, 2]
    assert np.isnan(edge[[2, 4]]).all()
    assert np.isfinite(track[:, 5]).all()


def test_downsampling_preserves_breaks_anchors_and_extrema():
    rows = np.column_stack((np.arange(10000), np.sin(np.arange(10000) / 9), np.zeros(10000)))
    rows[4001, 1] = 987
    rows[7123:, 2] = 1
    keep = indices(rows, 400, [1], [240.1], 2)
    assert {0, 240, 241, 4001, 7122, 7123, 9999}.issubset(keep)
    assert len(keep) < 460


def test_exports_and_selected_data(tmp_path):
    result = analyze(fixture(tmp_path / "flight.BIN"))
    for kind in ("kml", "geojson", "csv", "json", "html"):
        target = tmp_path / f"export.{kind}"
        export(result, target, kind, 0)
        assert target.stat().st_size > 100
    geo = json.loads((tmp_path / "export.geojson").read_text())
    assert geo["features"][0]["properties"]["altitude_reference"].startswith("WGS84")
    assert len(geo["features"][0]["geometry"]["coordinates"][0]) == 3
    assert "gx:Track" in (tmp_path / "export.kml").read_text()
    assert json.loads((tmp_path / "export.json").read_text())["selection"]["label"] == "Flight 1"
    export(result, tmp_path / "battery.csv", "csv", 1, "battery:1")
    assert (tmp_path / "battery.csv").read_text().splitlines()[
        0
    ] == "time_utc,elapsed_s,voltage_v,current_a,capacity_mah,energy_wh"
    assert "&lt;" not in (tmp_path / "export.html").read_text()


def test_large_stream_and_cancel(tmp_path):
    path = fixture(tmp_path / "large.BIN", bulk=36)
    assert path.stat().st_size > 10_000_000
    started = time.perf_counter()
    result = analyze(path)
    assert result.payload["metadata"]["records"] > 360_000
    assert len(result.tracks["POS"]) == 181
    assert time.perf_counter() - started < 35
    with pytest.raises(Cancelled):
        analyze(path, cancelled=lambda: True)


def test_jobs_handle_bad_path_and_keep_previous_selection(tmp_path):
    jobs = Jobs()
    path = fixture(tmp_path / "Test Space – 航路.BIN", seconds=5)

    def wait(phase):
        until = time.monotonic() + 5
        while jobs.status()["phase"] != phase and time.monotonic() < until:
            time.sleep(0.005)
        assert jobs.status()["phase"] == phase

    jobs.submit(path)
    wait("ready")
    first, _ = jobs.snapshot()
    jobs.submit(path)
    wait("ready")
    assert jobs.snapshot()[0] is first
    jobs.submit(tmp_path / "bad.BIN")
    wait("error")
    assert jobs.snapshot()[0] is first


def test_asset_origin_fail_closed(tmp_path):
    assets = tmp_path / "site"
    assets.mkdir()
    (assets / "index.html").write_text("ready")
    settings = Settings(tmp_path / "prefs.json")
    tile = tmp_path / "local" / "1" / "1"
    tile.mkdir(parents=True)
    (tile / "1.png").write_bytes(b"local tile")
    settings.set("street", str(tile.parents[1]))
    server, base, token = maps_server(assets, settings, "test")
    thread = threading.Thread(target=server.serve_forever, daemon=True)
    thread.start()
    try:
        with urlopen(base) as page:
            policy = page.headers["Content-Security-Policy"]
            assert "connect-src 'self'" in policy and "https:" not in policy
        with pytest.raises(HTTPError, match="403"):
            urlopen(base + token.lstrip("/") + "/online/1/1/1.png")
        with urlopen(base + token.lstrip("/") + "/street/1/1/1.png") as response:
            assert response.read() == b"local tile"
        with pytest.raises(HTTPError, match="403"):
            urlopen(Request(base, headers={"Sec-Fetch-Site": "cross-site"}))
        with pytest.raises(HTTPError, match="404"):
            urlopen(base + "%2e%2e/prefs.json")
    finally:
        server.shutdown()
        server.server_close()
        thread.join(timeout=2)


def test_plane_uses_logged_flying_estimate_and_separate_agl(tmp_path):
    path = tmp_path / "plane.BIN"
    status = definition(70, "STAT", "QBfB", "TimeUS,isFlying,isFlyProb,Armed", "QBfB")
    terrain = definition(71, "TERR", "QBf", "TimeUS,Status,CHeight", "QBf")
    from struct import pack

    frames = []
    for second, flying, armed, height, terrain_status in [
        (0, 0, 0, 0, 2),
        (1, 0, 1, 0, 2),
        (2, 1, 1, 10, 2),
        (3, 1, 1, 90, 1),
        (4, 0, 1, 1, 2),
        (5, 0, 0, 0, 2),
    ]:
        frames.append(
            b"\xa3\x95"
            + bytes([70])
            + pack("<QBfB", second * 1_000_000, flying, float(flying), armed)
        )
        frames.append(
            b"\xa3\x95" + bytes([71]) + pack("<QBf", second * 1_000_000, terrain_status, height)
        )
    path.write_bytes(
        definition(1, "MSG", "QZ", "TimeUS,Message", "Q64s")
        + status
        + terrain
        + packet("MSG", 0, b"ArduPlane V4.6.0")
        + b"".join(frames)
    )
    result = analyze(path).payload
    assert result["flights"][0]["source"] == "Plane STAT.isFlying estimate"
    assert result["overview"]["airborne_s"] == 2
    assert result["overview"]["armed_s"] == 4
    assert result["overview"]["max_agl_alt_m"] == 10
    assert result["overview"]["max_msl_alt_m"] is None
    assert result["series"]["terrain"]["rows"][3][1] is None
    assert [event["type"] for event in result["events"]].count("take-off") == 1


def test_vertical_speed_falls_back_to_valid_altitude_edges():
    track = np.array([[0, 1, 1, 24], [1, 1, 1, 30], [2, 1, 1, 29], [8, 1, 1, 40]])
    raw = np.full((4, 7), np.nan)
    raw[:, 0] = [0, 0.5, 1.5, 6]
    raw[:, 5] = 3
    speed, source = _speed(track, np.array([0, 3, 3, np.nan]), raw)
    assert "derived" in source
    assert speed[:, 1].tolist() == [3, 3, 3, 3]
    assert speed[:3, 2].tolist() == [6, 6, -1]
    assert np.isnan(speed[-1, 2])
