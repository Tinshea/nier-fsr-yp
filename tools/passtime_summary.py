"""Summary of pass-time captures (nier_fsr_passtime_N.txt, capture/passtime.h).

Usage: python tools/passtime_summary.py <folder with nier_fsr_passtime_*.txt> [--top N]

Each capture is one frame. Captures with fewer than 100 timestamps (loading screens, menus) are left out. Times are
medians over the captures, per group and per label; timestamps add some cost, so read them as shares of the frame.
Groups, from the label: the plugin's own work, compute, shadow cascades, then the draws on full-size targets by
pipeline state (writes depth: opaque geometry; tests depth and blends: transparents and lights; no depth: full
screen passes), and the rest by target.
"""
import argparse
import collections
import pathlib
import re
import statistics

LINE = re.compile(r"\s*([\d.]+) ms\s+(\d+) segments\s+(.*)")


def group(label: str) -> str:
    if label.startswith("plugin"):
        if "génération" in label:
            return "plugin: frame generation prepare"
        return "plugin: FSR"
    if label.startswith("calcul"):
        return "compute"
    target = label.split(" | ")[0]
    if "8192x8192" in target or "4096x4096" in target:
        return "shadow maps"
    state = re.search(r"\[(.*)\]", label)
    state = state.group(1) if state else ""
    if "2560x1440" in target or "1440" in target:
        if "écrit-z" in state:
            return "full size: opaque geometry (writes depth)"
        if "teste-z" in state and "mélange" in state:
            return "full size: transparents and lights (tests depth, blends)"
        if "teste-z" in state:
            return "full size: tests depth, opaque"
        if "mélange" in state:
            return "full size: full screen, blends"
        return "full size: full screen"
    return "smaller targets: " + target.split(" ")[1] if " " in target else "other"


def main() -> None:
    parser = argparse.ArgumentParser()
    parser.add_argument("folder")
    parser.add_argument("--top", type=int, default=15)
    args = parser.parse_args()
    captures = []
    for path in sorted(pathlib.Path(args.folder).glob("nier_fsr_passtime_*.txt")):
        lines = path.read_text(encoding="utf-8", errors="replace").splitlines()
        if not lines or int(lines[0].split()[0]) < 100:
            continue
        times = {}
        for line in lines[1:]:
            m = LINE.match(line)
            if m:
                times[m.group(3)] = float(m.group(1))
        captures.append(times)
    if not captures:
        print("no capture")
        return
    print(f"{len(captures)} captures")
    groups = collections.defaultdict(list)
    for times in captures:
        sums = collections.defaultdict(float)
        for label, ms in times.items():
            sums[group(label)] += ms
        for name in set(groups) | set(sums):
            groups[name].append(sums.get(name, 0.0))
    medians = {name: statistics.median(v + [0.0] * (len(captures) - len(v))) for name, v in groups.items()}
    total = sum(medians.values())
    for name, ms in sorted(medians.items(), key=lambda x: -x[1]):
        print(f"{ms:7.2f} ms {100 * ms / total:5.1f} %  {name}")
    labels = collections.defaultdict(list)
    for times in captures:
        for label, ms in times.items():
            labels[label].append(ms)
    print(f"--- labels: median when present, captures where present (top {args.top})")
    rows = sorted(((statistics.median(v), len(v), k) for k, v in labels.items()), reverse=True)
    for ms, count, label in rows[: args.top]:
        print(f"{ms:7.2f} ms {count:3d}  {label[:120]}")


if __name__ == "__main__":
    main()
