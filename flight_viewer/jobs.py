"""Single worker with latest-request-wins scheduling and an in-memory result cache."""

import threading
import time
from pathlib import Path

from .analysis import Analysis, analyze
from .dataflash import Cancelled


class Jobs:
    def __init__(self):
        self.condition = threading.Condition()
        self.generation = 0
        self.pending: tuple[int, Path] | None = None
        self.state = {
            "id": 0,
            "phase": "idle",
            "fraction": 0.0,
            "name": "",
            "error": "",
            "analysis_s": 0.0,
        }
        self.result: Analysis | None = None
        self.cached: tuple[tuple, Analysis] | None = None
        self.source: Path | None = None
        threading.Thread(target=self._run, daemon=True).start()

    def submit(self, path: str | Path) -> None:
        file = Path(path)
        with self.condition:
            self.generation += 1
            self.pending = self.generation, file
            self.state = {
                "id": self.generation,
                "phase": "loading",
                "fraction": 0.0,
                "name": file.name,
                "error": "",
                "analysis_s": 0.0,
            }
            self.condition.notify()

    def cancel(self) -> None:
        with self.condition:
            if self.state["phase"] == "loading":
                self.generation += 1
                self.pending = None
                self.state.update({"id": self.generation, "phase": "cancelled"})

    def _run(self) -> None:
        while True:
            with self.condition:
                self.condition.wait_for(lambda: self.pending is not None)
                assert self.pending is not None
                job, file = self.pending
                self.pending = None
            start = time.perf_counter()

            def progress(value, job_id=job):
                with self.condition:
                    if job_id == self.generation:
                        self.state["fraction"] = value

            def cancelled(job_id: int = job) -> bool:
                return job_id != self.generation

            try:
                file = file.resolve(strict=True)
                info = file.stat()
                key = (
                    file,
                    info.st_dev,
                    info.st_ino,
                    info.st_size,
                    info.st_mtime_ns,
                    info.st_ctime_ns,
                )
                cached = self.cached
                result = (
                    cached[1]
                    if cached and key == cached[0]
                    else analyze(
                        file,
                        progress,
                        cancelled,
                    )
                )
                after = file.stat()
                if (after.st_size, after.st_mtime_ns, after.st_ctime_ns) != (
                    info.st_size,
                    info.st_mtime_ns,
                    info.st_ctime_ns,
                ):
                    raise ValueError(
                        "The log changed while it was being read. Open it again once copying has finished."
                    )
            except Cancelled:
                continue
            except Exception as exc:
                with self.condition:
                    if job == self.generation:
                        self.state.update(
                            {
                                "phase": "error",
                                "error": str(exc)
                                if isinstance(exc, ValueError)
                                else "The log could not be read.",
                            }
                        )
                continue
            with self.condition:
                if job == self.generation:
                    self.result, self.source, self.cached = result, file, (key, result)
                    self.state.update(
                        {
                            "phase": "ready",
                            "fraction": 1.0,
                            "analysis_s": round(time.perf_counter() - start, 3),
                        }
                    )

    def status(self) -> dict:
        with self.condition:
            return dict(self.state)

    def snapshot(self) -> tuple[Analysis | None, Path | None]:
        with self.condition:
            return self.result, self.source
