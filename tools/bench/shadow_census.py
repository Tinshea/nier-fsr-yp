"""How much of the shadow cascades is drawn for nothing? Reads the files of capture/shadow_census.

    python -I tools/bench/shadow_census.py shadowcensus_city.txt [...]

A draw can be skipped without changing the picture when no texel it touches is read. Two shaders read the atlas:
- the shadow mask takes, for a point on screen, the first cascade whose box holds it: cascade c is read over the
  camera's view, minus what lies in the box of cascade c - 1;
- the air scatter reads cascade c over the part of the view between the splits c - 1 and c.
Everything is compared on the square of the cascade, seen from the light, with a margin for the shadow filter and for a
cascade kept one frame while the camera moves.
"""
import sys
from dataclasses import dataclass, field

MARGINS = (0.02, 0.05, 0.10)  # share of the cascade's half width
MASK_BOX = 0.98  # the mask accepts a point up to 0.985 of the box
# The mask also reads a cascade beyond its own split, as long as the point is in its box. How far something is drawn on
# screen is not recorded: the view is followed to 5 times the last split (safe), and to the last split only (hopeful).
FARS = (5.0, 1.0)


@dataclass
class Draw:
    cascade: int
    shader: str
    kind: str  # s: static, i: instanced, k: skinned
    indices: int  # instances included
    key: str
    exact: tuple | None = None  # x0 x1 y0 y1 z0 z1, on the cascade's square
    loose: tuple | None = None
    why: str = ""


@dataclass
class Census:
    block: list = field(default_factory=list)
    view: list = field(default_factory=list)
    projection: list = field(default_factory=list)
    lights: dict = field(default_factory=dict)  # cascade -> list of matrices
    draws: list = field(default_factory=list)


def parse(text: str) -> Census:
    out = Census()
    ended = False
    for line in text.splitlines():
        words = line.split()
        if not words:
            continue
        if words[0] in ("block", "view", "projection"):
            setattr(out, words[0], [float(w) for w in words[1:]])
        elif words[0] == "light":
            out.lights.setdefault(int(words[1]), []).append([float(w) for w in words[2:]])
        elif words[0] == "draw":
            draw = Draw(int(words[1]), words[2], words[3], int(words[4]) * int(words[5]), words[6])
            if words[7] == "?":
                draw.why = " ".join(words[8:])
            else:
                box = [float(w) for w in words[7:]]
                draw.exact, draw.loose = tuple(box[:6]), tuple(box[6:12]) or None
            out.draws.append(draw)
        ended = words[0] == "end"
    if not ended or len(out.block) != 92 or len(out.view) != 16 or len(out.projection) != 16:
        raise ValueError("incomplete file")
    return out


def to_world(view: list, p: tuple) -> tuple:
    """Inverse of a rotation and a translation (rows, column vectors)."""
    q = [p[i] - view[i * 4 + 3] for i in range(3)]
    return tuple(sum(view[i * 4 + j] * q[i] for i in range(3)) for j in range(3))


def apply(rows: list, p: tuple) -> tuple:
    return tuple(sum(rows[i * 4 + j] * p[j] for j in range(3)) + rows[i * 4 + 3] for i in range(2))


def hull(points: list) -> list:
    points = sorted(set(points))

    def side(ordered):
        out = []
        for a in ordered:
            while len(out) > 1 and ((out[-1][0] - out[-2][0]) * (a[1] - out[-2][1])
                                    - (out[-1][1] - out[-2][1]) * (a[0] - out[-2][0])) <= 0:
                out.pop()
            out.append(a)
        return out[:-1]

    return side(points) + side(points[::-1])


def clip(polygon: list, rect: tuple) -> list:
    """Convex polygon cut to x0 x1 y0 y1."""
    x0, x1, y0, y1 = rect
    for axis, sign, limit in ((0, 1, x1), (0, -1, -x0), (1, 1, y1), (1, -1, -y0)):
        out = []
        for i, a in enumerate(polygon):
            b = polygon[i - 1]
            da, db = limit - sign * a[axis], limit - sign * b[axis]
            if (da >= 0) != (db >= 0):
                t = db / (db - da)
                out.append((b[0] + t * (a[0] - b[0]), b[1] + t * (a[1] - b[1])))
            if da >= 0:
                out.append(a)
        polygon = out
        if not polygon:
            break
    return polygon


def area(polygon: list) -> float:
    return abs(sum(polygon[i - 1][0] * p[1] - p[0] * polygon[i - 1][1] for i, p in enumerate(polygon))) / 2


