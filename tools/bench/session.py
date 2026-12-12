"""Development game sessions for phase B2 (recording game states, research). The agent drives the game step by step
with tools/gamectl.py between `start` and `stop`.

    python -I tools/bench/session.py start <name> [--slot3-from-slot1] [--lodmod key=value ...]
    python -I tools/bench/session.py mark <label>      label written into every recorded frame (mark.txt)
    python -I tools/bench/session.py stop <name>       closes the game, restores, copies the recordings
    python -I tools/bench/session.py prepare-scene <scene id> --from-slot 1
        copies a save slot into <plugins>/nier_fsr_bench/saves/<id>.dat and records its SHA-256 in saves.lock
        (the plugin refuses a scene save that does not match); the saves folder is only read
    python -I tools/bench/session.py run <name> --preset quick --repeat 3
        start (no recording), then <repeat> run commands one after the other, each waited for in status.json,
        then stop; the results are copied to tools/trial/out/<name>/

start: preflight, snapshot of the saves folder, lodmod.toml, nams.toml and nier_fsr.json (safety.py), optional
changes, record_states.flag, then the game through its desktop shortcut.
stop: closes the game it started (WM_CLOSE, then waits), restores byte for byte and checks the hashes, copies
nier_fsr_bench/states/*.csv and nier_fsr.log to tools/trial/out/<name>/.
"""
from __future__ import annotations

import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))

import paths as paths_mod  # noqa: E402
import safety  # noqa: E402
from errors import BenchError  # noqa: E402

OUT = paths_mod.REPO / "tools" / "trial" / "out"


def state_dir(p):
    return p.backup_root.path / "state"


def set_lodmod(path: pathlib.Path, key: str, value: str) -> None:
    """Replace the value of one top-level line `key = ...`, keeping everything else byte for byte."""
    data = path.read_bytes()
    pattern = re.compile(rb"(?m)^(" + re.escape(key.encode()) + rb" = )[^\r\n]*")
    if len(pattern.findall(data)) != 1:
        raise BenchError("E_CONFIG_KEY", f"lodmod.toml: no single line `{key} = ...`")
    path.write_bytes(pattern.sub(lambda m: m.group(1) + value.encode(), data))


def start(args) -> int:
    p = paths_mod.load()
    for name, _ in args.flag or []:
        if not (name.startswith("nier_fsr_") and name.endswith(".flag")) or "/" in name or "\\" in name:
            print(f"not a plugin flag: {name}")
            return 1
    problems = safety.preflight(p.plugins, p.backup_root.path)
    if problems:
        for e in problems:
            print(e)
        return 1
    if safety.pending(state_dir(p)):
        print("A previous session was not restored: run `nierbench.py restore` first.")
        return 1
    targets = {"saves": p.saves.path, "lodmod.toml": p.lodmod, "nams.toml": p.nams_toml,
               "nier_fsr.json": p.nier_fsr_json}
    manifest = safety.snapshot(targets, p.backup_root.path, state_dir(p), label=args.name)
    print(f"backup: {manifest.parent}")
    for item in args.lodmod or []:
        key, value = item.split("=", 1)
        set_lodmod(p.lodmod, key.strip(), value.strip())
        print(f"lodmod.toml: {key.strip()} = {value.strip()} for this session")
    if args.slot3_from_slot1:
        # The dedicated benchmark slot (notes/bench/b0.md): it stays after the session (Steam Cloud syncs it; removing
        # it would only make Steam download it again). Everything else is restored byte for byte.
        src, dst = p.saves.path / "SlotData_0.dat", p.saves.path / "SlotData_2.dat"
        shutil.copy2(src, dst)
        digest = safety.sha256(dst)
        (p.bench_dir).mkdir(exist_ok=True)
        (p.bench_dir / "session_slot.json").write_text(json.dumps({"file": dst.name, "sha256": digest}),
                                                       encoding="utf-8")
        print(f"{dst.name} written (copy of {src.name}, SHA-256 {digest[:16]}...)")
    bench = p.bench_dir
    bench.mkdir(exist_ok=True)
    (bench / "record_states.flag").write_bytes(b"")
    (bench / "mark.txt").write_text("boot", encoding="utf-8")
    lnk = next((d / paths_mod.SHORTCUT_NAME for d in paths_mod.desktop_folders()
                if (d / paths_mod.SHORTCUT_NAME).is_file()), None)
    if not lnk:
        print("desktop shortcut not found")
        return 1
    for name, content in args.flag or []:  # wanted from the start; the caller removes them after the session
        (p.plugins / name).write_text(content, encoding="utf-8")
        print(f"flag: {name}")
    os.startfile(str(lnk))
    print(f"game started at {time.strftime('%H:%M:%S')}")
    return 0


