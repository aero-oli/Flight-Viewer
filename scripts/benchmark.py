"""Measure one local log in a fresh Python process."""

import argparse
import json
import sys
import time
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from flight_viewer.analysis import analyze  # noqa: E402


def main():
    parser = argparse.ArgumentParser()
    parser.add_argument("filename", type=Path)
    args = parser.parse_args()
    started = time.perf_counter()
    result = analyze(args.filename)
    elapsed = time.perf_counter() - started
    memory = None
    if sys.platform != "win32":
        import resource

        peak = resource.getrusage(resource.RUSAGE_SELF).ru_maxrss
        memory = peak / (1048576 if sys.platform == "darwin" else 1024)
    print(
        json.dumps(
            {
                "size_mib": round(args.filename.stat().st_size / 1048576, 2),
                "seconds": round(elapsed, 3),
                "peak_rss_mib": round(memory, 1) if memory else None,
                "packets": result.payload["metadata"]["records"],
            }
        )
    )


if __name__ == "__main__":
    main()
