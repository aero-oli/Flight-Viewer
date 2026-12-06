"""Build the Windows application on Windows, with the tagged project version."""

import argparse
import re
import shutil
import subprocess
import sys
import tomllib
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]


def version() -> str:
    project = tomllib.loads((ROOT / "pyproject.toml").read_text(encoding="utf-8"))
    value = project["project"]["version"]
    desktop = (ROOT / "flight_viewer" / "desktop.py").read_text(encoding="utf-8")
    package = (ROOT / "frontend" / "package.json").read_text(encoding="utf-8")
    if f'VERSION = "{value}"' not in desktop or f'"version": "{value}"' not in package:
        raise ValueError("Project, desktop and frontend version numbers differ.")
    if not re.fullmatch(r"\d+\.\d+\.\d+", value):
        raise ValueError("Windows builds require a three-component numeric version.")
    return value


def write_version(value: str) -> None:
    build = ROOT / "build"
    build.mkdir(exist_ok=True)
    number = tuple(map(int, value.split("."))) + (0,)
    (build / "windows-version.txt").write_text(
        f"""VSVersionInfo(
  ffi=FixedFileInfo(filevers={number}, prodvers={number}, mask=0x3f,
    flags=0, OS=0x40004, fileType=1, subtype=0, date=(0,0)),
  kids=[StringFileInfo([StringTable('040904B0', [
    StringStruct('FileDescription', 'ArduPilot Flight Viewer'),
    StringStruct('FileVersion', '{value}'),
    StringStruct('ProductName', 'ArduPilot Flight Viewer'),
    StringStruct('ProductVersion', '{value}'),
    StringStruct('OriginalFilename', 'FlightViewer.exe')
  ])]), VarFileInfo([VarStruct('Translation', [1033,1200])])]
)
""",
        encoding="utf-8",
    )


def verify_bundle() -> None:
    internal = ROOT / "dist" / "FlightViewer" / "_internal"
    base = internal / "frontend" / "dist"
    source = ROOT / "frontend" / "dist" / "cesium"
    for part in ("Workers", "Assets", "ThirdParty", "Widgets"):
        expected = {
            file.relative_to(source) for file in (source / part).rglob("*") if file.is_file()
        }
        if not expected or any(not (base / "cesium" / name).is_file() for name in expected):
            raise RuntimeError(f"Packaged Cesium {part} is incomplete.")
    for path in (
        base / "index.html",
        internal / "flight_viewer" / "data" / "egm96.npz",
        internal / "pymavlink" / "DFReader.py",
    ):
        if not path.is_file():
            raise RuntimeError(f"Packaged runtime file missing: {path.name}")
    if not any(internal.rglob("WebView2Loader.dll")):
        raise RuntimeError("WebView2 native loader missing from bundle.")


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("--version-only", action="store_true")
    parser.add_argument("--tag")
    args = parser.parse_args()
    value = version()
    if args.tag and args.tag != f"v{value}":
        parser.error("The release tag must match the project version.")
    if args.version_only:
        print(value)
        return
    if sys.platform != "win32":
        parser.error("Build the Windows package on a native Windows runner.")
    write_version(value)
    subprocess.run(
        [
            sys.executable,
            "-m",
            "PyInstaller",
            "--clean",
            "--noconfirm",
            "packaging/FlightViewer.spec",
        ],
        cwd=ROOT,
        check=True,
    )
    verify_bundle()
    bundled = ROOT / "dist" / "FlightViewer"
    for name in ("README.md", "THIRD_PARTY_NOTICES.md"):
        shutil.copy2(ROOT / name, bundled / name)
    for name in ("cesium", "echarts", "zrender", "@cesium/engine", "@cesium/widgets"):
        source = ROOT / "frontend" / "node_modules" / name
        target = bundled / "licenses" / name
        target.mkdir(parents=True, exist_ok=True)
        for file in source.iterdir():
            if file.is_file() and file.name.upper().split(".")[0] in {
                "LICENSE",
                "NOTICE",
                "COPYING",
            }:
                shutil.copy2(file, target / file.name)


if __name__ == "__main__":
    main()
