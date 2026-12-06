"""Short-lived, loopback-only asset origin with a fail-closed map network switch."""

import json
import mimetypes
import re
import secrets
import threading
import time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer
from pathlib import Path
from urllib.error import HTTPError, URLError
from urllib.parse import unquote, urlsplit
from urllib.request import HTTPRedirectHandler, Request, build_opener

# pywebview constructs native bridge stubs with Function. Script files stay same-origin.
POLICY = (
    "default-src 'none'; script-src 'self' 'unsafe-eval'; style-src 'self' 'unsafe-inline'; "
    "img-src 'self' data: blob:; connect-src 'self'; worker-src 'self' blob:; "
    "font-src 'self'; media-src 'none'; object-src 'none'; frame-src 'none'; "
    "frame-ancestors 'none'; base-uri 'none'; form-action 'none'"
)
LAYERS = {"street", "satellite", "terrain"}
REMOTE_MAX = 1024 * 1024
TILE_FALLBACK_AGE = 7 * 86400
TILE_CACHE_LIMIT = 1600


class NoRedirects(HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        return None


class Settings:
    def __init__(self, path: Path):
        self.path = path
        self.lock = threading.RLock()
        self.values: dict[str, str | bool] = {}
        try:
            data = json.loads(path.read_text(encoding="utf-8"))
            if isinstance(data, dict):
                self.values = {
                    key: value
                    for key, value in data.items()
                    if (key == "online" and isinstance(value, bool))
                    or (
                        key
                        in LAYERS
                        | {
                            "theme",
                            "speed",
                            "rail",
                            "street_credit",
                            "satellite_credit",
                            "terrain_credit",
                        }
                        and isinstance(value, str)
                    )
                }
        except (OSError, ValueError):
            pass

    def set(self, key: str, value: str | bool) -> None:
        with self.lock:
            values = {**self.values, key: value}
            self.path.parent.mkdir(parents=True, exist_ok=True)
            temporary = self.path.with_suffix(".in-progress")
            temporary.write_text(json.dumps(values, indent=2), encoding="utf-8")
            temporary.replace(self.path)
            self.values = values

    def get(self, key: str) -> str | bool:
        with self.lock:
            return self.values.get(key, False)


def asset_path(root: Path, relative: str) -> Path | None:
    requested = (root / relative).resolve()
    if not requested.is_relative_to(root.resolve()) or not requested.is_file():
        return None
    return requested


def maps_server(assets: Path, settings: Settings, version: str, *, port: int = 0):
    token = secrets.token_urlsafe(18)
    opener = build_opener(NoRedirects())
    cache_root = settings.path.parent / "street-tiles"
    cache_lock = threading.Lock()
    cache_writes = 0

    def read_tile(path: Path) -> tuple[bytes, int] | None:
        try:
            with path.open("rb") as stream:
                remaining = int(float(stream.readline(24)) - time.time())
                if remaining > 0:
                    return stream.read(REMOTE_MAX + 1), remaining
        except (OSError, ValueError, OverflowError):
            pass
        return None

    def cache_tile(path: Path, data: bytes, age: int) -> None:
        nonlocal cache_writes
        if age <= 0:
            return
        try:
            with cache_lock:
                cache_root.mkdir(exist_ok=True, parents=True)
                temporary = path.with_name(path.name + "." + token + ".in-progress")
                temporary.write_bytes(f"{time.time() + age:.3f}\n".encode() + data)
                temporary.replace(path)
                cache_writes += 1
                if cache_writes % 64 == 1:
                    entries = sorted(
                        cache_root.glob("*.tile"), key=lambda item: item.stat().st_mtime
                    )
                    for item in entries[:-TILE_CACHE_LIMIT]:
                        item.unlink(missing_ok=True)
        except OSError:
            pass

    class Handler(BaseHTTPRequestHandler):
        def log_message(self, *_args):
            pass

        def end_headers(self):
            self.send_header("Content-Security-Policy", POLICY)
            self.send_header("X-Content-Type-Options", "nosniff")
            self.send_header("Referrer-Policy", "no-referrer")
            self.send_header("Cross-Origin-Resource-Policy", "same-origin")
            super().end_headers()

        def do_GET(self):
            host = f"127.0.0.1:{server.server_port}"
            if self.headers.get("Host") != host or self.headers.get("Sec-Fetch-Site") not in (
                None,
                "none",
                "same-origin",
            ):
                self.send_error(403)
                return
            relative = unquote(urlsplit(self.path).path).lstrip("/")
            if relative.startswith("tiles/"):
                pieces = relative.split("/", 3)
                if len(pieces) != 4 or pieces[1] != token:
                    self.send_error(404)
                    return
                key, tile = pieces[2], pieces[3]
                if key == "online":
                    self.online(tile)
                    return
                root = settings.get(key) if key in LAYERS else None
                allowed = re.fullmatch(r"\d+/\d+/\d+\.(?:png|jpg|jpeg|webp)", tile)
                if key == "terrain":
                    allowed = re.fullmatch(r"layer\.json|\d+/\d+/\d+\.terrain", tile)
                path = (
                    asset_path(Path(root), tile)
                    if isinstance(root, str) and root and allowed
                    else None
                )
                self.local(path, key)
            else:
                self.local(asset_path(assets, relative or "index.html"), "")

        def local(self, path, layer):
            if path is None:
                self.send_error(404)
                return
            try:
                data = path.read_bytes()
            except OSError:
                self.send_error(404)
                return
            encoding = "gzip" if layer == "terrain" and data.startswith(b"\x1f\x8b") else ""
            self.deliver(
                data,
                mimetypes.guess_type(path.name)[0] or "application/octet-stream",
                "no-store" if layer else "private, max-age=3600",
                encoding,
            )

        def online(self, tile):
            # This is the only outbound application request path. No arbitrary URLs or redirects.
            if settings.get("online") is not True:
                self.send_error(403)
                return
            match = re.fullmatch(r"(\d{1,2})/(\d{1,6})/(\d{1,6})\.png", tile)
            if not match:
                self.send_error(404)
                return
            z, x, y = map(int, match.groups())
            if not 0 <= z <= 19 or not (0 <= x < 2**z and 0 <= y < 2**z):
                self.send_error(404)
                return
            path = cache_root / f"{z}-{x}-{y}.tile"
            cached = read_tile(path)
            if cached is not None:
                data, age = cached
                self.deliver(data, "image/png", f"private, max-age={age}")
                return
            request = Request(
                f"https://tile.openstreetmap.org/{z}/{x}/{y}.png",
                headers={
                    "User-Agent": f"ArduPilotFlightViewer/{version} (+https://github.com/aero-oli/Flight-Viewer)",
                },
            )
            try:
                with opener.open(request, timeout=6) as response:
                    data = response.read(REMOTE_MAX + 1)
                    cache = response.headers.get("Cache-Control", "")
                    upstream_age = int(response.headers.get("Age", "0"))
                max_age = re.search(r"(?:^|,)\s*max-age=(\d+)", cache, flags=re.I)
                ttl = (int(max_age[1]) if max_age else TILE_FALLBACK_AGE) - upstream_age
                if re.search(r"(?:^|,)\s*no-(?:store|cache)(?:,|$)", cache, flags=re.I):
                    ttl = 0
                if len(data) > REMOTE_MAX or not data.startswith(b"\x89PNG\r\n\x1a\n"):
                    raise ValueError("Invalid tile")
                if settings.get("online") is not True:
                    self.send_error(403)
                    return
            except (HTTPError, URLError, OSError, ValueError):
                self.send_error(502, "Street imagery unavailable")
                return
            cache_tile(path, data, ttl)
            self.deliver(data, "image/png", f"private, max-age={ttl}" if ttl > 0 else "no-store")

        def deliver(self, data, media, cache, encoding=""):
            self.send_response(200)
            self.send_header("Content-Type", media)
            self.send_header("Content-Length", str(len(data)))
            self.send_header("Cache-Control", cache)
            if encoding:
                self.send_header("Content-Encoding", encoding)
            self.end_headers()
            try:
                self.wfile.write(data)
            except (BrokenPipeError, ConnectionResetError):
                pass

    server = ThreadingHTTPServer(("127.0.0.1", port), Handler)
    server.daemon_threads = True
    return server, f"http://127.0.0.1:{server.server_port}/", f"/tiles/{token}"
