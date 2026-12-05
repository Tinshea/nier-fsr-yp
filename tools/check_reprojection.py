"""Vérifie la matrice caméra : reprojette l'image 2 dans l'image 1 avec la profondeur.

Usage : python tools/check_reprojection.py <dossier du relevé> <numéro de relevé>

Il faut nier_fsr_cb_N.bin et les copies nier_fsr_dump_N_f1_* / f2_*. Pour chaque pixel échantillonné
de l'image 2, on calcule sa position dans l'image 1 puis on compare les couleurs. Avec la bonne
matrice, l'écart est bien plus faible qu'en supposant l'image immobile. Les objets animés ne sont pas
expliqués par la caméra, d'où l'usage de la médiane.
"""
import array
import collections
import math
import pathlib
import struct
import sys

from find_camera import is_view_projection, records

STEP = 8
SCENE_M00 = 1.2063  # champ de la caméra de scène, constaté sur les relevés


def load(path):
    data = path.read_bytes()
    head, _, body = data.partition(b"\n")
    _, _format, width, height, pitch = (int(v) if v != b"NFSR" else 0 for v in head.split())
    return width, height, pitch // 4, array.array("I", body + b"\0" * (-len(body) % 4))


def small_float(bits, mantissa_bits):
    exponent, mantissa = bits >> mantissa_bits, bits & ((1 << mantissa_bits) - 1)
    if exponent == 0:
        return mantissa / (1 << mantissa_bits) * 2.0 ** -14
    return (1 + mantissa / (1 << mantissa_bits)) * 2.0 ** (min(exponent, 30) - 15)


GREEN = [small_float(v, 6) for v in range(2048)]
GREEN = [(v / (1 + v)) ** (1 / 2.2) * 255 for v in GREEN]  # comme à l'écran, sur 0..255


def luminance(color, x, y):
    """Canal vert, interpolé entre les quatre pixels voisins."""
    width, height, pitch, pixels = color
    x = min(max(x - 0.5, 0.0), width - 1.001)
    y = min(max(y - 0.5, 0.0), height - 1.001)
    ix, iy = int(x), int(y)
    fx, fy = x - ix, y - iy
    i = iy * pitch + ix
    a, b = GREEN[(pixels[i] >> 11) & 0x7FF], GREEN[(pixels[i + 1] >> 11) & 0x7FF]
    c, d = GREEN[(pixels[i + pitch] >> 11) & 0x7FF], GREEN[(pixels[i + pitch + 1] >> 11) & 0x7FF]
    return (a * (1 - fx) + b * fx) * (1 - fy) + (c * (1 - fx) + d * fx) * fy


def inverse(m):
    rows = [list(m[4 * i:4 * i + 4]) + [float(i == j) for j in range(4)] for i in range(4)]
    for column in range(4):
        pivot = max(range(column, 4), key=lambda r: abs(rows[r][column]))
        rows[column], rows[pivot] = rows[pivot], rows[column]
        scale = rows[column][column]
        rows[column] = [v / scale for v in rows[column]]
        for r in range(4):
            if r != column:
                factor = rows[r][column]
                rows[r] = [v - factor * p for v, p in zip(rows[r], rows[column])]
    return [v for row in rows for v in row[4:]]


def multiply(a, b):
    return [sum(a[4 * i + k] * b[4 * k + j] for k in range(4)) for i in range(4) for j in range(4)]


def cameras(path):
    """Matrices de scène les plus utilisées, par image."""
    found = collections.defaultdict(collections.Counter)
    for frame, _kind, _root, data, _context in records(path):
        for offset in range(0, len(data) - 63, 16):
            m = struct.unpack_from("<16f", data, offset)
            if not all(math.isfinite(v) and abs(v) < 1e7 for v in m) or not is_view_projection(m, 16 / 9):
                continue
            # Une vraie rotation de caméra : on écarte la projection seule et les matrices d'objet.
            if abs(math.sqrt(sum(v * v for v in m[0:3])) - SCENE_M00) < 2e-3 and abs(m[1]) + abs(m[3]) > 1e-3:
                found[frame][m] += 1
    return {frame: counter.most_common(4) for frame, counter in found.items()}


def errors(current, previous, depth, transform):
    width, height, pitch, values = depth
    moved, still, shift = [], [], []
    for y in range(STEP // 2, height, STEP):
        for x in range(STEP // 2, width, STEP):
            z = (values[y * pitch + x] & 0xFFFFFF) / 0xFFFFFF
            u, v = (x + 0.5) / width, (y + 0.5) / height
            source = (2 * u - 1, 1 - 2 * v, z, 1.0)
            clip = [sum(transform[4 * i + k] * source[k] for k in range(4)) for i in range(4)]
            if clip[3] <= 0:
                continue
            px = (clip[0] / clip[3] + 1) / 2 * width
            py = (1 - clip[1] / clip[3]) / 2 * height
            if not (0 <= px < width and 0 <= py < height):
                continue
            here = luminance(current, x + 0.5, y + 0.5)
            moved.append(abs(here - luminance(previous, px, py)))
            still.append(abs(here - luminance(previous, x + 0.5, y + 0.5)))
            shift.append(math.hypot(px - x - 0.5, py - y - 0.5))
    return moved, still, shift


def summary(values):
    ordered = sorted(values)
    return f"moyenne {sum(ordered) / len(ordered):.3f}, médiane {ordered[len(ordered) // 2]:.3f}"


def main():
    if len(sys.argv) != 3:
        sys.exit(__doc__)
    folder, index = pathlib.Path(sys.argv[1]), sys.argv[2]
    prefix = f"nier_fsr_dump_{index}_"
    previous = load(folder / f"{prefix}f1_scene.raw")
    current = load(folder / f"{prefix}f2_scene.raw")
    depth = load(folder / f"{prefix}f2_depth.raw")
    found = cameras(folder / f"nier_fsr_cb_{index}.bin")
    results = []
    for now, now_count in found.get(2, []):
        for before, before_count in found.get(1, []):
            transform = multiply(before, inverse(now))
            moved, still, shift = errors(current, previous, depth, transform)
            if moved:
                results.append((sum(moved) / len(moved), now_count, before_count, moved, still, shift))
    if not results:
        sys.exit("aucune matrice de caméra pour les deux images")
    results.sort(key=lambda r: r[0])
    for _mean, now_count, before_count, moved, still, shift in results[:3]:
        ordered = sorted(shift)
        print(f"matrices vues {before_count} puis {now_count} fois, {len(moved)} points")
        print(f"  déplacement prédit : médiane {ordered[len(ordered) // 2]:.2f} px, max {ordered[-1]:.2f} px")
        print(f"  écart sans correction  : {summary(still)}")
        print(f"  écart avec la caméra   : {summary(moved)}")


if __name__ == "__main__":
    main()
