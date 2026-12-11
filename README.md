<img src="docs/flight-viewer-logo.png" alt="Flight Viewer logo" width="96" height="96">

# ArduPilot Flight Viewer

Flight Viewer is a Windows 11 x64 quick-view utility for ArduPilot DataFlash BIN files. It shows a local flight path and a compact summary. The grid view works offline.

## Install or run portable

Download the installer or portable ZIP from [GitHub Releases](https://github.com/aero-oli/Flight-Viewer/releases) or from a passing [Windows build](https://github.com/aero-oli/Flight-Viewer/actions/workflows/windows.yml). Check the file against the SHA-256 checksum published with the build. The binaries are unsigned.

- **Install for me only** adds **View ArduPilot Flight** under **Show more options** in the BIN context menu. It uses your account and requires no elevation.
- **Install for all users** also attempts to install Explorer metadata and flight thumbnails. This option requires administrator consent. Setup preserves existing BIN handlers.
- **Portable** contains one executable. Open it and choose **Open log**, drop a BIN into the window, or pass a quoted file path.

```powershell
.\FlightViewer.exe 'C:\Flight logs\Example.BIN'
```

The installer preserves the default BIN application and icon. Windows associates the context command with the extension, so it can appear on an ordinary BIN. Selecting it on an unrelated BIN exits silently. Use **Settings → Apps → Installed apps** to uninstall. Close Quick View before upgrading or uninstalling. If Windows is still using the Explorer handler during an all-users upgrade, Setup queues the replacement and asks you to restart Windows to finish the upgrade.

## Preview a flight

- In Explorer, use **View → Show → Details pane** and select a flight log. The pane can show a small path on a grid, the logged MAVLink system ID and configured board serial, and other available flight details. In Details layout, use **More…** in the column menu to find the custom columns where Windows offers them.
- Quick View opens with a fitted 2D trajectory. Drag to pan and scroll to zoom. Select **Show 3D** when relative altitude is available. In 3D, right-drag to turn or tilt the view, Shift+right-drag sideways to roll, and Shift+left-drag vertically to move up or down in altitude. Choose **Fit** to restore the default angle and frame the trajectory. Green and red dots mark the start and end. Higher points use a warmer trace colour.
- If the log records several complete flights, the trajectory selector can display one of them. The overview summarises the complete log.
- After opening a log, use **Open in** to open the full log in **Mission Planner**, **MAVExplorer** (included with MAVProxy), or **PlotJuggler**. If Flight Viewer cannot find the installed tool, browse to its executable. **UAV LogViewer** opens in your browser, where you select the BIN file.
- PlotJuggler requires a compatible ArduPilot BIN loader. In PlotJuggler 4, look for **Ardupilot BIN Loader** in **File → Marketplace**. For PlotJuggler 3, see the [ArduPilot DataFlash plugin](https://github.com/ArduPilot/plotjuggler-apbin-plugins).
- Explorer reads up to **256 KiB per request**. It shows supported identity and time fields available in that prefix. Statistics requiring a complete scan appear in Explorer only when the entire intact log fits within the limit. Quick View scans the complete file.
- Explorer thumbnails use up to **8 MiB** of the log and label incomplete paths as partial. Windows can cache those thumbnails as part of its normal Explorer operation.

## Add a map background

Turn on **Online map** in Quick View for Google Hybrid satellite imagery with road and place labels. Quick View requests tiles for the visible area and Windows caches the tile images. The flight log stays on your computer.

Zooming past the highest available tile level enlarges the map and trajectory without adding imagery detail. **Fit** resets the view.

With Explorer integration installed, enable **Online map** for the flight in Quick View once and let the tiles load. Quick View requests a thumbnail refresh. Explorer uses any matching tiles in the Windows cache and falls back to the grid where tiles are missing. Explorer never fetches tiles from the network.

See [data sources and interpretation](docs/architecture.md), [measured performance](docs/performance.md) and the [Windows acceptance checklist](docs/windows-acceptance.md).

## Build on Windows

Install Visual Studio 2022 or its Build Tools with **Desktop development with C++** and the Windows SDK. Install CMake 3.24 or later and Inno Setup 6.

```powershell
cmake -S . -B build/native -G 'Visual Studio 17 2022' -A x64
cmake --build build/native --config Release
ctest --test-dir build/native -C Release --output-on-failure

& (Join-Path ${env:ProgramFiles(x86)} 'Inno Setup 6\ISCC.exe') /DAppVersion=0.2.5 packaging/FlightViewer.iss
pwsh -File scripts/windows_smoke.ps1 -Version 0.2.5
```

Replace the compiler path if Inno Setup was installed elsewhere. The portable executable is at `build/native/Release/FlightViewer.exe`. The installer goes into `artifacts`. The CMake project version is the release version. A pushed matching `vX.Y.Z` tag builds and tests the distribution, then publishes the installer, portable ZIP and SHA-256 checksums.
