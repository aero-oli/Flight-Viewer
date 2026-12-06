# Windows acceptance

Use Windows 11 x64. Confirm the build and run both levels of tests from a clean checkout.

On Windows 11 build 26300, the actual Details pane displayed the generated flight thumbnail, MAVLink system ID 42, configured board serial -123456 and other flight metadata. The ordinary BIN showed its regular icon and file details. The flight context command launched Quick View in Explorer. The Shell checks separately exercised the registered property store and image factory.

## Automated

- CTest checks recognition, corrupt and truncated packets, missing values, dynamic layouts, metric units, GNSS and battery instance separation, and the two native Shell classes. It checks read-only behaviour, bitmap output and stream byte limits.
- Run `pwsh -File scripts/windows_smoke.ps1 -Version 0.2.3` for portable startup, the ordinary-BIN launch path, per-user install and uninstall, and the default BIN association.
- From an elevated PowerShell on a clean test machine, add `-TestMetadata` to exercise the installed handler through the Windows Shell API. In an isolated CI runner add `-TestConflict` to verify that setup preserves a mock third-party handler. An existing real handler is grounds to skip these two test modes.
- Use `-TestLockedUpgrade` with `-TestMetadata` on a disposable test runner to confirm that a locked Explorer DLL queues replacement for the next restart.

## Interactive Explorer

1. Generate a fixture in a test folder with `build/native/Release/FlightTests.exe --generate 'C:\path\Flight sample.BIN'`. Place an unrelated BIN next to it. Install **for all users**.
2. Open the test folder in File Explorer. Use **View → Show → Details pane**. Select the flight sample and inspect the visible pane for the trajectory thumbnail, flight date, vehicle, firmware, MAVLink system ID, configured board serial and available numeric fields. Select the ordinary BIN and check that it has its normal icon and no flight properties. Check the existing default app.
3. Switch to Details layout and use the column-picker **More…** dialog. Add flight date or log duration when offered and check sorting across different files.
4. Right-click the flight BIN and choose **Show more options → View ArduPilot Flight**. Verify that the trajectory and summary appear. Test 2D and 3D, zoom, drag, rotate, fit, resize and close. Check that the process exits. Right-click the ordinary BIN and verify the command exits quietly.
5. On a public or synthetic fixture, enable **Online map**. Check the attribution, route alignment in 2D and 3D, and the cached background in the Explorer Details pane after the map loads. Check that a log without cached tiles still shows a grid thumbnail.
6. Uninstall Flight Viewer. Check that the private context command, both handlers and the schema are gone. A DLL still in use can be removed on the next Windows restart. Preserve other BIN context commands and file associations. Do not forcibly restart Explorer.
