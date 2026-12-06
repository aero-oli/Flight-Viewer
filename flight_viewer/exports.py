"""Local exports with explicit altitude references and segmented trajectories."""

import csv
import json
import os
import tempfile
from datetime import datetime
from html import escape
from pathlib import Path
from xml.etree import ElementTree as ET

import numpy as np

from .analysis import TRACK_FIELDS, Analysis, utc_timestamp
from .series import subset

FORMATS = {"csv": "CSV", "geojson": "GeoJSON", "kml": "KML", "json": "JSON", "html": "HTML"}
KML_NS = "http://www.opengis.net/kml/2.2"
GX_NS = "http://www.google.com/kml/ext/2.2"


def selection(result: Analysis, flight: int) -> dict:
    if flight == -1:
        return result.payload["overview"]
    if 0 <= flight < len(result.payload["flights"]):
        return result.payload["flights"][flight]
    raise ValueError("Select an available flight.")


def original_time(result: Analysis, elapsed: float) -> str | None:
    start = result.payload["metadata"]["start_utc"]
    return utc_timestamp(datetime.fromisoformat(start).timestamp() + elapsed) if start else None


def _points(result: Analysis, window: dict) -> np.ndarray:
    primary = result.payload["metadata"]["primary_track"]
    if primary not in result.tracks:
        return np.empty((0, len(TRACK_FIELDS)))
    return subset(result.tracks[primary], window["start_s"], window["end_s"])


def _segments(points: np.ndarray):
    if len(points):
        yield from np.split(points, np.flatnonzero(np.diff(points[:, 6])) + 1)


def _geojson(result: Analysis, points: np.ndarray) -> str:
    features = []
    for segment in _segments(points):
        has_height = bool(np.isfinite(segment[:, 5]).all())
        coordinates = [
            [row[2], row[1], row[5]] if has_height else [row[2], row[1]] for row in segment
        ]
        features.append(
            {
                "type": "Feature",
                "properties": {
                    "times_utc": [original_time(result, row[0]) for row in segment],
                    "elapsed_s": segment[:, 0].tolist(),
                    "altitude_msl_m": [float(v) if np.isfinite(v) else None for v in segment[:, 3]],
                    "altitude_reference": "WGS84 ellipsoid (EGM96 conversion)"
                    if has_height
                    else None,
                },
                "geometry": {
                    "type": "LineString" if len(segment) > 1 else "Point",
                    "coordinates": coordinates if len(segment) > 1 else coordinates[0],
                },
            }
        )
    return json.dumps({"type": "FeatureCollection", "features": features}, allow_nan=False)


def _kml(result: Analysis, points: np.ndarray, label: str) -> bytes:
    def node(parent, name, value=None):
        item = ET.SubElement(parent, f"{{{KML_NS}}}{name}")
        item.text = value
        return item

    ET.register_namespace("", KML_NS)
    ET.register_namespace("gx", GX_NS)
    root = ET.Element(f"{{{KML_NS}}}kml")
    doc = node(root, "Document")
    node(doc, "name", result.payload["metadata"]["filename"])
    node(
        doc, "description", "Longitude/latitude WGS84; absolute altitudes are recorded MSL metres."
    )
    for i, segment in enumerate(_segments(points), 1):
        for part in np.split(segment, np.flatnonzero(np.diff(np.isfinite(segment[:, 3]))) + 1):
            mark = node(doc, "Placemark")
            node(mark, "name", f"{label} · segment {i}")
            height = np.isfinite(part[:, 3]).all()
            if result.payload["metadata"]["start_utc"] and height and len(part) > 1:
                geom = ET.SubElement(mark, f"{{{GX_NS}}}Track")
                node(geom, "altitudeMode", "absolute")
                for row in part:
                    node(geom, "when", original_time(result, row[0]))
                for row in part:
                    ET.SubElement(geom, f"{{{GX_NS}}}coord").text = f"{row[2]} {row[1]} {row[3]}"
            else:
                geom = node(mark, "LineString" if len(part) > 1 else "Point")
                node(geom, "altitudeMode", "absolute" if height else "clampToGround")
                node(
                    geom,
                    "coordinates",
                    " ".join(f"{r[2]},{r[1]},{r[3]}" if height else f"{r[2]},{r[1]}" for r in part),
                )
                ext = node(mark, "ExtendedData")
                node(
                    ET.SubElement(ext, f"{{{KML_NS}}}Data", {"name": "elapsed_s"}),
                    "value",
                    ",".join(str(r[0]) for r in part),
                )
                if result.payload["metadata"]["start_utc"]:
                    node(
                        ET.SubElement(ext, f"{{{KML_NS}}}Data", {"name": "times_utc"}),
                        "value",
                        ",".join(original_time(result, r[0]) or "" for r in part),
                    )
    return ET.tostring(root, encoding="utf-8", xml_declaration=True)