class Regions:
    """What is read of each cascade."""

    def __init__(self, census: Census, far: float = FARS[0]):
        self.splits = census.block[:4]
        self.matrix = [census.block[(7 + 4 * c) * 4:(11 + 4 * c) * 4] for c in range(4)]
        tx, ty = 1 / census.projection[0], 1 / census.projection[5]

        def footprint(c, near, far):
            points = []
            for z in (near, far):
                for sx in (-1, 1):
                    for sy in (-1, 1):
                        points.append(apply(self.matrix[c], to_world(census.view, (sx * tx * z, sy * ty * z, -z))))
            return hull(points)

        self.whole = [footprint(c, 0.01, self.splits[3] * far) for c in range(4)]
        self.slices = [footprint(c, self.splits[c - 1] if c else 0.01, self.splits[c]) for c in range(4)]
        # Box of the nearer cascade on this one's square: same axes, another scale and centre.
        self.inner = [None] + [self._inner(c) for c in (1, 2, 3)]

    def _inner(self, c: int) -> tuple:
        near, here = self.matrix[c - 1], self.matrix[c]
        rect = []
        for axis in (0, 1):
            a, b = near[axis * 4:axis * 4 + 4], here[axis * 4:axis * 4 + 4]
            ratio = sum(x * y for x, y in zip(a[:3], b[:3])) / sum(x * x for x in a[:3])
            if any(abs(y - ratio * x) > 1e-3 * max(map(abs, b[:3])) for x, y in zip(a[:3], b[:3])):
                return (0, 0, 0, 0)  # not the same axes: nothing can be said
            ends = sorted((ratio * (s * MASK_BOX - a[3]) + b[3] for s in (-1, 1)))
            rect += ends
        return tuple(rect)

    def read_share(self, c: int) -> float:
        """Share of the square the mask or the scatter may read."""
        square = (-1, 1, -1, 1)
        seen = area(clip(self.whole[c], square))
        if c:
            seen -= area(clip(clip(self.whole[c], square), self.inner[c]))
            seen += area(clip(clip(self.slices[c], square), self.inner[c]))
        return seen / 4

    def needed(self, c: int, box: tuple, margin: float) -> bool:
        wide = (box[0] - margin, box[1] + margin, box[2] - margin, box[3] + margin)
        wide = (max(wide[0], -1), min(wide[1], 1), max(wide[2], -1), min(wide[3], 1))
        if wide[0] >= wide[1] or wide[2] >= wide[3]:
            return False  # outside the square
        if clip(self.slices[c], wide):
            return True
        if not clip(self.whole[c], wide):
            return False
        if c:
            i = self.inner[c]
            if wide[0] >= i[0] and wide[1] <= i[1] and wide[2] >= i[2] and wide[3] <= i[3]:
                return False  # the mask reads the nearer cascade there
        return True


def same_matrices(census: Census) -> list:
    """Largest difference, on the square, between the matrix of the draws and the one the readers use."""
    out = []
    for c in range(4):
        read = census.block[(7 + 4 * c) * 4:(11 + 4 * c) * 4]
        worst = 0.0
        for drawn in census.lights.get(c, []):
            size = max(abs(v) for v in read[:3])
            worst = max([worst] + [abs(drawn[i] - read[i]) / (1 if i % 4 == 3 else size) for i in range(8)])
        out.append(worst)
    return out


def report(name: str, census: Census) -> dict:
    print(f"== {name}: {len(census.draws)} draws, splits {', '.join('%g' % s for s in census.block[:4])} m")
    print("   matrices, draws against readers: " + ", ".join("%.4f" % d for d in same_matrices(census)))
    reasons = {}
    for d in census.draws:
        if d.why:
            reasons[(d.shader[:8], d.why)] = reasons.get((d.shader[:8], d.why), 0) + 1
    for (shader, why), n in sorted(reasons.items(), key=lambda r: -r[1])[:8]:
        print(f"   no box: {n} draws of {shader}, {why}")
    shares = {}
    for far in FARS:
        regions = Regions(census, far)
        print(f"   view followed to {far * census.block[3]:g} m; skipped: % of indices (draws), real vertices / box of the mesh")
        for c in range(4):
            draws = [d for d in census.draws if d.cascade == c]
            total = sum(d.indices for d in draws) or 1
            known = [d for d in draws if d.exact]
            cells = []
            for margin in MARGINS:
                cell = []
                for which in ("exact", "loose"):
                    gone = [d for d in known if getattr(d, which) and not regions.needed(c, getattr(d, which), margin)]
                    share = sum(d.indices for d in gone) / total
                    shares[(far, c, margin, which)] = share
                    cell.append(f"{100 * share:.0f} ({len(gone)})")
                cells.append(f"margin {margin:g}: " + " / ".join(cell))
            print(f"     c{c}: {len(draws)} draws, {total / 1e6:.2f} M indices, {100 * sum(d.indices for d in known) / total:.0f} % "
                  f"with a box, square read {100 * regions.read_share(c):.0f} %; " + ", ".join(cells))
    return shares


def main() -> int:
    if len(sys.argv) < 2:
        print(__doc__)
        return 2
    for path in sys.argv[1:]:
        with open(path, encoding="utf-8") as f:
            report(path, parse(f.read()))
    return 0


if __name__ == "__main__":
    sys.exit(main())
