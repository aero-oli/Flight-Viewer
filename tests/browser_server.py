"""Serve a compiled frontend and a real analysis payload for browser integration tests."""

import json
import shutil
import tempfile
from pathlib import Path

from flight_viewer.analysis import analyze
from flight_viewer.local_assets import Settings, maps_server
from tests.synthetic import fixture


def main():
    with tempfile.TemporaryDirectory(prefix="flight-viewer-browser-") as directory:
        root = Path(directory)
        web = root / "web"
        shutil.copytree(Path("frontend/dist"), web)
        sample = fixture(root / "Flight space 航路.BIN", corruption=True)
        data = analyze(sample).payload
        (web / "fixture.json").write_text(json.dumps(data, allow_nan=False), encoding="utf-8")
        server, url, _ = maps_server(web, Settings(root / "settings.json"), "test", port=4181)
        print(f"Test origin ready at {url}", flush=True)
        try:
            server.serve_forever()
        finally:
            server.server_close()


if __name__ == "__main__":
    main()