def _csv(stream, result: Analysis, points: np.ndarray, window: dict, chosen: str) -> None:
    writer = csv.writer(stream)
    if chosen == "trajectory":
        series = [(TRACK_FIELDS, points)]
    elif chosen == "all":
        series = [(TRACK_FIELDS, points), *result.series.values()]
    elif chosen in result.series:
        series = [result.series[chosen]]
    else:
        raise ValueError("Choose an available CSV series.")
    if chosen == "all":
        writer.writerow(["time_utc", "elapsed_s", "series", "field", "value"])
        names = ["trajectory", *result.series]
        for key, (fields, rows) in zip(names, series, strict=True):
            for row in subset(rows, window["start_s"], window["end_s"]):
                for field, value in zip(fields[1:], row[1:], strict=True):
                    if np.isfinite(value):
                        writer.writerow([original_time(result, row[0]), row[0], key, field, value])
    else:
        fields, rows = series[0]
        writer.writerow(["time_utc", "elapsed_s", *fields[1:]])
        for row in subset(rows, window["start_s"], window["end_s"]):
            writer.writerow(
                [original_time(result, row[0]), *(float(v) if np.isfinite(v) else "" for v in row)]
            )


def _html(result: Analysis, window: dict) -> str:
    metadata = result.payload["metadata"]
    blocks = []
    for heading, mapping in (("Log", metadata), ("Flight statistics", window)):
        rows = "".join(
            f"<tr><th>{escape(key.replace('_', ' ').capitalize())}</th>"
            f"<td>{escape(json.dumps(value, ensure_ascii=False)) if value is not None else 'Unavailable'}</td></tr>"
            for key, value in mapping.items()
        )
        blocks.append(f"<h2>{heading}</h2><table>{rows}</table>")
    warnings = "".join(f"<li>{escape(msg)}</li>" for msg in result.payload["warnings"])
    events = "".join(
        f"<tr><th>{event['time_s']:.2f} s</th><td>{escape(event['description'])}</td></tr>"
        for event in result.payload["events"]
        if window["start_s"] <= event["time_s"] <= window["end_s"]
    )
    return f"""<!doctype html><html lang="en"><meta charset="utf-8">
<meta name="viewport" content="width=device-width, initial-scale=1">
<title>{escape(metadata["filename"])} | Flight report</title>
<style>body{{font:15px system-ui;margin:3em auto;max-width:72rem;padding:0 1em;color:#152431}}
table{{width:100%;border-collapse:collapse}}td,th{{text-align:left;vertical-align:top;padding:.55em;border-bottom:1px solid #b9c8d2;overflow-wrap:anywhere}}
th{{width:30%}}h2{{margin-top:2em}}</style><h1>{escape(metadata["filename"])}</h1>
<p>{escape(window["label"])} · UTC timestamps · SI units · WGS84 coordinates</p>
<ul>{warnings}</ul>{"".join(blocks)}<h2>Events</h2><table>{events}</table></html>"""


def export(
    result: Analysis, target: Path, kind: str, flight: int = -1, chosen: str = "trajectory"
) -> None:
    if kind not in FORMATS or target.suffix.lower() != "." + kind:
        raise ValueError("Choose a matching export format and filename.")
    window = selection(result, flight)
    points = _points(result, window)
    if kind in {"kml", "geojson"} and not len(points):
        raise ValueError("No trajectory is available in the selected interval.")
    fd, temporary = tempfile.mkstemp(prefix=".flight-viewer-", dir=target.parent)
    try:
        if kind == "kml":
            with os.fdopen(fd, "wb") as stream:
                stream.write(_kml(result, points, window["label"]))
        else:
            with os.fdopen(fd, "w", encoding="utf-8", newline="") as stream:
                if kind == "csv":
                    _csv(stream, result, points, window, chosen)
                elif kind == "geojson":
                    stream.write(_geojson(result, points))
                elif kind == "html":
                    stream.write(_html(result, window))
                else:
                    json.dump(
                        {
                            "metadata": result.payload["metadata"],
                            "selection": window,
                            "warnings": result.payload["warnings"],
                        },
                        stream,
                        indent=2,
                        allow_nan=False,
                    )
        os.replace(temporary, target)
    finally:
        Path(temporary).unlink(missing_ok=True)
