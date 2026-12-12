"""Is the graphics card busy all the time? Reads gaps_result.csv, written by src/bench/gpu_gaps.

    python -I tools/bench/gpu_gaps.py gaps_result.csv [--skip 60]

The first frames are left out: the tool's own lists are made there. All queues share the card, so a moment counts as
busy when any of them works. An idle moment is blamed on the processor when the next work had not been submitted yet, and
on something else (a wait between queues, the driver) when it had.
"""
import argparse
import sys
from collections import defaultdict


def parse(lines):
    presents, work = [], []
    for line in lines:
        w = line.strip().split(",")
        if w[0] == "P":
            presents.append((int(w[1]), float(w[2])))
        elif w[0] == "S":
            work.append(dict(frame=int(w[1]), queue=int(w[2]), type=int(w[3]), lists=int(w[4]), thread=int(w[5]),
                             submitted=float(w[6]), start=float(w[7]), end=float(w[8])))
    return sorted(presents), sorted(work, key=lambda s: s["start"])


def idle(work, begin, end):
    """Idle stretches between `begin` and `end`: (start, length, part before the next submission, next work)."""
    out, busy_until = [], None
    for s in work:
        if busy_until is not None and s["start"] > busy_until:
            a, b = max(busy_until, begin), min(s["start"], end)
            if b > a:
                late = min(max(s["submitted"] - a, 0), b - a)
                out.append((a, b - a, late, s))
        busy_until = s["end"] if busy_until is None else max(busy_until, s["end"])
    return out


def report(presents, work, skip):
    kept = [t for frame, t in presents if frame >= skip]
    if len(kept) < 2 or not work:
        raise ValueError("not enough frames")
    begin, end, frames = kept[0], kept[-1], len(kept) - 1
    gaps = idle(work, begin, end)
    total = end - begin
    lost, late = sum(g[1] for g in gaps), sum(g[2] for g in gaps)
    lines = [f"{frames} frames of {total / frames / 1000:.2f} ms",
             f"card idle: {lost / frames / 1000:.3f} ms a frame ({100 * lost / total:.1f} %), of which "
             f"{late / frames / 1000:.3f} ms with nothing submitted yet"]
    by = defaultdict(lambda: [0, 0.0])
    for _, length, _, s in gaps:
        order = sum(1 for o in work_of(work, s["frame"]) if o["submitted"] < s["submitted"])
        entry = by[(s["queue"], s["type"], order)]
        entry[0] += 1
        entry[1] += length
    lines.append("idle time before each submission (queue, type, rank in the frame):")
    for (queue, kind, order), (count, length) in sorted(by.items(), key=lambda i: -i[1][1])[:12]:
        lines.append(f"  queue {queue} type {kind} rank {order:2}: {length / frames / 1000:.3f} ms a frame, "
                     f"{count} times")
    use = defaultdict(float)
    for s in work:
        use[s["queue"], s["type"]] += max(0, min(s["end"], end) - max(s["start"], begin))
    for (queue, kind), length in sorted(use.items()):
        lines.append(f"queue {queue} type {kind}: {length / frames / 1000:.2f} ms of work a frame")
    return lines


def work_of(work, frame, cache={}):
    if cache.get("of") is not work:
        cache.clear()
        cache["of"] = work
        table = defaultdict(list)
        for s in work:
            table[s["frame"]].append(s)
        cache["table"] = table
    return cache["table"][frame]


def main() -> int:
    parser = argparse.ArgumentParser()
    parser.add_argument("file")
    parser.add_argument("--skip", type=int, default=60)
    args = parser.parse_args()
    with open(args.file, encoding="ascii") as f:
        presents, work = parse(f)
    print("\n".join(report(presents, work, args.skip)))
    return 0


if __name__ == "__main__":
    sys.exit(main())
