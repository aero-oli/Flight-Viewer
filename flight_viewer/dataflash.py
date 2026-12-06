"""Framing and recovery for a single read-only pass over a binary DataFlash log."""

import os
import re
import struct
from collections import Counter, defaultdict
from collections.abc import Callable, Iterator
from pathlib import Path
from typing import Any, BinaryIO

from pymavlink.DFReader import FORMAT_TO_STRUCT, DFFormat, DFMessage

SYNC = b"\xa3\x95"
FMT = struct.Struct("<BB4s16s64s")
PROBE_BYTES = 8 * 1024 * 1024
CHUNK = 1024 * 1024
MAX_PACKET = 255
MAX_TIME_US = 366 * 86400 * 1_000_000
INTEREST = {
    "POS",
    "AHR2",
    "GPS",
    "GPS2",
    "GPA",
    "GPA2",
    "BAT",
    "CURR",
    "ATT",
    "ORGN",
    "PARM",
    "ARM",
    "EV",
    "MODE",
    "MSG",
    "ERR",
    "VER",
    "CTUN",
    "TERR",
    "STAT",
    "FMTU",
    "UNIT",
    "MULT",
}


class LogError(ValueError):
    pass


class Cancelled(Exception):
    pass


def _string(value: bytes) -> str:
    return value.split(b"\0", 1)[0].decode("ascii")


