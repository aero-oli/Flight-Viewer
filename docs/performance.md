# Windows performance

Measured on Windows 11 x64, build 26300, with Release binaries. Startup measures elapsed time from process launch to the visible window. Parser times exclude process startup. Peak working set is the parser process on each fixture. Files were read from local storage and may have been cached by Windows.

| Check | Previous viewer | Native Quick View |
| --- | ---: | ---: |
| First visible window | 5,383 ms | 111–174 ms in smoke tests. First launch from a freshly extracted ZIP took 588 ms. |
| Public SITL log, 0.084 MiB | 58.5 ms | 0.82 ms |
| Generated log, 100.18 MiB | 2.61 s | 0.086 s |
| Generated log, 500.72 MiB | 11.35 s | 0.440 s |
| Peak parser working set, 500.72 MiB | 42.50 MiB | 9.68 MiB |
| Packaged program payload | 121.77 MiB | 0.99 MiB with the Shell DLL and schema |

The previous startup measurement used its welcome window. The native measurements included opening a generated flight log. The all-users install occupied 5.51 MiB including Inno Setup's uninstaller. The extracted viewer peaked at 73.64 MiB after the window rendered and consumed 0 ms of process CPU during a three-second idle sample.

The unrelated 256 KiB probe averaged 0.10 ms from memory. Recognition and metadata calculation for a small generated flight averaged 0.009 ms from memory. These timings exclude the Shell's stream open and scheduling. The native parser reached approximately 1,162 and 1,139 MiB/s on the large fixtures, which contain flight data and repeated IMU records. Logs dominated by position and GNSS records require more decoding. [Mission Planner SITL fixture](https://github.com/ArduPilot/MissionPlanner/blob/master/MissionPlannerTests/TestData/copter-sitl.bin)

The parser uses sequential buffered reads, packet layout tables, bounded trajectory samples and streaming statistics. The measured sequential pass met the large-file targets on these fixtures, so a memory-mapped implementation was unnecessary. The UI has no idle polling or permanent background process.

To reproduce the native large-file checks:

```powershell
foreach ($size in 100, 500) {
    & build/native/Release/FlightTests.exe --generate "build/bench-$size.BIN" $size
    & build/native/Release/FlightTests.exe --benchmark "build/bench-$size.BIN"
}
```
