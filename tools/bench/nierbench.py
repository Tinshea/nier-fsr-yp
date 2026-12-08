"""Lab mode of the NieR:Automata benchmark (SPEC_BENCH.md § 11).

    python -I tools/bench/nierbench.py doctor [--etw]   checks the environment and explains every problem
    python -I tools/bench/nierbench.py restore          emergency restore of an interrupted run (PENDING_RESTORE.json)
    python -I tools/bench/nierbench.py fetch-presentmon downloads the pinned PresentMon and checks its hash

`run`, `compare` and `report` come in phase B5.
"""
from __future__ import annotations

import argparse
import hashlib
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))  # sibling modules, also under `python -I`

import paths as paths_mod  # noqa: E402
import presentmon  # noqa: E402
import safety  # noqa: E402
from errors import BenchError  # noqa: E402

BUILD_DLL = paths_mod.REPO / "build" / "Release" / "nier_fsr.dll"


class Report:
    def __init__(self):
        self.problems = 0

    def ok(self, text):
        print(f"  [ok] {text}")

    def info(self, text):
        print(f"  [--] {text}")

    def bad(self, text, hint=""):
        self.problems += 1
        print(f"  [!!] {text}")
        if hint:
            print(f"       -> {hint}")

    @staticmethod
    def section(title):
        print(f"\n{title}")


def state_dir(p: paths_mod.Paths) -> pathlib.Path:
    return p.backup_root.path / "state"


def doctor(etw: bool) -> int:
    r = Report()
    try:
        p = paths_mod.load()
    except BenchError as e:
        print(e)
        return 1

    r.section("Paths")
    for key in paths_mod.KEYS:
        found = getattr(p, key)
        if found.path is None:
            r.bad(f"{key}: {found.source}", "set it in tools/bench/local.toml (see local.example.toml)")
        elif key != "backup_root" and not found.path.exists():
            r.bad(f"{key}: {found.path} does not exist ({found.source})", "fix it in tools/bench/local.toml")
        else:
            r.ok(f"{key}: {found.path} ({found.source})")

    r.section("Game and NAMS files")
    for label, path, required in (("lodmod.toml", p.lodmod, True), ("nams.toml", p.nams_toml, True),
                                  ("nier_fsr.json", p.nier_fsr_json, False), ("nams.log", p.nams_log, False)):
        if path and path.is_file():
            r.ok(f"{label}: {path}")
        elif required:
            r.bad(f"{label} not found", "check the game path")
        else:
            r.info(f"{label}: absent (normal until the game has run with the plugin)")

    r.section("Plugin")
    installed = p.plugins / "nier_fsr.dll" if p.plugins else None
    if not installed or not installed.is_file():
        r.bad("nier_fsr.dll is not installed", "run build.ps1 then install.ps1")
    else:
        digest = hashlib.sha256(installed.read_bytes()).hexdigest()
        if not BUILD_DLL.is_file():
            r.info(f"installed: SHA-256 {digest[:16]}...; no build to compare (build/Release/nier_fsr.dll)")
        elif hashlib.sha256(BUILD_DLL.read_bytes()).hexdigest() == digest:
            r.ok(f"installed plugin = build (SHA-256 {digest[:16]}...)")
        else:
            r.bad("installed nier_fsr.dll differs from build/Release/nier_fsr.dll", "run install.ps1 (game closed)")

    r.section("Saves")
    if p.saves.path and p.saves.path.is_dir():
        slots = {i: p.saves.path / f"SlotData_{i}.dat" for i in range(3)}
        used = [i for i, f in slots.items() if f.is_file()]
        r.ok(f"slots in use: {', '.join(map(str, used)) or 'none'}; "
             f"free: {', '.join(str(i) for i in slots if i not in used) or 'none'}")
        if "onedrive" in str(p.saves.path).lower():
            r.info("the saves folder is inside OneDrive: every write there may be uploaded")
    else:
        r.bad("saves folder not found")

    r.section("Steam Cloud")
    if p.steam.path:
        clouds = paths_mod.steam_cloud_files(p.steam.path)
        if not clouds:
            r.info("no Steam Cloud cache for NieR (remotecache.vdf): cloud never used for this game")
        for account, files in clouds.items():
            state = "OFF for NieR" if paths_mod.steam_cloud_disabled(p.steam.path, account) else "ON"
            r.info(f"account {account}: Steam Cloud {state}; synced files: {', '.join(files) or 'none'}")

    r.section("Run conditions")
    if p.plugins and p.backup_root.path:
        problems = safety.preflight(p.plugins, p.backup_root.path)
        for e in problems:
            r.bad(f"{e.code}: {e.message}")
        if not problems:
            r.ok("game closed, Steam running, 2 GB free, no leftover flag file")
        marker = safety.pending(state_dir(p))
        if marker:
            r.bad(f"an interrupted run was not restored ({marker})", "run `nierbench.py restore` (game closed)")
        else:
            r.ok("no pending restore")

    r.section("PresentMon")
    usable, why = presentmon.verify()
    (r.ok if usable else r.bad)(why)
    if usable and etw:
        check = presentmon.etw_check()
        if check.ok:
            r.ok(f"ETW without administrator rights: {check.message}")
        else:
            r.bad(f"ETW capture failed: {check.message}")
            if check.output.strip():
                print("       PresentMon said: " + check.output.strip().replace("\n", "\n       "))
    elif usable:
        r.info("ETW permission not tested: add --etw (runs PresentMon for 5 s)")

    print(f"\n{'All checks passed.' if not r.problems else f'{r.problems} problem(s).'}")
    return 0 if not r.problems else 1


def restore() -> int:
    p = paths_mod.load()
    manifest = safety.pending(state_dir(p))
    if not manifest:
        print("Nothing to restore: no PENDING_RESTORE.json.")
        return 0
    try:
        report = safety.restore(manifest, state_dir(p))
    except BenchError as e:
        print(e)
        for d in e.details:
            print(f"  {d}")
        return 1
    print(f"Restored {len(report['restored'])} file(s); moved aside {len(report['moved_to_extra'])}; all identical.")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(prog="nierbench", description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    d = sub.add_parser("doctor", help="check the environment")
    d.add_argument("--etw", action="store_true", help="also run a 5 s PresentMon capture to test ETW rights")
    sub.add_parser("restore", help="emergency restore of an interrupted run")
    sub.add_parser("fetch-presentmon", help="download the pinned PresentMon")
    for name in ("run", "compare", "report"):
        sub.add_parser(name, help="phase B5 (not implemented yet)")
    args = parser.parse_args(argv)

    if args.command == "doctor":
        return doctor(args.etw)
    if args.command == "restore":
        return restore()
    if args.command == "fetch-presentmon":
        print(f"Downloaded and checked: {presentmon.fetch()}")
        return 0
    print(f"`{args.command}` comes in phase B5.")
    return 2


if __name__ == "__main__":
    sys.exit(main())
