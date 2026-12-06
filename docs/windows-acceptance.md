# Windows 11 acceptance checklist

Use a clean Windows 11 x64 user account, the installer and portable ZIP from the same passing run, and a synthetic BIN with a name such as `Flight space 航路.BIN`. Keep real logs and exported data out of GitHub and support screenshots.

## Automated by the packaging workflow

- [ ] Verify every required Cesium asset in the packed output and the installed WebView2 runtime on the runner.
- [ ] Start the portable and installed apps with a synthetic BIN containing spaces and Unicode in its path. Wait for a native window to parse and render the log.
- [ ] Install silently as the current user. Verify the exact Explorer title, icon and quoted command, and compare the default BIN association before and after setup.
- [ ] Uninstall and verify the executable and context verb have been removed cleanly.
- [ ] Confirm the workflow uploaded the installer, portable archive, and matching checksums.

## Interactive on a clean Windows 11 desktop

- [ ] Repeat the install as a standard account without developer tooling. Verify the executable and installer signatures are absent as documented. Check that setup identifies a system without WebView2 and succeeds after installing Microsoft's standalone runtime.
- [ ] Right-click a BIN in Explorer and select **Show more options → Analyse ArduPilot Flight**. Verify the icon and name and confirm the selected file opens automatically. Check a Unicode filename under nested folders with spaces, and an unrelated file renamed to BIN.
- [ ] Open a second log via the picker and by dragging it from Explorer. Test cancelling a large load and preserving the previous result. Confirm the original files retain their checksums.
- [ ] Check map pan, zoom, fit and 2D/3D switching at 100%, 150% and 200% display scale. Verify the plotted altitude reference, aircraft heading, event selection, 0.25×/8× playback, graphs, resized panels and light/dark themes.
- [ ] Start offline with Wi-Fi disconnected. Confirm the grid, bundled workers, playback and exported HTML work. Configure local street, satellite and terrain samples, then test online street imagery opt-in and opt-out separately.
- [ ] Open generated KML and GeoJSON in an independent viewer and compare the coordinates and vertical reference. Verify CSV, JSON and HTML contents, using the selected flight and a missing-data log.
- [ ] Uninstall and confirm the Explorer item disappears and the previous default action still opens the same app. Verify the portable ZIP works from a directory with spaces.

GitHub-hosted runner checks the per-user registry and the corresponding installed application command line. The actual Explorer mouse interaction, device DPI behaviour, stock-client SmartScreen UI, local private map packs and organisation firewall policy require the interactive checks above.
