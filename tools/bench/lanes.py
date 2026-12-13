"""Who works and who waits: reads lanes.txt, written by src/bench/hitch_sampler (lanes.flag).

    python -I tools/bench/lanes.py lanes.txt [--segment 2] [--depth 3] [--image NAMS.exe game.bin ...]

A look covers the time since the look before. A thread is "surely alone" for the part of a look that the other threads' work
cannot fill: max(0, its work - everybody else's work). That is a lower bound, and time only it can shorten. AMD's frame
generation threads are left out: they run beside the frame. With --image, addresses of these files become function starts.
"""
import argparse
import bisect
import pathlib
import struct
import sys
from collections import Counter, defaultdict


def parse(lines):
    segments = []
    for line in lines:
        w = line.split()
        if not w:
            continue
        if w[0] == "segment":
            segments.append(dict(start=w[1], threads={}, chains={}, looks=[]))
        elif w[0] == "T":
            segments[-1]["threads"][int(w[1])] = dict(id=int(w[2]), ms=float(w[3]), name=" ".join(w[4:]))
        elif w[0] == "C":
            segments[-1]["chains"][int(w[1])] = w[2:]
        elif w[0] == "L":
            threads = {}
            for item in w[3:]:
                part = item.split(":")
                threads[int(part[0])] = (float(part[1]) / 1000, int(part[2]) if len(part) > 2 else None)
            segments[-1]["looks"].append((float(w[1]) / 1000, float(w[2]) / 1000, threads))
    return segments


def functions(path):
    """Starts of the functions of a 64-bit image, from its exception table."""
    data = pathlib.Path(path).read_bytes()
    pe = struct.unpack_from("<I", data, 0x3C)[0]
    count, optional = struct.unpack_from("<H", data, pe + 6)[0], struct.unpack_from("<H", data, pe + 20)[0]
    table, size = struct.unpack_from("<II", data, pe + 24 + 112 + 24)
    for i in range(count):
        _, virtual, address, raw, offset = struct.unpack_from("<8sIIII", data, pe + 24 + optional + 40 * i)
        if address <= table < address + max(virtual, raw):
            begin = table - address + offset
            return sorted(struct.unpack_from("<I", data, begin + k)[0] for k in range(0, size, 12))
    return []


def rename(segments, images):
    tables = {pathlib.Path(path).name.lower(): functions(path) for path in images}
    for segment in segments:
        for number, chain in segment["chains"].items():
            out = []
            for frame in chain:
                name, _, offset = frame.partition("+")
                starts = tables.get(name.lower())
                at = bisect.bisect_right(starts, int(offset, 16)) if starts and offset else 0
                out.append(f"{name}:{starts[at - 1]:x}" if at else frame)
            segment["chains"][number] = out


def place(chain, depth):
    """The innermost `depth` frames that belong to the game, NAMS or us; Windows' frames only when there is nothing else."""
    own = [f for f in chain if f.split("+")[0].split(":")[0].lower() in ("game.bin", "nams.exe", "nier_fsr.dll", "hitch_sampler_test.exe")]
    return " < ".join((own or chain)[:depth]) or "?"


def beside(name):
    return name.startswith("AMD FSR")


def study(segment, depth=3):
    looks, threads = segment["looks"], segment["threads"]
    total = 0.0
    work, alone = defaultdict(float), defaultdict(float)
    alone_at, work_at = defaultdict(Counter), defaultdict(Counter)
    waits = Counter()  # (where the Present thread waits, who works most meanwhile)
    label = lambda slot: threads.get(slot, {}).get("name") or f"thread {threads.get(slot, {}).get('id', slot)}"
    present = next((s for s, t in threads.items() if t["name"].startswith("(present)")), None)
    for (before, _, _), (now, _, seen) in zip(looks, looks[1:]):
        dt = now - before
        if dt <= 0:
            continue
        total += dt
        main = {s: min(ms, dt) for s, (ms, _) in seen.items() if not beside(label(s))}
        everybody = sum(main.values())
        for slot, ms in main.items():
            chain = seen[slot][1]
            where = place(segment["chains"].get(chain, []), depth) if chain is not None else "not looked at"
            only = max(0.0, ms - (everybody - ms))
            work[slot] += ms
            alone[slot] += only
            alone_at[slot][where] += only
            work_at[slot][where] += ms
        if present in seen and main.get(present, 0) < dt / 2:
            others = {s: ms for s, ms in main.items() if s != present}
            best = max(others, key=others.get) if others and max(others.values()) > 0.25 * dt else None
            chain = segment["chains"].get(seen[present][1], [])
            waits[(place(chain, depth), label(best) if best is not None else "nobody")] += dt
    return dict(total=total, work=work, alone=alone, alone_at=alone_at, work_at=work_at, waits=waits, label=label)


def report(segment, depth):
    r = study(segment, depth)
    total = r["total"]
    if not total:
        return
    print(f"\n=== segment {segment['start']}: {total / 1000:.1f} s, {len(segment['looks'])} looks, "
          f"one every {total / max(1, len(segment['looks']) - 1):.2f} ms")
    for slot in sorted(r["work"], key=r["work"].get, reverse=True)[:7]:
        print(f"{r['label'](slot):32} works {100 * r['work'][slot] / total:5.1f} %   surely alone {100 * r['alone'][slot] / total:5.1f} %")
        for title, table in (("alone", r["alone_at"][slot]), ("work", r["work_at"][slot])):
            for where, ms in table.most_common(6 if title == "alone" else 4):
                if ms > 0.005 * total:
                    print(f"    {title:5} {100 * ms / total:5.1f} %  {where}")
    print("the Present thread waits (share of the time, where, who works most meanwhile):")
    for (where, who), ms in r["waits"].most_common(12):
        print(f"    {100 * ms / total:5.1f} %  {who:28} {where}")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("file")
    parser.add_argument("--segment", type=int, help="only this one, from 1")
    parser.add_argument("--depth", type=int, default=3)
    parser.add_argument("--image", nargs="+", default=[])
    args = parser.parse_args(argv)
    with open(args.file, encoding="utf-8", errors="replace") as f:
        segments = parse(f)
    rename(segments, args.image)
    for i, segment in enumerate(segments, 1):
        if args.segment in (None, i):
            report(segment, args.depth)
    return 0


if __name__ == "__main__":
    sys.exit(main())
