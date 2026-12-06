"""Desktop entry point and explicit pywebview bridge."""

import argparse
import json
import logging
import os
import sys
import threading
from pathlib import Path
from typing import Any

from .analysis import Payload, analyze
from .exports import FORMATS, export
from .jobs import Jobs
from .local_assets import LAYERS, Settings, maps_server

APP = "ArduPilot Flight Viewer"
VERSION = "0.1.0"
ROOT = Path(getattr(sys, "_MEIPASS", Path(__file__).resolve().parents[1]))


def config_root() -> Path:
    if sys.platform == "win32":
        return Path(os.environ.get("LOCALAPPDATA", Path.home() / "AppData" / "Local")) / APP
    if sys.platform == "darwin":
        return Path.home() / "Library" / "Application Support" / APP
    return Path(os.environ.get("XDG_CONFIG_HOME", Path.home() / ".config")) / "flight-viewer"


def webview_runtime_present() -> bool:
    if sys.platform != "win32":
        return True
    import winreg

    # Evergreen runtime product ID. Per-user and machine installations both qualify.
    product = r"Software\Microsoft\EdgeUpdate\Clients\{F3017226-FE2A-4295-8BDF-00C3A9A7E4C5}"
    for hive in (winreg.HKEY_CURRENT_USER, winreg.HKEY_LOCAL_MACHINE):
        for view in (winreg.KEY_WOW64_32KEY, winreg.KEY_WOW64_64KEY):
            try:
                with winreg.OpenKey(hive, product, 0, winreg.KEY_READ | view) as key:
                    version = winreg.QueryValueEx(key, "pv")[0]
                    if version and version != "0.0.0.0":
                        return True
            except OSError:
                continue
    return False


class Bridge:
    def __init__(self, jobs: Jobs, settings: Settings, tiles: str, smoke: Path | None):
        self._jobs = jobs
        self._settings = settings
        self._tiles = tiles
        self._smoke = smoke
        self._window: Any = None
        self._drop_handler: Any = None
        self._export_state = {"phase": "idle", "message": ""}
        self._export_lock = threading.Lock()

    def choose(self) -> None:
        from webview import FileDialog

        files = self._window.create_file_dialog(
            FileDialog.OPEN, file_types=("DataFlash logs (*.bin;*.BIN)",)
        )
        if files:
            self._jobs.submit(files[0])

    def status(self) -> dict:
        return self._jobs.status()

    def cancel(self) -> None:
        self._jobs.cancel()

    def data(self, job: int) -> Payload | None:
        with self._jobs.condition:
            result, _ = self._jobs.snapshot()
            state = self._jobs.status()
            if result and state["id"] == job and state["phase"] == "ready":
                return result.payload
        return None

    def preferences(self) -> dict:
        settings = self._settings
        return {
            "version": VERSION,
            "tiles": self._tiles,
            "online": settings.get("online") is True,
            "theme": settings.get("theme") or "dark",
            "speed": settings.get("speed") or "1",
            "rail": settings.get("rail") or "320",
            "maps": {key: bool(settings.get(key)) for key in LAYERS},
            "attributions": {key: settings.get(f"{key}_credit") or "" for key in LAYERS},
        }

    def set_preference(self, key: str, value: str | bool) -> dict:
        allowed = (
            (key == "online" and isinstance(value, bool))
            or (key == "theme" and value in ("light", "dark"))
            or (key == "speed" and value in ("0.25", "0.5", "1", "2", "4", "8"))
            or (
                key == "rail"
                and isinstance(value, str)
                and value.isdecimal()
                and len(value) <= 3
                and 260 <= int(value) <= 520
            )
            or (
                key in {f"{layer}_credit" for layer in LAYERS}
                and isinstance(value, str)
                and len(value) <= 160
            )
        )
        if not allowed:
            raise ValueError("Unknown preference.")
        self._settings.set(key, value)
        return self.preferences()

    def choose_map(self, layer: str) -> dict:
        from webview import FileDialog

        if layer not in LAYERS:
            raise ValueError("Unknown map layer.")
        paths = self._window.create_file_dialog(FileDialog.FOLDER)
        if paths:
            folder = Path(paths[0]).resolve()
            if layer == "terrain" and not (folder / "layer.json").is_file():
                return {"error": "Terrain folder must contain layer.json."}
            self._settings.set(layer, str(folder))
        return self.preferences()

    def clear_map(self, layer: str) -> dict:
        if layer not in LAYERS:
            raise ValueError("Unknown map layer.")
        self._settings.set(layer, "")
        return self.preferences()

    def export_state(self) -> dict:
        with self._export_lock:
            return dict(self._export_state)

    def save(self, kind: str, flight: int, chosen: str) -> None:
        from webview import FileDialog

        if kind not in FORMATS:
            raise ValueError("Unknown export format.")
        result, source = self._jobs.snapshot()
        if result is None or source is None:
            raise ValueError("Open a log before exporting.")
        with self._export_lock:
            if self._export_state["phase"] == "working":
                return
            self._export_state = {"phase": "working", "message": ""}
        try:
            files = self._window.create_file_dialog(
                FileDialog.SAVE,
                save_filename=f"{source.stem}.{kind}",
                file_types=(f"{FORMATS[kind]} (*.{kind})",),
            )
            if not files:
                with self._export_lock:
                    self._export_state = {"phase": "idle", "message": ""}
                return
            target = Path(files[0])
            if target.suffix.lower() != "." + kind:
                target = target.with_name(target.name + "." + kind)
            if target.resolve() == source or (target.exists() and target.samefile(source)):
                raise ValueError("The export cannot overwrite the source log.")
        except (OSError, ValueError) as exc:
            with self._export_lock:
                self._export_state = {"phase": "error", "message": str(exc)}
            return

        def write():
            try:
                export(result, target, kind, flight, chosen)
                update = {"phase": "ready", "message": f"Saved {target.name}"}
            except (OSError, ValueError) as exc:
                update = {"phase": "error", "message": f"Export failed: {exc}"}
            with self._export_lock:
                self._export_state = update

        threading.Thread(target=write, daemon=True).start()

    def report_ready(self, opened: bool, renderer: str) -> None:
        # The native smoke test waits for the rendered frontend and a parsed CLI input.
        if self._smoke and opened and renderer in {"cesium", "plan"}:
            result, _ = self._jobs.snapshot()
            if result:
                metadata = result.payload["metadata"]
                with self._smoke.open("x", encoding="utf-8") as output:
                    json.dump(
                        {
                            "filename": metadata["filename"],
                            "records": metadata["records"],
                            "renderer": renderer,
                        },
                        output,
                    )

    def _attach(self, window) -> None:
        from webview.dom import DOMEventHandler

        self._window = window

        def dropped(event):
            files = event.get("dataTransfer", {}).get("files", [])
            if files and files[0].get("pywebviewFullPath"):
                self._jobs.submit(files[0]["pywebviewFullPath"])

        def attach():
            self._drop_handler = DOMEventHandler(dropped, prevent_default=True)
            window.dom.document.on("drop", self._drop_handler)

        window.events.loaded += attach


