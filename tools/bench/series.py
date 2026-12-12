"""Several benchmark runs in one game start, one right after the other.

    python -I tools/bench/series.py <name> --runs full1+nier_fsr_fullshadows.flag turn1 turn2 full2+nier_fsr_fullshadows.flag

Each run is a label, followed by the flag files present in the plugins folder during that run. The first run starts as
soon as the title screen accepts keys, and the next ones as soon as the title screen is back. Runs always go through the
title screen: it resets the game's story state. Jumping straight to the first act was tried (b4_s56): the player appeared
in another spot and a cutscene started.
The game must not be running; nobody may touch the keyboard, mouse or gamepad. Also used as a module by trial scripts.
"""
from __future__ import annotations

import argparse
import json
import pathlib
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import paths as paths_mod  # noqa: E402

TOOLS = paths_mod.REPO / "tools"
# "Press Any Button" ignores keys for more than 10 s after the title backdrop appears (controller.cpp, WaitTitle).
TITLE_LOCK_S = 15


class GameGone(RuntimeError):
    pass


class Series:
    def __init__(self, name: str, shots: pathlib.Path | None = None):
        self.name = name
        self.shots = shots
        p = paths_mod.load()
        self.plugins = pathlib.Path(p.plugins)
        self.bench = pathlib.Path(p.bench_dir)
        self.log = self.plugins / "nier_fsr.log"
        self.flags: set[str] = set()

    def ctl(self, commands: str) -> None:
        subprocess.run([sys.executable, "-I", str(TOOLS / "gamectl.py"), commands], capture_output=True)

    def session(self, *arguments: str) -> int:
        r = subprocess.run([sys.executable, "-I", str(TOOLS / "bench" / "session.py"), *arguments],
                           capture_output=True, text=True)
        print((r.stdout + r.stderr)[-500:].rstrip(), flush=True)
        return r.returncode

    def check_alive(self) -> None:
        r = subprocess.run(["tasklist", "/FI", "IMAGENAME eq NAMS.exe", "/NH"], capture_output=True, text=True)
        if "NAMS.exe" not in r.stdout:
            raise GameGone("the game is not running any more")

    def log_text(self) -> str:
        return self.log.read_text(encoding="utf-8", errors="replace")

    def log_start(self) -> str:
        """First line of the log: it changes when a new game rewrites the file."""
        try:
            with self.log.open(encoding="utf-8", errors="replace") as f:
                return f.readline()
        except OSError:
            return ""

    def start(self, start_flags: dict[str, str] | None = None) -> None:
        """`start_flags`: flag files (name: content) read by the plugin when the game starts; the caller removes them."""
        previous = self.log_start()
        extra = [word for name, content in (start_flags or {}).items() for word in ("--flag", name, content)]
        if self.session("start", self.name, *extra) != 0:
            raise RuntimeError("start refused")
        (self.bench / "record_states.flag").unlink(missing_ok=True)
        started = time.time()
        while self.log_start() in ("", previous) or "-> title" not in self.log_text():
            time.sleep(1)
            if time.time() - started > 5:
                self.check_alive()
            if time.time() - started > 120:
                raise RuntimeError("the title screen did not appear")
        for _ in range(TITLE_LOCK_S):
            time.sleep(1)
            self.check_alive()
        self.ctl("focus; tap enter; sleep 1500")
        print(f"ready after {time.time() - started:.0f} s", flush=True)

    def set_flags(self, wanted) -> None:
        wanted = set(wanted)
        for flag in wanted:
            if not flag.startswith("nier_fsr_") or not flag.endswith(".flag") or "/" in flag or "\\" in flag:
                raise ValueError(f"not a plugin flag: {flag}")
        for flag in self.flags - wanted:
            (self.plugins / flag).unlink(missing_ok=True)
        for flag in wanted - self.flags:
            (self.plugins / flag).write_text("")
        self.flags = wanted

    def run(self, label: str, flags=(), preset: str = "show", timeout: float = 600) -> dict:
        self.set_flags(flags)
        self.check_alive()
        run_id = f"{self.name}_{label}"
        time.sleep(0.5)  # the previous run frees its slot one frame after its status is written
        (self.bench / "status.json").unlink(missing_ok=True)
        command = {"command": "run", "run_id": run_id, "preset": preset}
        (self.bench / "command.json").write_text(json.dumps(command), encoding="utf-8")
        print(f"{label} sent {time.strftime('%H:%M:%S')}", flush=True)
        began = time.time()
        next_shot = began
        n = 0
        while time.time() - began < timeout:
            time.sleep(0.5)
            try:
                status = json.loads((self.bench / "status.json").read_text(encoding="utf-8"))
            except (OSError, ValueError):
                status = {}
            if status.get("run_id") == run_id and status.get("state") in ("done", "aborted", "error"):
                print(f"{label} {time.strftime('%H:%M:%S')} {status['state']} {status.get('code', '')} "
                      f"{status.get('message', '')}", flush=True)
                if status["state"] != "done":
                    raise RuntimeError(f"{run_id}: {status}")
                return status
            if time.time() >= next_shot:
                next_shot += 5
                self.check_alive()
                if self.shots:
                    folder = self.shots / label
                    folder.mkdir(parents=True, exist_ok=True)
                    n += 1
                    self.ctl(f"shot {(folder / f'r{n:03d}.png').as_posix()}")
        raise RuntimeError(f"{run_id}: no result after {timeout:.0f} s")

    def runs(self, items, preset: str = "show") -> None:
        """`items`: (label, flags) in order."""
        for label, flags in items:
            self.run(label, flags, preset)

    def stop(self) -> None:
        self.set_flags(())
        (self.bench / "command.json").unlink(missing_ok=True)
        self.session("stop", self.name)


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("name")
    parser.add_argument("--runs", nargs="+", required=True)
    parser.add_argument("--preset", default="show")
    parser.add_argument("--shots", type=pathlib.Path)
    args = parser.parse_args(argv)
    items = []
    for text in args.runs:
        label, *flags = text.split("+")
        items.append((label, flags))
    series = Series(args.name, args.shots)
    series.start()
    try:
        series.runs(items, args.preset)
    finally:
        series.stop()
    return 0


if __name__ == "__main__":
    sys.exit(main())