def mark(args) -> int:
    p = paths_mod.load()
    (p.bench_dir / "mark.txt").write_text(args.label, encoding="utf-8")
    print(f"mark: {args.label} at {time.strftime('%H:%M:%S')}")
    return 0


def close_game(timeout_s: int = 40) -> bool:
    script = ("$p = Get-Process NAMS -ErrorAction SilentlyContinue; if ($p) { $p.CloseMainWindow() | Out-Null; "
              f"$p.WaitForExit({timeout_s * 1000}) | Out-Null }}; if (Get-Process NAMS -ErrorAction SilentlyContinue)"
              " { 'still running' } else { 'closed' }")
    out = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script],
                         capture_output=True, text=True, timeout=timeout_s + 30).stdout.strip()
    return out.endswith("closed")


def stop(args) -> int:
    p = paths_mod.load()
    bench = p.bench_dir
    (bench / "record_states.flag").unlink(missing_ok=True)
    time.sleep(2)  # the plugin looks at the flag every 30 frames
    if not close_game():
        print("THE GAME IS STILL RUNNING: nothing restored. Close it, then run `nierbench.py restore`.")
        return 1
    out = OUT / args.name
    out.mkdir(parents=True, exist_ok=True)
    states = bench / "states"
    for csv in sorted(states.glob("*.csv")) if states.is_dir() else []:
        shutil.move(str(csv), str(out / csv.name))
        print(f"recording: {out / csv.name}")
    for name in ("nier_fsr.log",):
        if (p.plugins / name).is_file():
            shutil.copy2(p.plugins / name, out / name)
    (bench / "mark.txt").unlink(missing_ok=True)
    manifest = safety.pending(state_dir(p))
    if not manifest:
        print("no pending snapshot")
        return 1
    try:
        report = safety.restore(manifest, state_dir(p))
    except BenchError as e:
        print(e)
        for d in e.details:
            print(f"  {d}")
        return 1
    print(f"restored {len(report['restored'])} file(s), moved aside {len(report['moved_to_extra'])}: "
          + ", ".join(pathlib.Path(m.split(' -> ')[0]).name for m in report["moved_to_extra"]))
    print("saves and settings identical to the snapshot")
    (out / "safety.json").write_text(json.dumps(report, indent=2), encoding="utf-8")
    slot = bench / "session_slot.json"
    if slot.is_file():
        # Put the dedicated slot back from the backup's extra/ folder, and check it is still what was written.
        info = json.loads(slot.read_text(encoding="utf-8"))
        kept = manifest.parent / "extra" / "saves" / info["file"]
        dst = p.saves.path / info["file"]
        if not kept.is_file() or safety.sha256(kept) != info["sha256"]:
            print(f"DEDICATED SLOT CHANGED DURING THE SESSION: {kept} (not put back)")
            return 1
        shutil.copy2(kept, dst)
        slot.unlink()
        print(f"dedicated slot {dst.name} kept, unchanged (SHA-256 {info['sha256'][:16]}...)")
    return 0