def main() -> int:
    parser = argparse.ArgumentParser(prog=APP)
    parser.add_argument("file", nargs="?", help="DataFlash BIN file")
    parser.add_argument("--version", action="version", version=VERSION)
    parser.add_argument(
        "--analyse-only", action="store_true", help="Print metadata JSON without starting a window"
    )
    parser.add_argument("--smoke-result", type=Path, help=argparse.SUPPRESS)
    parser.add_argument("--config-dir", type=Path, help=argparse.SUPPRESS)
    args = parser.parse_args()
    if args.analyse_only:
        if not args.file:
            parser.error("--analyse-only requires a BIN file")
        print(json.dumps(analyze(args.file).payload["metadata"]))
        return 0

    config = args.config_dir or config_root()
    config.mkdir(parents=True, exist_ok=True)
    logging.basicConfig(filename=config / "app.log", level=logging.WARNING, filemode="w")
    if sys.platform == "win32" and not webview_runtime_present():
        import ctypes

        ctypes.windll.user32.MessageBoxW(
            None,
            "Install Microsoft Edge WebView2 Evergreen Runtime and reopen Flight Viewer.",
            APP,
            0x10,
        )
        return 1

    import webview

    assets = ROOT / "frontend" / "dist"
    if not (assets / "index.html").is_file():
        parser.error("Frontend assets are missing. Run npm ci and npm run build in frontend.")
    if sys.platform == "win32":
        flags = "--disable-background-networking --disable-component-update --disable-sync --disable-domain-reliability"
        os.environ["WEBVIEW2_ADDITIONAL_BROWSER_ARGUMENTS"] = flags
    settings = Settings(config / "preferences.json")
    jobs = Jobs()
    server, url, tiles = maps_server(assets, settings, VERSION)
    threading.Thread(target=server.serve_forever, daemon=True).start()
    try:
        webview.settings["OPEN_EXTERNAL_LINKS_IN_BROWSER"] = False
        webview.settings["ALLOW_DOWNLOADS"] = False
        bridge = Bridge(jobs, settings, tiles, args.smoke_result)
        window = webview.create_window(
            APP,
            url,
            js_api=bridge,
            width=1440,
            height=900,
            min_size=(640, 550),
            background_color="#101824",
        )
        assert window is not None
        bridge._attach(window)
        if args.file:
            window.events.shown += lambda: jobs.submit(args.file)
        webview.start(gui="edgechromium" if sys.platform == "win32" else None, private_mode=True)
    finally:
        server.shutdown()
        server.server_close()
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
