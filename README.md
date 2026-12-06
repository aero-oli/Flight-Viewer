# ArduPilot Flight Viewer

Flight Viewer opens ArduPilot DataFlash `.BIN` logs in a focused desktop workspace. The map, timeline, graphs and event list share one playback position. Analysis runs on your computer and starts with offline mapping.

## Install on Windows 11

1. Download the x64 installer from [GitHub Releases](https://github.com/aero-oli/Flight-Viewer/releases). A passing [Windows package workflow](https://github.com/aero-oli/Flight-Viewer/actions/workflows/windows.yml) also provides the installer, portable ZIP and SHA-256 checksums in its artifacts.
2. Run the installer as your usual Windows user. Windows may show a SmartScreen warning because the distribution is unsigned. Compare the download with the published checksum before choosing whether to open it. Microsoft Edge WebView2 Evergreen Runtime is ordinarily included with Windows 11. If setup reports it missing, install the [Microsoft standalone runtime](https://developer.microsoft.com/microsoft-edge/webview2/) first.
3. Right-click a `.BIN` file in Explorer, select **Show more options**, then **Analyse ArduPilot Flight**. The installer adds this command for the current user and leaves the default `.BIN` association in place. Uninstall through **Settings → Apps → Installed apps**.

To use the portable version, extract the whole ZIP and run `FlightViewer.exe`. The portable distribution can also be passed a file path in double quotes. Explorer integration is installed by setup.

```powershell
Get-FileHash .\FlightViewer-0.1.0-windows-x64-setup.exe -Algorithm SHA256
& ".\FlightViewer\FlightViewer.exe" "C:\Flight logs\Flight 航路.BIN"
```

## Analyse a log

- Drop a BIN into the window, use **Open log**, or press **Ctrl+O** on Windows or **⌘O** on macOS. The same window can open another log. Cancel stops the active analysis.
- Select **Complete log**, a detected flight, or an armed session. The inspector distinguishes log, armed and airborne durations and reports missing data as a dash.
- Switch between 2D and 3D. Use **Fit flight** or **F** to reset the camera. In 3D, drag to pan, use the wheel to zoom, and use middle drag or Ctrl-drag to tilt or rotate. Use **Layers** for raw GNSS positions, ground projection, directions and event markers.
- Scrub the timeline, click an event or graph, or press **Space** to play or pause. **←** and **→** step one second and **Shift** extends the step to ten seconds. The timestamp beside elapsed time is UTC when the log contains consistent GNSS time.
- Use **Graphs**, **Events**, **Parameters** and **Messages** for progressively more detail. Within graphs, scroll to zoom and drag the range bar to pan. **Export** saves the selected interval as KML, GeoJSON, CSV, JSON or standalone HTML.

The map favours the estimated `POS` trajectory, then `AHR2` or usable GNSS positions. Raw GNSS can be overlaid. Recorded MSL and relative-to-home heights remain distinct. The 3D renderer converts MSL to approximate WGS84 ellipsoid height with the bundled EGM96 geoid. An unavailable height is drawn at the reference surface for positioning and remains unavailable in the inspector and exports. The [analysis notes](docs/architecture.md) explain the reference and limitations.

## Develop on macOS or Windows

Install [uv](https://docs.astral.sh/uv/getting-started/installation/), [Node.js 22 LTS](https://nodejs.org/) and Git. On Windows, install WebView2 if it is absent. On macOS, pywebview uses the system WebKit. Run these commands from the checkout in Terminal or PowerShell:

```text
uv sync --locked
npm --prefix frontend ci
npm --prefix frontend run build
uv run --locked python -m flight_viewer "/path/to/example.BIN"
```

Omit the positional path for the welcome window. Rebuild the frontend after editing it. `--analyse-only` prints the metadata JSON without a window. The independent Python entry point is `flight_viewer.analysis.analyze(path)`. To make a synthetic demo log, run `uv run python -m tests.synthetic example.BIN`. The generated log is ignored by Git.

```text
uv run --locked pytest
uv run --locked ruff check flight_viewer tests scripts packaging/entry.py
uv run --locked ruff format --check flight_viewer tests scripts packaging/entry.py
uv run --locked mypy flight_viewer
npm --prefix frontend run lint
npm --prefix frontend run check
npm --prefix frontend test
```

For browser integration tests, build the frontend first, then run these commands from `frontend`:

```text
npx playwright install chromium
npm run e2e
```

## Build and release

CI runs on native macOS and Windows runners on branch pushes and pull requests. To build outside a release, use **Actions → Windows package and release → Run workflow**. A push to `main` also builds the portable ZIP and installer. The installer and ZIP artifacts are downloadable from passing workflow runs.

For a release, keep the versions in `pyproject.toml`, `flight_viewer/desktop.py`, `frontend/package.json` and the npm lockfile consistent. Push a matching `vX.Y.Z` tag. The tag workflow runs CI, packages the Windows app, tests the portable and installed executables, verifies the registry verb and uninstall, generates checksums, then creates a GitHub Release with the artifacts.

For a local Windows build, install [Inno Setup 6](https://jrsoftware.org/isinfo.php), build the frontend, run `uv run --locked python scripts/build_windows.py`, then compile `packaging\FlightViewer.iss` with `/DAppVersion=X.Y.Z`. Windows is the build host for both executable distributions. See [Windows acceptance](docs/windows-acceptance.md) for the remaining interactive checks.

## Offline maps and privacy

The grid needs no network, token, account, imagery or terrain file. Use **Settings → Local map layers** to configure local imagery or terrain, then select the layer on the map. For tile layouts and attribution, see [Offline maps](docs/offline-maps.md).

Only the optional **Online street imagery** setting enables outgoing application requests, and only when the OpenStreetMap layer is displayed. Current map tile coordinates go to OpenStreetMap. The log, parameters and derived flight records stay local. No flight data is cached on disk. The active process can reuse the most recent unchanged analysis. Configuration folders are:

| Platform | Location |
| --- | --- |
| Windows | `%LOCALAPPDATA%\ArduPilot Flight Viewer` |
| macOS | `~/Library/Application Support/ArduPilot Flight Viewer` |

Close the application before deleting its configuration folder to remove preferences, diagnostics and optional street tile cache. Exports are stored at the locations you choose.

## Troubleshooting

| Symptom | What to check |
| --- | --- |
| Explorer command is missing | Use **Show more options**, or press **Shift+F10**. Confirm you installed using setup under the same Windows account. |
| Setup reports no WebView2 | Install Microsoft’s Evergreen Standalone WebView2 x64 runtime. |
| Route is missing | If the log has no valid estimator or GNSS coordinates, graphs and events can still be available. Inspect **Messages** and the log warnings. |
| Route has breaks | The viewer breaks trajectories at invalid positions, gaps or implausible jumps. It omits these edges from the distance calculation. |
| Timestamp is missing | An unambiguous GPS week and time-of-week are needed. The timeline still works with elapsed time. |
| Only a 2D plan appears | The embedded runtime could not create WebGL. Playback and analysis still work in the 2D plan. |
| Local tiles are blank | Confirm the directory structure, zoom range, file extension and terrain format in the [offline configuration guide](docs/offline-maps.md). |
| Log seems truncated | Wait for the file to finish copying, then reopen it. Valid complete packets recovered from a damaged file can still be inspected. |

See [architecture and interpretation](docs/architecture.md), [Windows acceptance](docs/windows-acceptance.md) and [third-party notices](THIRD_PARTY_NOTICES.md).
