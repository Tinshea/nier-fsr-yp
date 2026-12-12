"""Which vertex shaders of the game place a vertex with three matrices and nothing else (no wind, no bones)?

    python -I tools/re/position_check.py <folder of .asm files> [...] [--only HASH ...]

Runs the instructions that SV_POSITION depends on, on random numbers, and compares with projection x view x world x
position: view = cb0[0..3], projection = cb0[4..7], world = cb11[0..3]. A shader passes only if nothing else is read
and ten random cases agree. Any instruction not known here makes it fail. Used for fsr/shadow_trim (view trim).
"""
import pathlib
import random
import re
import sys

OPERAND = re.compile(r"(-?)(\|?)(l\([^)]*\)|[a-z]+\d*(?:\[[^\]]+\])?)(?:\.([xyzw]+))?\|?$")
ALLOWED = {f"cb0[{i}]" for i in range(8)} | {f"cb11[{i}]" for i in range(4)} | {"v0"}


class Unsupported(Exception):
    pass


def split(text: str) -> list[str]:
    out, depth, word = [], 0, ""
    for c in text:
        depth += (c == "(") - (c == ")")
        if c == "," and depth == 0:
            out.append(word.strip())
            word = ""
        else:
            word += c
    return out + [word.strip()]


def operand(text: str, regs: dict, read: set) -> list:
    """Four (value, sources) pairs, swizzled."""
    m = OPERAND.match(text)
    if not m or m[2]:
        raise Unsupported(text)
    sign, _, name, swizzle = m.groups()
    if name.startswith("l("):
        values = [(float(v), frozenset()) for v in name[2:-1].split(",")]
        values = values * 4 if len(values) == 1 else values
    elif name in regs:
        values = regs[name]
    else:
        raise Unsupported(text)
    order = ["xyzw".index(c) for c in (swizzle or "xyzw")]
    order += [order[-1]] * (4 - len(order))
    return [(-values[i][0] if sign else values[i][0], values[i][1]) for i in order]


def run(lines: list[str], position: str, rng: random.Random):
    regs = {}
    for name in ALLOWED | {f"cb{b}[{i}]" for b in (1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 12) for i in range(64)}:
        regs[name] = [(rng.uniform(-2, 2), frozenset([name])) for _ in range(4)]
    for i in range(16):
        regs[f"v{i}"] = [(rng.uniform(-2, 2), frozenset([f"v{i}"])) for _ in range(4)]
    inputs = {name: [v for v, _ in regs[name]] for name in ALLOWED}
    unknown = [(float("nan"), frozenset(["unknown"]))] * 4
    for line in lines:
        op, _, rest = line.partition(" ")
        if op.startswith("dcl_") or op in ("ret", "nop") or not rest:
            continue
        args = split(rest)
        target = re.match(r"([ro]\d+)(?:\.([xyzw]+))?$", args[0])
        try:
            values = [operand(a, regs, set()) for a in args[1:]]
            joined = lambda *p: frozenset().union(*(x[1] for x in p))  # noqa: E731
            if op == "mov":
                result = values[0]
            elif op == "mul":
                result = [(a[0] * b[0], joined(a, b)) for a, b in zip(*values)]
            elif op == "add":
                result = [(a[0] + b[0], joined(a, b)) for a, b in zip(*values)]
            elif op == "mad":
                result = [(a[0] * b[0] + c[0], joined(a, b, c)) for a, b, c in zip(*values)]
            elif op in ("dp2", "dp3", "dp4"):
                n = int(op[2])
                pairs = list(zip(values[0][:n], values[1][:n]))
                result = [(sum(a[0] * b[0] for a, b in pairs), joined(*(x for p in pairs for x in p)))] * 4
            else:
                raise Unsupported(op)
        except Unsupported:
            result = unknown  # only matters if the position depends on it
        if op in ("if_nz", "if_z", "else", "endif", "loop", "endloop", "breakc_nz", "breakc_z", "switch"):
            raise Unsupported("branch")
        for word in args[:2] if op == "sincos" else args[:1]:
            target = re.match(r"([ro]\d+)(?:\.([xyzw]+))?$", word)
            if not target:
                continue
            kept = list(regs.get(target[1], unknown))
            for c in target[2] or "xyzw":
                kept["xyzw".index(c)] = (result if op != "sincos" else unknown)["xyzw".index(c)]
            regs[target[1]] = kept
    return regs.get(position, unknown), inputs


def check(text: str) -> str:
    """"" if the shader passes, or why not."""
    found = re.search(r"^dcl_output_siv (o\d+)\.xyzw, position", text, re.M)
    if "\nvs_" not in text or not found:
        return "not a vertex shader with a position"
    if re.search(r"^dcl_input_sgv|^dcl_indexableTemp|^dcl_constantbuffer .*dynamicIndexed", text, re.M):
        return "instances or indexed constants"
    lines = [x.strip() for x in text.split("\nvs_", 1)[1].splitlines()[1:] if x.strip() and not x.startswith("//")]
    rng = random.Random(1)
    for _ in range(10):
        try:
            out, given = run(lines, found[1], rng)
        except Unsupported as e:
            return f"unsupported: {e}"
        sources = frozenset().union(*(s for _, s in out))
        if not sources <= ALLOWED:
            return "position also reads " + ", ".join(sorted(sources - ALLOWED))
        point = given["v0"][:3] + [1.0]
        for matrix in ("cb11[%d]", "cb0[%d]"):
            point = [sum(a * b for a, b in zip(given[matrix % i], point)) for i in range(4)]
        point = [sum(a * b for a, b in zip(given["cb0[%d]" % (i + 4)], point)) for i in range(4)]
        if any(abs(a - b[0]) > 1e-9 * (1 + abs(a)) for a, b in zip(point, out)):
            return "another computation"
    return ""


def main() -> int:
    words = sys.argv[1:]
    only = words[words.index("--only") + 1:] if "--only" in words else []
    folders = words[:words.index("--only")] if "--only" in words else words
    if not folders:
        print(__doc__)
        return 2
    done = set()
    for folder in folders:
        for path in sorted(pathlib.Path(folder).glob("*.asm")):
            if path.stem in done or (only and path.stem not in only):
                continue
            done.add(path.stem)
            why = check(path.read_text(encoding="utf-8", errors="replace"))
            if only or not why:
                print(path.stem, why or "ok")
    for name in only:
        if name not in done:
            print(name, "not found")
    return 0


if __name__ == "__main__":
    sys.exit(main())