class DataFlash:
    def __init__(self, path: Path):
        self.path = path
        self.size = 0
        self.corrupt_bytes = 0
        self.truncated = False
        self.malformed = 0
        self.counts: Counter[str] = Counter()
        self.fields: dict[str, set[str]] = defaultdict(set)
        self.unit_codes: dict[int, str] = {}
        self.unit_ids: dict[int, str] = {}
        self.multi_ids: dict[int, str] = {}
        self.multipliers: dict[int, float] = {}
        self.formats: dict[int, DFFormat] = {}
        self.first_us: int | None = None
        self.last_us: int | None = None

    def records(
        self, progress: Callable[[float], None], cancelled: Callable[[], bool]
    ) -> Iterator[tuple[str, dict[str, Any]]]:
        if self.path.suffix.lower() != ".bin":
            raise LogError("Choose an ArduPilot DataFlash .BIN file.")
        if not self.path.is_file():
            raise LogError("The selected log is unavailable or is not a regular file.")
        with self.path.open("rb") as stream:
            self.size = os.fstat(stream.fileno()).st_size
            if self.size < FMT.size + 3:
                raise LogError("The file is too short to contain a DataFlash format definition.")
            yield from self._scan(stream, progress, cancelled)
        if not self.formats:
            raise LogError("No valid DataFlash format definitions were found in the file.")
        if not sum(self.counts.values()):
            raise LogError(
                "Format definitions were found, but no complete DataFlash messages remain."
            )

    def _scan(self, stream: BinaryIO, progress: Callable, cancelled: Callable) -> Iterator:
        formats: dict[int, tuple[DFFormat, struct.Struct, struct.Struct | None, int, str]] = {}
        data = b""
        eof = False
        base = offset = next_update = 0
        while True:
            if len(data) - offset < MAX_PACKET and not eof:
                base += offset
                data = data[offset:]
                offset = 0
                count = min(CHUNK, self.size - base - len(data))
                block = stream.read(count)
                eof = not block or len(block) < count or base + len(data) + len(block) >= self.size
                data += block
            size = len(data)
            if offset + 3 > size:
                break
            position = base + offset
            if position >= next_update:
                if cancelled():
                    raise Cancelled
                progress(0.86 * position / self.size)
                next_update = position + 256 * 1024
            if not formats and position >= PROBE_BYTES:
                break
            if data[offset : offset + 2] != SYNC:
                stop = min(offset + 256 * 1024, size)
                found = data.find(SYNC, offset, stop)
                next_offset = max(offset + 1, stop - 1) if found < 0 else found
                self.corrupt_bytes += next_offset - offset
                offset = next_offset
                continue
            record_id = data[offset + 2]
            if record_id == 128:
                if offset + 3 + FMT.size > size:
                    self.truncated = True
                    break
                try:
                    key, length, name, encoding, labels = FMT.unpack_from(data, offset + 3)
                    fmt_name, encoding_text, cols = map(_string, (name, encoding, labels))
                    if not re.fullmatch(r"[A-Za-z0-9_]{1,4}", fmt_name):
                        raise ValueError
                    if not encoding_text or any(
                        code not in FORMAT_TO_STRUCT for code in encoding_text
                    ):
                        raise ValueError
                    fmt = DFFormat(key, fmt_name, length, encoding_text, cols)
                    parser = struct.Struct(fmt.msg_struct)
                    if length != parser.size + 3 or len(fmt.columns) != len(encoding_text):
                        raise ValueError
                    time_key = next((c for c in ("TimeUS", "TimeMS") if c in fmt.colhash), "")
                    time_index = fmt.colhash.get(time_key, -1)
                    timestamp_reader = (
                        struct.Struct("<" + FORMAT_TO_STRUCT[encoding_text[time_index]][0])
                        if time_index >= 0
                        else None
                    )
                    time_offset = (
                        3
                        + struct.calcsize(
                            "<"
                            + "".join(
                                FORMAT_TO_STRUCT[code][0] for code in encoding_text[:time_index]
                            )
                        )
                        if time_index >= 0
                        else 0
                    )
                    formats[key] = fmt, parser, timestamp_reader, time_offset, time_key
                    self.formats[key] = fmt
                    self.fields[fmt_name].update(fmt.columns)
                    offset += 3 + FMT.size
                except (ValueError, KeyError, struct.error):
                    self.malformed += 1
                    offset += 1
                continue
            entry = formats.get(record_id)
            if entry is None:
                self.corrupt_bytes += 1
                offset += 1
                continue
            fmt, parser, timestamp_reader, time_offset, time_key = entry
            if offset + fmt.len > size:
                self.truncated = True
                found = data.find(SYNC, offset + 1)
                if found < 0:
                    break
                self.corrupt_bytes += found - offset
                offset = found
                continue
            payload_offset = offset + 3
            timestamp_offset = offset + time_offset
            offset += fmt.len
            self.counts[fmt.name] += 1
            if timestamp_reader is not None:
                value = timestamp_reader.unpack_from(data, timestamp_offset)[0]
                if isinstance(value, int) and 0 <= value <= MAX_TIME_US:
                    timestamp = value * (1000 if time_key == "TimeMS" else 1)
                    if timestamp <= MAX_TIME_US:
                        self.first_us = (
                            timestamp if self.first_us is None else min(timestamp, self.first_us)
                        )
                        self.last_us = (
                            timestamp if self.last_us is None else max(timestamp, self.last_us)
                        )
            if fmt.name not in INTEREST:
                continue
            record = DFMessage(fmt, parser.unpack_from(data, payload_offset), True, None).to_dict()
            record.pop("mavpackettype", None)
            if fmt.name == "FMTU" and isinstance(record.get("FmtType"), int):
                self.unit_ids[record["FmtType"]] = str(record.get("UnitIds", ""))
                self.multi_ids[record["FmtType"]] = str(record.get("MultIds", ""))
            elif fmt.name == "UNIT" and isinstance(record.get("Id"), int):
                self.unit_codes[record["Id"]] = str(record.get("Label", ""))
            elif fmt.name == "MULT" and isinstance(record.get("Id"), int):
                multiplier = record.get("Mult")
                if isinstance(multiplier, (int, float)) and -1e15 < multiplier < 1e15:
                    self.multipliers[record["Id"]] = multiplier
            else:
                if time_key == "TimeMS" and isinstance(record.get("TimeMS"), int):
                    record["TimeUS"] = record["TimeMS"] * 1000
                yield fmt.name, record
        if offset < size:
            self.truncated = self.truncated or data[offset : min(size, offset + 2)] in (
                SYNC,
                SYNC[:1],
            )
            self.corrupt_bytes += size - offset
        if cancelled():
            raise Cancelled
        progress(0.86)
