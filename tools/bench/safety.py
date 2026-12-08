"""Safety of the user's data in lab mode (SPEC_BENCH.md § 6.3).

Cycle of a run:
    1. snapshot(): time-stamped copy of every target (files and folders) outside the repository, SHA-256 of each
       file in manifest.json, then the marker PENDING_RESTORE.json in the state folder.
    2. the run changes what it needs.
    3. restore(): puts every file back byte for byte, moves files that did not exist into <backup>/extra/ (never
       deletes them), checks every hash again, writes safety.json, and removes the marker only if all is identical.
    4. recover_pending(): at the next start, if the marker is still there (process killed), restore() again.

`guarded()` wraps the three steps in try/finally. Any difference raises BenchError(E_SAFETY_MISMATCH).
"""
from __future__ import annotations

import contextlib
import datetime
import hashlib
import json
import os
import pathlib
import shutil
import subprocess

from errors import (E_DISK_SPACE, E_GAME_RUNNING, E_LEFTOVER_FLAG, E_PENDING_RESTORE, E_SAFETY_MISMATCH,
                    E_STEAM_NOT_RUNNING, BenchError)

MARKER = "PENDING_RESTORE.json"
MANIFEST = "manifest.json"
GAME_PROCESSES = ("nams.exe", "nierautomata.exe","nierautomatacompat.exe")
MIN_FREE_BYTES = 2 * 1024 ** 3


