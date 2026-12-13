"""How much does the game draw that is never seen? Reads the files of capture/hidden_census.

    python -I tools/bench/hidden_census.py hidden_show.txt [...] [--frames]

Every draw of the depth pre-pass and of the scene falls in one group:
- off screen: none of its triangles reaches the view;
- hidden: some do, but no pixel passes the depth test (something nearer was already there);
- covered: pre-pass only, some pixels passed, then the same object shows none in the scene pass (drawn too early);
- seen: at least one pixel.
The scene pass comes after the whole pre-pass, so an opaque draw without a pixel there is really invisible. The same
object is known in both passes by its indices and its matrix. Triangles facing away may or may not be counted as
reaching the view, depending on the graphics card: an object seen only from behind can move between the first two groups.
"""
import sys
from collections import defaultdict
from dataclasses import dataclass

GROUPS = ("off screen", "hidden", "covered", "seen")
PASSES = ("pre-pass", "scene, opaque", "scene, blended")
UNKNOWN = "0" * 16
PLAIN_PREPASS = "9197666cbe537b48"  # pre-pass pixel shader that discards nothing
SKIP_LEAST = 3000  # indices, as in src/fsr/hidden_skip.cpp


@dataclass
class Draw:
    stage: str
    vertex: str
    pixel: str
    indices: int  # instances included
    key: tuple
    readable: bool
    visible: int
    vertices: int
    primitives: int
    pixels: int


class Frame(list):
    """The draws of one frame, in order."""

    def __init__(self, time: str = ""):
        super().__init__()
        self.time = time


def parse(text: str) -> list["Frame"]:
    """The complete frames only."""
    frames, current = [], None
    for line in text.splitlines():
        words = line.split()
        if not words:
            continue
        if words[0] == "frame":
            current = Frame(words[5] if len(words) > 5 else "")
            if int(words[3]):
                print(f"warning: frame {words[1]}, {words[3]} draws not counted")
        elif words[0] == "end" and current is not None:
            frames.append(current)
            current = None
        elif words[0] in "ps" and current is not None and len(words) == 14:
            kind, vertex, pixel, _, _, blends, count, instances, mesh, world = words[:10]
            visible, vertices, primitives, pixels = map(int, words[10:])
            stage = PASSES[0] if kind == "p" else PASSES[2] if blends == "1" else PASSES[1]
            current.append(Draw(stage, vertex, pixel, int(count) * int(instances), (mesh, world, count, instances),
                                world != UNKNOWN, visible, vertices, primitives, pixels))
    return frames


def sort_frame(draws: list[Draw]) -> tuple[dict, int]:
    """(pass, group) -> draws, and the number of visible pre-pass draws whose object was not found in the scene."""
    seen = defaultdict(bool)
    for d in draws:
        if d.stage != PASSES[0] and d.readable:
            seen[d.key] |= d.visible > 0
    out, alone = defaultdict(list), 0
    for d in draws:
        if d.visible:
            group = "seen"
            if d.stage == PASSES[0]:
                if not d.readable or d.key not in seen:
                    alone += 1
                elif not seen[d.key]:
                    group = "covered"
        else:
            group = "hidden" if d.primitives else "off screen"
        out[(d.stage, group)].append(d)
    return out, alone


def skippable(draws: list[Draw]) -> tuple[int, int, int]:
    """What src/fsr/hidden_skip would leave out of the opaque scene: (draws, vertices, draws that were in fact seen).

    The last one must be 0. An object drawn twice in the pre-pass gets no answer.
    """
    answers = {}
    for d in draws:
        if d.stage == PASSES[0] and d.readable:
            answers[d.key] = None if d.key in answers else d
    count = vertices = wrong = 0
    for d in draws:
        answer = answers.get(d.key)
        if d.stage != PASSES[1] or d.indices < SKIP_LEAST or answer is None:
            continue
        if answer.visible == 0 and answer.pixel == PLAIN_PREPASS:
            count += 1
            vertices += d.vertices
            wrong += d.visible > 0
    return count, vertices, wrong


def report(name: str, frames: list[list[Draw]], each: bool = False) -> dict:
    """(pass, group) -> (share of draws, share of vertices), over all frames."""
    print(f"== {name}: {len(frames)} frames")
    shares = {}
    if not frames:
        return shares
    total, alone = defaultdict(list), 0
    for i, frame in enumerate(frames):
        groups, unmatched = sort_frame(frame)
        alone += unmatched
        for key, draws in groups.items():
            total[key] += draws
        if each:
            cells = []
            for stage in PASSES[:2]:
                count = [sum(d.vertices for d in groups[(stage, g)]) for g in GROUPS]
                whole = sum(count) or 1
                cells.append(f"{stage} " + " / ".join(f"{100 * c / whole:.0f}" for c in count))
            print(f"   frame {i} {frame.time}: vertices % ({' / '.join(GROUPS)}): " + "; ".join(cells))
    for stage in PASSES:
        everything = [d for g in GROUPS for d in total[(stage, g)]]
        if not everything:
            continue
        vertices = sum(d.vertices for d in everything) or 1
        print(f"   {stage}: {len(everything) / len(frames):.0f} draws, {vertices / len(frames) / 1e6:.2f} M vertices a frame")
        for g in GROUPS:
            draws = total[(stage, g)]
            if not draws:
                continue
            shares[(stage, g)] = (len(draws) / len(everything), sum(d.vertices for d in draws) / vertices)
            print(f"      {g:10}  {100 * shares[(stage, g)][0]:5.1f} % of draws  {100 * shares[(stage, g)][1]:5.1f} % of "
                  f"vertices  {sum(d.pixels for d in draws) / len(frames) / 1e6:6.2f} M pixels shaded")
    skips = [skippable(frame) for frame in frames]
    count, vertices, wrong = (sum(s[i] for s in skips) for i in range(3))
    opaque = sum(d.vertices for g in GROUPS for d in total[(PASSES[1], g)])
    if count:
        print(f"   hidden_skip would skip {count / len(frames):.0f} scene draws a frame, {100 * vertices / opaque:.1f} % of "
              f"the opaque vertices; {wrong} of {count} were in fact seen (must be 0)")
    if alone:
        print(f"   {alone / len(frames):.0f} seen pre-pass draws a frame without their object in the scene (counted as seen)")
    return shares


def main() -> int:
    paths = [a for a in sys.argv[1:] if not a.startswith("--")]
    if not paths:
        print(__doc__)
        return 2
    for path in paths:
        with open(path, encoding="utf-8") as f:
            report(path, parse(f.read()), "--frames" in sys.argv)
    return 0


if __name__ == "__main__":
    sys.exit(main())
