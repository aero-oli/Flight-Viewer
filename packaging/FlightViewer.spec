# PyInstaller onedir layout. Keep pymavlink as replaceable Python source (LGPL).
from pathlib import Path
from importlib.util import find_spec

root = Path(SPECPATH).parent
pymavlink = Path(find_spec("pymavlink").origin).parent
datas = [
    (str(root / "frontend" / "dist"), "frontend/dist"),
    (str(root / "flight_viewer" / "data"), "flight_viewer/data"),
]
for source in pymavlink.rglob("*"):
    if source.is_file() and source.suffix in {".py", ".xml", ".xsd"} and "__pycache__" not in source.parts:
        datas.append((str(source), str(Path("pymavlink") / source.relative_to(pymavlink).parent)))
for notice in pymavlink.parent.glob("pymavlink-*.dist-info/licenses/*"):
    if notice.is_file():
        datas.append((str(notice), "licenses/pymavlink"))
for package in ("numpy", "pywebview", "pythonnet", "clr_loader", "proxy_tools", "bottle",
                "fastcrc", "lxml", "certifi"):
    for info in pymavlink.parent.glob(package + "-*.dist-info"):
        for notice in info.rglob("*"):
            if notice.is_file() and any(word in notice.name.upper() for word in ("LICENSE", "COPYING", "NOTICE")):
                datas.append((str(notice), str(Path("licenses") / package / notice.relative_to(info).parent)))

a = Analysis(
    [str(root / "packaging" / "entry.py")], pathex=[str(root)],
    binaries=[], datas=datas, hiddenimports=["webview.platforms.winforms",
    "webview.platforms.edgechromium", "fastcrc", "lxml.etree", "clr"],
    excludes=["pymavlink", "tkinter", "PyQt5", "PyQt6", "PySide2", "PySide6"],
)
pyz = PYZ(a.pure)
exe = EXE(
    pyz, a.scripts, [], exclude_binaries=True, name="FlightViewer", console=False,
    icon=str(root / "packaging" / "flight-viewer.ico"), upx=False,
    version=str(root / "build" / "windows-version.txt"),
)
coll = COLLECT(exe, a.binaries, a.datas, name="FlightViewer", upx=False)
