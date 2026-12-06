"""Map documented message fields to explicit SI fields and event evidence."""

import math
import re
from collections import defaultdict
from datetime import datetime
from typing import Any

from pymavlink.mavutil import mode_mapping_bynumber

from .series import Series
from .timebase import gps_utc

VEHICLES = {1: "Rover", 2: "Copter", 3: "Plane", 4: "Tracker", 7: "Sub", 8: "Blimp"}
MAV_TYPES = {"Plane": 1, "Copter": 2, "Rover": 10, "Tracker": 5, "Sub": 12, "Blimp": 7}
EVENTS = {
    10: "Armed",
    11: "Disarmed",
    15: "Auto-armed",
    17: "Landing possible",
    18: "Landing detected",
    19: "GPS lost",
    25: "Home set",
    28: "Airborne detected",
    30: "Autotune initialised",
    32: "Autotune restarted",
    33: "Autotune succeeded",
    34: "Autotune failed",
    41: "Fence enabled",
    42: "Fence disabled",
}
# ERR subsystem IDs are defined in AP_Logger/AP_Logger.h.
ERRORS = {
    1: "Main",
    2: "Radio",
    3: "Compass",
    4: "Optical flow",
    5: "Radio failsafe",
    6: "Battery failsafe",
    7: "GPS failsafe",
    8: "GCS failsafe",
    9: "Fence failsafe",
    10: "Flight mode",
    11: "GPS",
    12: "Crash check",
    16: "EKF check",
    17: "EKF failsafe",
    18: "Barometer",
    19: "CPU",
    20: "ADS-B failsafe",
    21: "Terrain",
    22: "Navigation",
    23: "Terrain failsafe",
    24: "EKF primary",
    25: "Thrust loss check",
    26: "Sensor failsafe",
    27: "Leak failsafe",
    28: "Pilot input",
    29: "Vibration failsafe",
    30: "Internal error",
    31: "Dead reckoning failsafe",
}
FIRMWARE = re.compile(
    r"\b(ArduCopter|ArduPlane|ArduRover|ArduSub|ArduBlimp|AntennaTracker|Rover)\s+V?\d+(?:\.\d+)+",
    re.I,
)
VEHICLE_NAMES = {
    "arducopter": "Copter",
    "arduplane": "Plane",
    "ardurover": "Rover",
    "rover": "Rover",
    "ardusub": "Sub",
    "antennatracker": "Tracker",
    "ardublimp": "Blimp",
}


def number(row: dict, *keys: str) -> float | None:
    for key in keys:
        value = row.get(key)
        if isinstance(value, (float, int)) and math.isfinite(value):
            return value
    return None


def instance(row: dict, default: int) -> int:
    value = number(row, "I", "Inst", "Instance")
    return int(value) if value is not None and 0 <= value <= 255 else default


def coordinates(row: dict) -> tuple[float | None, float | None]:
    lat, lon = number(row, "Lat"), number(row, "Lng", "Lon")
    if lat is None or lon is None or abs(lat) > 90 or abs(lon) > 180 or (lat == lon == 0):
        return None, None
    return lat, lon


def mode_name(vehicle: str | None, code: int | None, label: str = "") -> str:
    if label and re.fullmatch(r"[A-Za-z][A-Za-z0-9 _-]{1,24}", label):
        return label
    modes = mode_mapping_bynumber(MAV_TYPES.get(vehicle or "", -1)) or {}
    return modes.get(code, f"Mode {code}") if code is not None else "Unknown"


