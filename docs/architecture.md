# Architecture and interpretation

## Implementation decisions

The desktop stack follows the proposed design. pywebview uses platform-native WebKit or WebView2, avoiding shipping a second browser. Cesium manages geographic projection, imagery and 3D terrain on one surface. An equirectangular Canvas 2D plan remains available when the embedded browser lacks WebGL. ECharts manages a single detail chart created on demand. TypeScript and Vite handle the rest of the interface without a UI framework.

ArduPilot’s [UAV LogViewer](https://ardupilot.org/dev/docs/common-uavlogviewer.html) and [MAVExplorer](https://ardupilot.org/dev/docs/using-mavexplorer-for-log-analysis.html) demonstrate schema-driven log exploration. This project reuses pymavlink’s DataFlash field decoder and mode tables. It performs its own packet framing because the general-purpose reader builds a message index and may scan ahead for clock synchronisation. This viewer needs cancellable progress and avoids an index of every high-rate record. There is no database or external backend.

## Runtime boundaries

- `dataflash.py` validates format definitions, discovers packet counts, fields and FMTU metadata, and decodes selected record types. It reads the source file in read-only mode. Unknown bytes are counted and skipped in a bounded scan.
- `interpret.py`, `timebase.py` and `segments.py` interpret firmware, instances, timestamps, events, battery counters and flight windows.
- `analysis.py`, `statistics.py`, `series.py` and `geography.py` derive statistics from full numeric series, then sample the data sent to the UI. Bucket boundaries, extrema, event anchors, validity changes and trajectory breaks survive sampling. Inputs with very frequent discontinuities or events can exceed nominal visual budgets to preserve that information.
- `jobs.py` serialises analysis onto a background worker. A newer request supersedes an older one and a cancelled job cannot replace the current result. A one-result process-memory cache compares path, filesystem identity, size, modification time and change time. It stores no flight data across restarts.
- `desktop.py` exposes native pickers, status, results, settings and export. The JavaScript bridge accepts no arbitrary input paths. The native drag handler supplies the local file path. Export retains a snapshot of the currently selected log and replaces the destination only after a complete write.
- `local_assets.py` serves packaged static assets on a random loopback port. Its content security policy restricts browser requests to the application origin. Local tiles have an unguessable per-process prefix and a directory allowlist. Optional online imagery uses a single fixed upstream with explicit consent and disabled redirects. Externally linked assets in telemetry, terrain metadata and reports are never fetched by the application.
- `frontend/src` owns map, chart and view rendering around one playback clock. No library is loaded from a CDN. Preferences are stored by the desktop; maps reload on explicit selection.
- `exports.py` handles KML, GeoJSON, CSV, JSON and escaped standalone HTML. Flight data never passes through a server endpoint during normal operation.

## Sources and calculation rules

Core field definitions and units come from the [Copter logging reference](https://ardupilot.org/copter/docs/logmessages.html), [Plane logging reference](https://ardupilot.org/plane/docs/logmessages.html), [ArduPilot GPS source](https://github.com/ArduPilot/ardupilot/blob/master/libraries/AP_GPS/LogStructure.h), and [position definitions](https://github.com/ArduPilot/ardupilot/blob/master/libraries/AP_AHRS/LogStructure.h). GPS leap seconds follow the [IERS leap second table](https://hpiers.obspm.fr/iers/bul/bulc/Leap_Second.dat).

| Signal | Method and availability |
| --- | --- |
| Time | Valid onboard TimeUS or legacy TimeMS establishes elapsed time. Valid GNSS fixes with a full GPS week and time-of-week anchor UTC using historical leap seconds. Conflicting anchors are reported. Truncated ten-bit week values and the unrepresentable UTC leap second are ignored. File modification time is unused. |
| Armed / airborne | ARM and legacy EV 10/11 identify arming. EV 28/18 identify airborne and landing where the firmware supplies them. Plane uses the recorded `STAT.isFlying` estimate when those events are absent. A Copter log can use sustained CTUN relative altitude as an explicitly labelled inference within an armed interval. Incomplete ends are reported as bounds. A single armed session can contain multiple flights. Modes alone do not prove flight. |
| Distance / speed | Haversine distance integrates contiguous horizontal edges of the best available position stream. Invalid coordinates, five-second gaps, isolated spikes and jumps break edges. Maximum distance from home uses logged AHRS home, including changes. Ground speed favours the selected receiver and falls back to position-derived speed. Time-weighted averages omit gaps and invalid pairs. |
| Altitude | POS Alt and GPS Alt are treated as MSL. RelHomeAlt is relative to AHRS home. Logged home MSL permits a fallback calculation for relative altitude. Healthy TERR CHeight is recorded separately as AGL. Relative origin, AGL and MSL are distinct. The 3D aircraft height is WGS84 ellipsoid height from EGM96 unless the receiver reports an ellipsoid height directly. EGM96 is an approximation if the receiver uses another vertical datum. |
| GNSS | Each discovered receiver gets its own track and quality series. Firmware use flags take precedence in selecting the primary receiver. Fix-time percentages use airborne time where available and selected time otherwise. Coverage can fall short of 100% when samples are absent. RTK float and fixed mean an observed state in the interval. |
| Battery | Each BAT instance retains voltage, current and firmware counters. Capacity and energy add nonnegative changes between available counter samples, treating decreases as resets. No Wh is invented for older firmware that omits it. |
| Events and parameters | Structured evidence retains the original fields. Some MSG severities are inferred from the text and are identified as such. Parameter history lists distinct logged values and defaults. |
| Exports | GeoJSON follows RFC 7946 longitude/latitude and optional ellipsoid metres. KML absolute altitudes use MSL and timed tracks when possible. CSV columns name units and include elapsed and UTC time. JSON and HTML report scope and distinguish missing fields. |

DataFlash has no per-packet integrity checksum. A well-formed damaged payload can pass validation. Treat diagnosed corruption or sparse data as a reason to inspect the original before relying on a statistic. This is an offline analysis utility.

## Observed development benchmarks

Single-process measurements on Apple Silicon macOS for the initial release. The
public [ArduPilot AutoTest](https://autotest.ardupilot.org/) files are simulator
output. The larger synthetic test is dominated by ignored high-rate IMU packets.

| Input | Size | Packets | Analysis time | Peak process RSS |
| --- | ---: | ---: | ---: | ---: |
| ArduCopter Landing | 2.16 MiB | 54,134 | 0.123 s | 56.5 MiB |
| ArduPlane AutoLandMode | 4.72 MiB | 116,688 | 0.174 s | 57.3 MiB |
| Synthetic IMU stress log | 116.87 MiB | 3,501,289 | 2.401 s | 44.8 MiB |

A cold native macOS launch through rendering a synthetic Unicode-path flight
took 2.46 seconds. Measurements vary with hardware, WebView startup and the
proportion of retained telemetry.

## Reproduce a benchmark

Run `uv run python scripts/benchmark.py path/to/flight.BIN`. It reports parser wall time, number of packets, file size and peak process resident memory on macOS/Linux. Native Windows smoke diagnostics report package startup through the first opened log. The browser tests exercise the production JS/CSS build against a real synthetic BIN parsed by Python.
