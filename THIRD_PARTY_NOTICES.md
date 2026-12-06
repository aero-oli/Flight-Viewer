# Third-party notices

Flight Viewer uses [pymavlink](https://github.com/ArduPilot/pymavlink) (LGPL-3.0-or-later), [NumPy](https://numpy.org/) (BSD-3-Clause), [pywebview](https://pywebview.flowrl.com/) (BSD-3-Clause), [CesiumJS](https://cesium.com/platform/cesiumjs/) (Apache-2.0), [Apache ECharts](https://echarts.apache.org/) (Apache-2.0) and their dependencies. Package license notices are included in the portable and installed distributions. Locked versions and package sources are in `uv.lock` and `frontend/package-lock.json`.

The Windows directory contains the pymavlink Python source under `_internal/pymavlink`. It is kept outside the application's frozen archive so users can inspect and replace that library with a compatible modified version, subject to its licence. PyInstaller uses its bootloader distribution exception.

The US NGA EGM96 grid is public domain. See [grid origin and quantisation](flight_viewer/data/README.md). Optional OpenStreetMap tiles are attributed in the map UI. Users supply attribution for other configured local layers.