class Messages:
    def __init__(self):
        self.position = Series("lat", "lon", "alt_msl_m", "alt_home_m")
        self.secondary = Series(*self.position.fields)
        self.gps: dict[int, Series] = defaultdict(
            lambda: Series(
                *self.position.fields, "speed_mps", "climb_mps", "fix", "satellites", "hdop", "used"
            )
        )
        self.accuracy: dict[int, Series] = defaultdict(
            lambda: Series("hacc_m", "vacc_m", "sacc_mps", "vdop")
        )
        self.batteries: dict[int, Series] = defaultdict(
            lambda: Series("voltage_v", "current_a", "capacity_mah", "energy_wh")
        )
        self.attitude = Series("roll_deg", "pitch_deg", "yaw_deg")
        self.altitude = Series("alt_home_m")
        self.terrain = Series("alt_agl_m")
        self.gps_vertical: dict[int, Series] = defaultdict(
            lambda: Series("valid_vz", "alt_ellipsoid_m")
        )
        self.homes: list[tuple[float, float, float, float | None]] = []
        self.arm: list[tuple[float, bool]] = []
        self.air: list[tuple[float, bool]] = []
        self.plane_status: list[tuple[float, dict]] = []
        self.events: list[dict[str, Any]] = []
        self.parameters: dict[str, list[dict]] = defaultdict(list)
        self.mode_records: dict[float, tuple[int | None, str, dict]] = {}
        self.anchors: dict[int, list[tuple[float, datetime]]] = defaultdict(list)
        self.vehicle: str | None = None
        self.firmware: str | None = None
        self.hardware: str | None = None

    def event(self, time, kind, description, row, severity="info", source="logged"):
        fields = {
            k: v for k, v in row.items() if isinstance(v, (int, str)) or number(row, k) is not None
        }
        self.events.append(
            {
                "time_s": time,
                "type": kind,
                "description": description,
                "severity": severity,
                "source": source,
                "original": fields,
            }
        )

    def consume(self, name: str, row: dict) -> None:
        us = number(row, "TimeUS")
        time = us / 1e6 if us is not None and 0 <= us <= 366 * 86400 * 1e6 else None
        if name == "VER":
            self.version(row)
        elif name == "MSG":
            self.text(time, str(row.get("Message", "")), row)
        elif name == "PARM":
            key, value = row.get("Name"), number(row, "Value")
            if isinstance(key, str) and key and value is not None:
                history = self.parameters[key]
                default = number(row, "Default")
                if (
                    not history
                    or history[-1]["value"] != value
                    or history[-1]["default"] != default
                ):
                    history.append({"time_s": time, "value": value, "default": default})
        elif time is not None:
            self.timed(name, time, row)

    def version(self, row: dict) -> None:
        build = number(row, "BU")
        if build is not None:
            self.vehicle = VEHICLES.get(int(build), self.vehicle)
        version = str(row.get("FWS") or "").strip()
        if version:
            self.firmware = version
        elif number(row, "Maj") is not None:
            self.firmware = ".".join(str(row.get(key, 0)) for key in ("Maj", "Min", "Pat"))
        board = number(row, "APJ")
        if board and self.hardware is None:
            self.hardware = f"APJ board {int(board)}"

    def text(self, time, message: str, row: dict) -> None:
        match = FIRMWARE.search(message)
        if match:
            self.vehicle = VEHICLE_NAMES[match[1].lower()]
            self.firmware = message
        elif match := re.match(
            r"^([A-Za-z][\w.-]+)\s+[0-9A-Fa-f]{8}(?:\s+[0-9A-Fa-f]{8}){1,3}$", message
        ):
            self.hardware = match[1]
        if time is None or not message:
            return
        lower = message.lower()
        kind = next(
            (
                kind
                for needle, kind in (("failsafe", "failsafe"), ("ekf", "EKF"))
                if needle in lower
            ),
            "message",
        )
        severity = (
            "error"
            if "error" in lower or "critical" in lower
            else "warning"
            if kind == "failsafe" or "warning" in lower or "prearm:" in lower
            else "info"
        )
        self.event(
            time,
            kind,
            message,
            row,
            severity,
            "text classification" if kind != "message" or severity != "info" else "logged",
        )

    def timed(self, name, time, row) -> None:
        if name in {"POS", "AHR2", "GPS", "GPS2", "ORGN"}:
            self.spatial(name, time, row)
        elif name in {"GPA", "GPA2"}:
            sensor = instance(row, int(name == "GPA2"))
            ellipsoid = number(row, "AEl")
            if ellipsoid is not None and abs(ellipsoid) >= 100_000:
                ellipsoid = None
            self.gps_vertical[sensor].add(time, number(row, "VV"), ellipsoid)
            self.accuracy[sensor].add(
                time,
                *(
                    number(row, key)
                    for key in (
                        "HAcc",
                        "VAcc",
                        "SAcc",
                        "VDop",
                    )
                ),
            )
        elif name in {"BAT", "CURR"}:
            self.batteries[instance(row, 0)].add(
                time,
                number(row, "Volt"),
                number(row, "Curr"),
                number(row, "CurrTot"),
                number(row, "EnrgTot"),
            )
        elif name == "ATT":
            self.attitude.add(time, *(number(row, key) for key in ("Roll", "Pitch", "Yaw")))
        elif name == "CTUN" and (height := number(row, "Alt")) is not None:
            if self.vehicle == "Copter":
                self.altitude.add(time, height)
        elif name == "STAT" and "isFlying" in row:
            self.plane_status.append((time, row))
        elif name == "TERR":
            self.terrain.add(time, number(row, "CHeight") if number(row, "Status") == 2 else None)
        elif name == "MODE":
            code = number(row, "ModeNum", "Mode")
            label = row.get("Mode")
            self.mode_records[time] = (
                int(code) if code is not None else None,
                label if isinstance(label, str) else "",
                row,
            )
        elif name == "ARM":
            armed = number(row, "ArmState")
            if armed in (0, 1):
                self.arm.append((time, bool(armed)))
                self.event(time, "arming", "Armed" if armed else "Disarmed", row)
        elif name == "ERR":
            subsystem, code = number(row, "Subsys"), number(row, "ECode")
            label = ERRORS.get(
                int(subsystem) if subsystem is not None else -1, f"Subsystem {subsystem}"
            )
            kind = "failsafe" if "failsafe" in label else "error"
            self.event(
                time,
                kind,
                f"{label} · {'cleared' if code == 0 else f'code {code}'}",
                row,
                "info" if code == 0 else "error",
            )
        elif name == "EV":
            code = number(row, "Id")
            kind = "event"
            if code in (10, 11):
                self.arm.append((time, code == 10))
                kind = "arming"
            if code in (18, 28):
                self.air.append((time, code == 28))
                kind = "landing" if code == 18 else "take-off"
            self.event(
                time,
                kind,
                EVENTS.get(int(code) if code is not None else -1, f"Event {code}"),
                row,
                "warning" if code in (19, 34) else "info",
            )

    def spatial(self, name, time, row) -> None:
        lat, lon = coordinates(row)
        msl = number(row, "Alt")
        if name == "POS":
            self.position.add(time, lat, lon, msl, number(row, "RelHomeAlt"))
        elif name == "AHR2":
            self.secondary.add(time, lat, lon, msl, None)
        elif name == "ORGN":
            if number(row, "Type") == 1 and lat is not None and lon is not None:
                self.homes.append((time, lat, lon, msl))
        else:
            sensor = instance(row, int(name == "GPS2"))
            fix = number(row, "Status")
            current_fix = fix if fix is not None and fix in range(9) else None
            speed = number(row, "Spd")
            vz = number(row, "VZ")
            valid = current_fix is not None and current_fix >= 3
            position_valid = current_fix is not None and current_fix >= 2
            self.gps[sensor].add(
                time,
                lat if position_valid else None,
                lon if position_valid else None,
                msl if valid else None,
                None,
                speed if position_valid and speed is not None and speed >= 0 else None,
                -vz if valid and vz is not None else None,
                current_fix,
                number(row, "NSats"),
                number(row, "HDop", "HDp"),
                number(row, "U"),
            )
            week, milliseconds = number(row, "GWk", "Week"), number(row, "GMS", "GPSTime")
            anchors = self.anchors[sensor]
            if valid and week is not None and milliseconds is not None and len(anchors) < 64:
                utc = gps_utc(week, milliseconds)
                if utc is not None and (not anchors or time - anchors[-1][0] >= 1):
                    anchors.append((time, utc))