def prepare_scene(args) -> int:
    p = paths_mod.load()
    src = p.saves.path / f"SlotData_{args.from_slot - 1}.dat"
    if not src.is_file():
        print(f"{src.name} not found")
        return 1
    saves = p.bench_dir / "saves"
    saves.mkdir(parents=True, exist_ok=True)
    dst = saves / f"{args.scene}.dat"
    shutil.copy2(src, dst)
    lock_path = saves / "saves.lock"
    lock = json.loads(lock_path.read_text(encoding="utf-8")) if lock_path.is_file() else {}
    lock[dst.name] = safety.sha256(dst)
    lock_path.write_text(json.dumps(lock, indent=2) + "\n", encoding="utf-8")
    print(f"{dst} ({lock[dst.name][:16]}...) from {src.name}")
    return 0


def wait_status(bench: pathlib.Path, run_id: str, timeout_s: int) -> dict:
    deadline = time.time() + timeout_s
    last = None
    while time.time() < deadline:
        try:
            status = json.loads((bench / "status.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            status = {}
        if status.get("run_id") == run_id:
            shown = (status.get("state"), status.get("message"))
            if shown != last:
                print(f"  {time.strftime('%H:%M:%S')} {status.get('state')}: {status.get('message') or ''}"
                      f"{' ' + status.get('code') if status.get('code') else ''}")
                last = shown
            if status.get("state") in ("done", "aborted", "error"):
                return status
        time.sleep(1)
    return {"state": "timeout"}


def run(args) -> int:
    start_args = argparse.Namespace(name=args.name, slot3_from_slot1=False, lodmod=None, flag=None)
    if start(start_args):
        return 1
    p = paths_mod.load()
    bench = p.bench_dir
    (bench / "record_states.flag").unlink(missing_ok=True)  # no state recording during measured runs
    out = OUT / args.name
    out.mkdir(parents=True, exist_ok=True)
    gamectl = paths_mod.REPO / "tools" / "gamectl.py"
    time.sleep(25)
    code = 0
    for n in range(1, args.repeat + 1):
        run_id = f"{args.name}_{n}"
        subprocess.run([sys.executable, "-I", str(gamectl), "focus; sleep 1000"], check=False)
        (bench / "status.json").unlink(missing_ok=True)  # never read the state of an earlier run with the same id
        (bench / "command.json").write_text(json.dumps({"command": "run", "run_id": run_id,
                                                        "preset": args.preset}), encoding="utf-8")
        print(f"run {run_id} sent at {time.strftime('%H:%M:%S')}")
        status = wait_status(bench, run_id, args.timeout)
        if status.get("result"):
            shutil.copy2(bench / status["result"], out / pathlib.Path(status["result"]).name)
            print(f"  results: {out / pathlib.Path(status['result']).name}")
        if status.get("state") != "done":
            print(f"  run {run_id}: {status.get('state')} {status.get('code', '')} {status.get('message', '')}")
            code = 1
            break
    stop_code = stop(argparse.Namespace(name=args.name))
    return code or stop_code


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    s = sub.add_parser("start")
    s.add_argument("name")
    s.add_argument("--slot3-from-slot1", action="store_true")
    s.add_argument("--lodmod", nargs="*")
    s.add_argument("--flag", nargs=2, action="append", metavar=("NAME", "CONTENT"),
                   help="flag file the plugin must find at the start, written after the checks")
    m = sub.add_parser("mark")
    m.add_argument("label")
    t = sub.add_parser("stop")
    t.add_argument("name")
    ps = sub.add_parser("prepare-scene")
    ps.add_argument("scene")
    ps.add_argument("--from-slot", type=int, choices=(1, 2, 3), required=True)
    r = sub.add_parser("run")
    r.add_argument("name")
    r.add_argument("--preset", default="quick")
    r.add_argument("--repeat", type=int, default=1)
    r.add_argument("--timeout", type=int, default=900, help="seconds per run")
    args = parser.parse_args(argv)
    return {"start": start, "mark": mark, "stop": stop, "prepare-scene": prepare_scene,
            "run": run}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
