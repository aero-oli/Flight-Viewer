# AGENTS.md

- Keep Flight Viewer a Windows-only DataFlash quick-view utility. Its scope is the native Explorer Details pane, a bounded trajectory thumbnail, and the standalone trajectory and overview window. Prefer direct Win32 and Windows SDK APIs with no runtime dependencies.
- Read logs locally and read-only. Bound Shell stream reads, reject unrelated BIN files quietly, preserve BIN associations and icons, and leave other registered handlers alone. Keep installer changes reversible and avoid restarting Explorer during development.
- Reuse shared C++ DataFlash parsing. Check ArduPilot source before changing a field or metric. Preserve units, timestamps, instance identity and altitude references. Omit unavailable values. Calculate statistics independently of trajectory sampling.
- Run the targeted Windows build and checks in the README. Test actual Explorer UI behaviour separately from COM and registry tests. Use generated fixtures or appropriately licensed public test samples. Keep logs, private coordinates and parameters out of Git.
- Check Git status and existing changes before editing. Prefer single-agent work and keep changes within the requested scope.
