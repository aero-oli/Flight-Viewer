# AGENTS.md

- Keep the project a local, read-only DataFlash previewer. The native bridge is for coordinated local file pickers, analysis, settings and exports. Validate any change to that surface and keep offline mode the default.
- Use locked `uv` and npm dependencies. Windows packages must be built and verified on a native Windows runner.
- Use official ArduPilot message definitions and source when adding metrics. Preserve units, reference systems, instance identity, timestamps, uncertainty and missing values in the backend payload, frontend and exports.
- Keep full-resolution statistics independent of visualization sampling. Use generated fixtures or appropriately licensed public samples in tests. Never commit BIN files, flight-derived files or sensitive coordinates and parameters.
- Run the targeted checks described in the README and keep the manual Windows checklist current. Report native, browser and synthetic checks distinctly.
- Scope changes to the request. Check Git status and existing diffs before writing, preserve unrelated work, and prefer single-agent changes.