def sha256(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with path.open("rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def _write_json(path: pathlib.Path, data) -> None:
    """Write then rename: a crash never leaves half a file."""
    tmp = path.with_name(path.name + ".tmp")
    tmp.write_text(json.dumps(data, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    os.replace(tmp, path)


def running_processes() -> set[str]:
    out = subprocess.run(["tasklist", "/FO", "CSV", "/NH"], capture_output=True, timeout=30).stdout
    names = set()
    for line in out.decode("utf-8", errors="replace").splitlines():
        if line.startswith('"'):
            names.add(line.split('","', 1)[0].strip('"').lower())
    return names


def game_running(processes=None) -> bool:
    processes = running_processes() if processes is None else processes
    return any(p in processes for p in GAME_PROCESSES)


def _files_of(target: pathlib.Path) -> dict[str, pathlib.Path]:
    """Relative name -> path, for a file (one entry, name "") or a folder (every file, recursively)."""
    if target.is_dir():
        return {p.relative_to(target).as_posix(): p for p in sorted(target.rglob("*")) if p.is_file()}
    return {"": target} if target.is_file() else {}


# --- snapshot ------------------------------------------------------------------------------------------------------

def snapshot(targets: dict[str, pathlib.Path], backup_root: pathlib.Path, state_dir: pathlib.Path,
             label: str = "run", now: datetime.datetime | None = None) -> pathlib.Path:
    """Copy every target and write the marker. Returns the manifest path.

    `targets` maps a short name (used as folder name in the backup) to a file or folder. A file that does not exist
    is recorded as absent: restore() will then move away whatever the run created there.
    """
    marker = state_dir / MARKER
    if marker.exists():
        raise BenchError(E_PENDING_RESTORE, f"{marker} exists: an earlier run was not restored. "
                                            "Run `nierbench.py restore` first.")
    stamp = (now or datetime.datetime.now()).strftime("%Y-%m-%dT%H-%M-%S")
    backup = backup_root / f"{stamp}_{label}"
    suffix = 1
    while backup.exists():
        suffix += 1
        backup = backup_root / f"{stamp}_{label}_{suffix}"
    backup.mkdir(parents=True)

    entries = []
    for name, target in targets.items():
        target = pathlib.Path(target)
        kind = "dir" if target.is_dir() else "file"
        files = {}
        for rel, src in _files_of(target).items():
            dst = backup / "copy" / name / rel if rel else backup / "copy" / name / target.name
            dst.parent.mkdir(parents=True, exist_ok=True)
            shutil.copy2(src, dst)
            digest = sha256(src)
            if sha256(dst) != digest:
                raise BenchError(E_SAFETY_MISMATCH, f"the backup copy of {src} differs from the original")
            files[rel] = digest
        entries.append({"name": name, "kind": kind, "path": str(target), "exists": target.exists(),
                        "files": files})

    manifest = backup / MANIFEST
    _write_json(manifest, {"created": stamp, "label": label, "entries": entries})
    state_dir.mkdir(parents=True, exist_ok=True)
    _write_json(marker, {"manifest": str(manifest), "created": stamp})
    return manifest


# --- restore -------------------------------------------------------------------------------------------------------

def _copy_of(backup: pathlib.Path, entry: dict, rel: str) -> pathlib.Path:
    return backup / "copy" / entry["name"] / (rel if rel else pathlib.Path(entry["path"]).name)


def _move_extra(backup: pathlib.Path, entry: dict, rel: str, path: pathlib.Path, moved: list[str]) -> None:
    dst = backup / "extra" / entry["name"] / (rel if rel else path.name)
    dst.parent.mkdir(parents=True, exist_ok=True)
    shutil.move(str(path), str(dst))
    moved.append(f"{path} -> {dst}")


def compare(manifest_path: pathlib.Path) -> list[str]:
    """Differences between the targets now and the manifest (empty list: identical)."""
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    problems = []
    for entry in manifest["entries"]:
        target = pathlib.Path(entry["path"])
        if not entry["exists"]:
            if target.exists():
                problems.append(f"{target}: did not exist, exists now")
            continue
        now = _files_of(target)
        for rel, digest in entry["files"].items():
            path = target / rel if rel else target
            if rel not in now:
                problems.append(f"{path}: missing")
            elif sha256(path) != digest:
                problems.append(f"{path}: content differs")
        for rel in sorted(set(now) - set(entry["files"])):
            problems.append(f"{target / rel}: new file")
    return problems


def restore(manifest_path: pathlib.Path, state_dir: pathlib.Path, processes=None) -> dict:
    """Put every target back as in the manifest, check, write safety.json, remove the marker if identical."""
    if game_running(processes):
        raise BenchError(E_GAME_RUNNING, "the game is running: close it before restoring")
    backup = manifest_path.parent
    manifest = json.loads(manifest_path.read_text(encoding="utf-8"))
    restored, moved = [], []
    for entry in manifest["entries"]:
        target = pathlib.Path(entry["path"])
        if not entry["exists"]:
            if target.is_dir():
                for rel, path in _files_of(target).items():
                    _move_extra(backup, entry, rel, path, moved)
            elif target.exists():
                _move_extra(backup, entry, "", target, moved)
            continue
        now = _files_of(target)
        for rel, digest in entry["files"].items():
            path = target / rel if rel else target
            if rel in now and sha256(path) == digest:
                continue
            path.parent.mkdir(parents=True, exist_ok=True)
            if path.is_file():
                # Never lose what is overwritten (a save made during the session): keep it next to the backup.
                kept = backup / "replaced" / entry["name"] / (rel if rel else path.name)
                kept.parent.mkdir(parents=True, exist_ok=True)
                shutil.copy2(path, kept)
            shutil.copy2(_copy_of(backup, entry, rel), path)
            restored.append(str(path))
        for rel in sorted(set(now) - set(entry["files"])):
            _move_extra(backup, entry, rel, now[rel], moved)

    problems = compare(manifest_path)
    report = {"manifest": str(manifest_path), "restored": restored, "moved_to_extra": moved,
              "all_identical": not problems, "problems": problems}
    _write_json(backup / "safety.json", report)
    if problems:
        raise BenchError(E_SAFETY_MISMATCH, f"{len(problems)} difference(s) after restore; backup kept in {backup}",
                         problems)
    marker = state_dir / MARKER
    if marker.exists():
        marker.unlink()
    return report


def pending(state_dir: pathlib.Path) -> pathlib.Path | None:
    """Manifest of a run that was never restored, or None."""
    marker = state_dir / MARKER
    if not marker.is_file():
        return None
    return pathlib.Path(json.loads(marker.read_text(encoding="utf-8"))["manifest"])


def recover_pending(state_dir: pathlib.Path, processes=None) -> dict | None:
    manifest = pending(state_dir)
    return restore(manifest, state_dir, processes) if manifest else None


@contextlib.contextmanager
def guarded(targets: dict[str, pathlib.Path], backup_root: pathlib.Path, state_dir: pathlib.Path,
            label: str = "run", processes=None):
    """snapshot, run the body, always restore. Yields the manifest path."""
    manifest = snapshot(targets, backup_root, state_dir, label)
    try:
        yield manifest
    finally:
        restore(manifest, state_dir, processes)


# --- preflight -----------------------------------------------------------------------------------------------------

def leftover_flags(plugins: pathlib.Path) -> list[pathlib.Path]:
    return sorted(plugins.glob("nier_fsr_*.flag")) if plugins.is_dir() else []


def preflight(plugins: pathlib.Path, backup_root: pathlib.Path, processes=None) -> list[BenchError]:
    """Conditions of § 6.3 that do not depend on PresentMon or the build (doctor checks those)."""
    processes = running_processes() if processes is None else processes
    problems = []
    if game_running(processes):
        problems.append(BenchError(E_GAME_RUNNING, "the game is running (NAMS.exe): close it with Alt+F4"))
    if "steam.exe" not in processes:
        problems.append(BenchError(E_STEAM_NOT_RUNNING, "Steam is not running: start it and log in"))
    probe = backup_root if backup_root.exists() else backup_root.anchor
    free = shutil.disk_usage(probe).free
    if free < MIN_FREE_BYTES:
        problems.append(BenchError(E_DISK_SPACE, f"{free / 1024 ** 3:.1f} GB free on {probe}, 2 GB needed"))
    flags = leftover_flags(plugins)
    if flags:
        problems.append(BenchError(E_LEFTOVER_FLAG, "leftover flag files in the plugins folder: "
                                   + ", ".join(f.name for f in flags)))
    return problems
