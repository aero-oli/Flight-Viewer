"""Generate a DataFlash fixture with invented coordinates and telemetry."""

import argparse
import math
import struct
from pathlib import Path

SYNC = b"\xa3\x95"
FIELDS = {
    "MSG": ("QZ", "TimeUS,Message", "Q64s"),
    "POS": ("QLLfff", "TimeUS,Lat,Lng,Alt,RelHomeAlt,RelOriginAlt", "Qiifff"),
    "GPS": (
        "QBBIHBcLLeffffB",
        "TimeUS,I,Status,GMS,GWk,NSats,HDop,Lat,Lng,Alt,Spd,GCrs,VZ,Yaw,U",
        "QBBIHBhiiiffffB",
    ),
    "GPA": ("QBfffC", "TimeUS,I,HAcc,VAcc,SAcc,VDop", "QBfffH"),
    "ARM": ("QBIBB", "TimeUS,ArmState,ArmChecks,Forced,Method", "QBIBB"),
    "EV": ("QB", "TimeUS,Id", "QB"),
    "MODE": ("QMBB", "TimeUS,Mode,ModeNum,Rsn", "QbBB"),
    "BAT": ("QBffff", "TimeUS,Inst,Volt,Curr,CurrTot,EnrgTot", "QBffff"),
    "ATT": ("Qfff", "TimeUS,Roll,Pitch,Yaw", "Qfff"),
    "ORGN": ("QBLLe", "TimeUS,Type,Lat,Lng,Alt", "QBiii"),
    "PARM": ("QNff", "TimeUS,Name,Value,Default", "Q16sff"),
    "ERR": ("QBB", "TimeUS,Subsys,ECode", "QBB"),
    "IMU": ("Qffffff", "TimeUS,GyrX,GyrY,GyrZ,AccX,AccY,AccZ", "Qffffff"),
}


def definition(index: int, name: str, encoding: str, fields: str, physical: str) -> bytes:
    return (
        SYNC
        + b"\x80"
        + struct.pack(
            "<BB4s16s64s",
            index,
            3 + struct.calcsize("<" + physical),
            name.encode(),
            encoding.encode(),
            fields.encode(),
        )
    )


def packet(name: str, *values) -> bytes:
    index = list(FIELDS).index(name) + 1
    return SYNC + bytes([index]) + struct.pack("<" + FIELDS[name][2], *values)


def fixture(path: Path, *, seconds=180, corruption=False, bulk=0) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    with path.open("wb") as stream:
        for index, (name, (encoding, fields, physical)) in enumerate(FIELDS.items(), 1):
            stream.write(definition(index, name, encoding, fields, physical))
        stream.write(packet("MSG", 0, b"ArduCopter V4.6.0 synthetic"))
        stream.write(packet("MSG", 0, b"SIM-BOARD 00112233 AABBCCDD DDEEFF00"))
        stream.write(packet("PARM", 0, b"LOG_DISARMED", 1, 0))
        stream.write(packet("ORGN", 0, 1, 515000000, -1000000, 8500))
        for i in range(seconds + 1):
            local = i % 90
            angle = 2 * math.pi * max(0, min(1, (local - 8) / 72)) + (i // 90) * 0.38
            envelope = max(0, min(1, (local - 8) / 12, (80 - local) / 17))
            lat = int(515000000 + 18_000 * (math.cos(angle) - 1) * envelope)
            lon = int(-1000000 + 27_000 * math.sin(angle) * envelope)
            height = 36 * envelope + 6 * math.sin(angle) * envelope
            time = i * 1_000_000
            stream.write(packet("POS", time, lat, lon, 85 + height, height, height))
            for sensor in (0, 1):
                fix = 6 if sensor == 0 and 10 <= local <= 74 else 5 if sensor == 0 else 3
                if 39 <= local <= 43 and sensor == 1:
                    fix = 1
                stream.write(
                    packet(
                        "GPS",
                        time,
                        sensor,
                        fix,
                        86400000 + 18000 + i * 1000,
                        2395,
                        17 - sensor * 6,
                        90 + 55 * sensor,
                        lat + sensor * 8,
                        lon,
                        round((85 + height) * 100),
                        8 * envelope,
                        0,
                        (-1.5 if local < 22 else 1 if local > 62 else 0) if envelope else 0,
                        0,
                        int(sensor == 0),
                    )
                )
                stream.write(
                    packet(
                        "BAT",
                        time,
                        sensor,
                        16.8 - 0.012 * i - sensor,
                        11 * envelope + sensor,
                        2 * i,
                        0.036 * i,
                    )
                )
            stream.write(packet("GPA", time, 0, 0.4, 0.6, 0.2, 120))
            stream.write(
                packet(
                    "ATT",
                    time,
                    8 * math.sin(angle),
                    -4 * math.cos(angle),
                    math.degrees(angle) % 360,
                )
            )
            if local in (4, 85):
                stream.write(packet("ARM", time, int(local == 4), 0, 0, 0))
            if local in (8, 80):
                stream.write(packet("EV", time, 28 if local == 8 else 18))
            if local in (4, 23, 64):
                code = {4: 5, 23: 3, 64: 6}[local]
                stream.write(packet("MODE", time, code, code, 1))
            if local == 57:
                stream.write(packet("ERR", time, 5, 1))
            if local == 59:
                stream.write(packet("ERR", time, 5, 0))
            if corruption and i == 35:
                stream.write(b"corrupt block \xa3\x95\xff junk")
        if bulk:
            burst = b"".join(
                packet("IMU", seconds * 1_000_000 + i * 50, 1, 2, 3, 4, 5, 6) for i in range(10_000)
            )
            for _ in range(bulk):
                stream.write(burst)
        if corruption:
            stream.write(packet("POS", (seconds + 1) * 1_000_000, 0, 0, 0, 0, 0)[:13])
    return path


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("filename", type=Path)
    parser.add_argument("--bulk", type=int, default=0)
    args = parser.parse_args()
    fixture(args.filename, bulk=args.bulk)
