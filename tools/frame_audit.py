"""Audit of the game's frames recorded by the pass inventory (nier_fsr_frame_<n>.txt).

Looks for work that may be wasted: draws per pass, shadow cascades, depth passes, copies, clears, and barriers that
are undone before anything used the resource. Reads every frame file of a folder; the first section of a file
("==== image ====") is the recorded frame, the following "==== Present ====" sections are ignored.

    python tools/frame_audit.py <folder> [--detail N]
"""

import argparse
import collections
import pathlib
import re
import statistics

DRAWS = re.compile(r"-> (\d+) dessins, (\d+) dispatch, (\d+) indirects")
TARGETS = re.compile(r"cibles : \[0\] (\S+ \S+ \S+)(?: \|[^|]*)? \| profondeur (.*)")
BARRIER = re.compile(r"barrière (.+?) : (0x[0-9A-F]+) -> (0x[0-9A-F]+)")
SIZE = re.compile(r"(\d+)x(\d+)")


def frame_lines(path: pathlib.Path) -> list[str]:
    lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
    out = []
    for i, line in enumerate(lines):
        if i > 0 and line.startswith("===="):
            break
        out.append(line)
    return out


def audit(lines: list[str]) -> dict:
    a = {
        "lists": 0, "draws": 0, "dispatches": 0, "indirect": 0, "barriers": 0, "undone": 0, "clears": 0,
        "copies": collections.Counter(), "passes": collections.Counter(), "pass_count": collections.Counter(),
        "shadow_draws": 0, "cleared": collections.Counter(),
    }
    target = "(aucune)"
    pending = {}  # resource -> (from, to) of the last barrier not followed by a use
    for line in lines:
        s = line.strip()
        if s.startswith("command list"):
            a["lists"] += 1
            target = "(aucune)"
            pending.clear()
            continue
        m = BARRIER.search(s)
        if m:
            a["barriers"] += 1
            res, before, after = m.groups()
            last = pending.get(res)
            if last and last == (after, before):
                a["undone"] += 1  # a transition and its reverse with nothing between them
                del pending[res]
            else:
                pending[res] = (before, after)
            continue
        if not s.startswith(("viewport", "envoyé", "scissor", "redéfini", "jitter")):
            pending.clear()  # the resource may be used by what follows
        m = TARGETS.search(s)
        if m:
            colour, depth = m.groups()
            target = f"{colour} | z {depth.split(' ')[0] if depth != '-' else '-'}"
            a["pass_count"][target] += 1
            continue
        if s.startswith("efface"):
            a["clears"] += 1
            a["cleared"][s.split(" à ")[0].replace("efface ", "")] += 1
            continue
        if s.startswith("copie") and "disque" not in s:
            kind = re.sub(r"[0-9A-F]{16}", "", s)
            a["copies"][kind] += 1
            continue
        m = DRAWS.search(s)
        if m:
            d, x, i = map(int, m.groups())
            a["draws"] += d
            a["dispatches"] += x
            a["indirect"] += i
            if d:
                a["passes"][target] += d
                if "8192x8192" in target or "4096x4096" in target:
                    a["shadow_draws"] += d
    return a


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("folder")
    parser.add_argument("--detail", type=int, default=12)
    args = parser.parse_args()
    files = sorted(pathlib.Path(args.folder).glob("nier_fsr_frame_*.txt"), key=lambda p: int(re.findall(r"\d+", p.name)[-1]))
    audits = [audit(frame_lines(f)) for f in files]
    audits = [a for a in audits if a["draws"] > 0]
    print(f"{len(audits)} frames")
    for key in ("lists", "draws", "dispatches", "barriers", "undone", "clears", "shadow_draws"):
        values = [a[key] for a in audits]
        print(f"  {key:13} median {statistics.median(values):8.0f}   min {min(values):6}   max {max(values):6}")
    copies = [sum(a["copies"].values()) for a in audits]
    print(f"  {'copies':13} median {statistics.median(copies):8.0f}   min {min(copies):6}   max {max(copies):6}")

    print("--- draws per target, median over the frames where the target is drawn")
    per = collections.defaultdict(list)
    binds = collections.defaultdict(list)
    for a in audits:
        for t, d in a["passes"].items():
            per[t].append(d)
        for t, n in a["pass_count"].items():
            binds[t].append(n)
    for t, v in sorted(per.items(), key=lambda kv: -statistics.median(kv[1]))[: args.detail]:
        print(f"  {statistics.median(v):7.0f} draws  {len(v):2} frames  bound {statistics.median(binds[t]):3.0f}x  {t}")

    print("--- copies, median per frame")
    kinds = collections.defaultdict(list)
    for a in audits:
        for k, n in a["copies"].items():
            kinds[k].append(n)
    for k, v in sorted(kinds.items(), key=lambda kv: -statistics.median(kv[1]))[: args.detail]:
        print(f"  {statistics.median(v):5.0f}  {len(v):2} frames  {k[:120]}")

    print("--- clears of the same target more than once in a frame (median)")
    cl = collections.defaultdict(list)
    for a in audits:
        for k, n in a["cleared"].items():
            cl[k].append(n)
    for k, v in sorted(cl.items(), key=lambda kv: -statistics.median(kv[1]))[: args.detail]:
        if statistics.median(v) > 1:
            print(f"  {statistics.median(v):4.0f}x  {k}")


if __name__ == "__main__":
    main()
