"""PresentMon for lab mode (SPEC_BENCH.md § 9.3): pinned download, hash check, ETW permission check.

The executable is never committed: it goes to tools/bench/presentmon/ (ignored by git).
"""
from __future__ import annotations

import dataclasses
import hashlib
import pathlib
import subprocess
import tempfile
import tomllib
import urllib.request

from errors import E_PRESENTMON, BenchError

HERE = pathlib.Path(__file__).resolve().parent
LOCK = HERE / "presentmon.lock"
FOLDER = HERE / "presentmon"


def lock() -> dict:
    with LOCK.open("rb") as f:
        return tomllib.load(f)


def exe_path() -> pathlib.Path:
    return FOLDER / lock()["file"]


def verify() -> tuple[bool, str]:
    """(usable, explanation)."""
    exe, expected = exe_path(), lock()["sha256"]
    if not exe.is_file():
        return False, f"{exe.name} is not downloaded: run `nierbench.py fetch-presentmon`"
    actual = hashlib.sha256(exe.read_bytes()).hexdigest()
    if actual != expected:
        return False, f"{exe.name}: SHA-256 {actual}, expected {expected} (presentmon.lock); delete it and fetch again"
    return True, f"{exe.name} present, SHA-256 matches presentmon.lock"


def fetch() -> pathlib.Path:
    info = lock()
    data = urllib.request.urlopen(info["url"], timeout=300).read()
    actual = hashlib.sha256(data).hexdigest()
    if actual != info["sha256"]:
        raise BenchError(E_PRESENTMON, f"downloaded {info['file']}: SHA-256 {actual}, expected {info['sha256']}. "
                                       "Nothing written.")
    FOLDER.mkdir(exist_ok=True)
    exe = FOLDER / info["file"]
    exe.write_bytes(data)
    return exe


@dataclasses.dataclass
class EtwCheck:
    ok: bool
    exit_code: int | None
    rows: int
    message: str
    output: str


def etw_check(seconds: int = 5, process_name: str | None = None) -> EtwCheck:
    """Capture `seconds` of presents, without administrator rights, and count the CSV rows.

    Default: every process of the user's session (a browser, a chat app...). dwm.exe cannot be used: it runs under
    another account, which PresentMon cannot name without elevation [VERIFIED, B0]. Options checked with `--help`
    of PresentMon 2.6.1.
    """
    usable, why = verify()
    if not usable:
        return EtwCheck(False, None, 0, why, "")
    with tempfile.TemporaryDirectory(prefix="nierbench_pm_") as tmp:
        csv = pathlib.Path(tmp) / "check.csv"
        cmd = [str(exe_path()), "--output_file", str(csv), "--timed", str(seconds), "--terminate_after_timed",
               "--no_console_stats", "--session_name", "nierbench_check", "--stop_existing_session"]
        if process_name:
            cmd += ["--process_name", process_name]
        try:
            run = subprocess.run(cmd, capture_output=True, timeout=seconds + 30)
        except subprocess.TimeoutExpired:
            return EtwCheck(False, None, 0, "PresentMon did not stop by itself", "")
        output = (run.stdout + run.stderr).decode("utf-8", errors="replace")
        rows, names = 0, set()
        if csv.is_file():
            lines = csv.read_text(encoding="utf-8", errors="replace").splitlines()
            rows = max(0, len(lines) - 1)
            names = {line.split(",", 1)[0] for line in lines[1:]}
        if run.returncode == 0 and rows > 0:
            seen = ", ".join(sorted(names)[:5])
            return EtwCheck(True, 0, rows, f"{rows} presents in {seconds} s ({seen})", output)
        hint = ""
        # PresentMon always prints a warning about "elevated privilege": only "access denied" means no ETW.
        if "access" in output.lower() and "denied" in output.lower():
            # The group name is translated on non-English Windows: use its well-known SID.
            hint = (" ETW needs the \"Performance Log Users\" group or administrator rights: the user can run, in an"
                    " administrator PowerShell, `Add-LocalGroupMember -SID S-1-5-32-559 -Member $env:USERNAME`,"
                    " then sign out and in again.")
        return EtwCheck(False, run.returncode, rows, f"exit code {run.returncode}, {rows} rows.{hint}", output)
