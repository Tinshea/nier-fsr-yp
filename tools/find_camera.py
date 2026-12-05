"""Cherche les matrices vue x projection de la caméra dans un relevé nier_fsr_cb_N.bin.

Usage : python tools/find_camera.py nier_fsr_cb_1.bin

Matrice rangée par lignes, vecteur colonne : clip = M * monde. La ligne 3 est la direction de visée
(unitaire), les lignes 0 et 1 lui sont orthogonales et leurs longueurs sont dans le rapport 16:9.
Les blocs relevés font 4 Kio : ils débordent sur des constantes voisines, parfois périmées.
"""
import collections
import math
import pathlib
import struct
import sys


def records(path):
    data = pathlib.Path(path).read_bytes()
    position = 0
    while position < len(data):
        end = data.index(b"\n", position)
        frame, kind, root, _address, length, context = data[position:end].decode("utf-8", "replace").split("\t", 5)
        position = end + 1
        yield int(frame), kind, int(root), data[position:position + int(length)], context
        position += int(length)


def dot(a, b):
    return sum(x * y for x, y in zip(a, b))


def is_view_projection(m, aspect):
    rows = [m[0:3], m[4:7], m[8:11], m[12:15]]
    lengths = [math.sqrt(dot(r, r)) for r in rows]
    a, b, c, w = rows
    na, nb, nc, nw = lengths
    if not 0.3 < na < 6 or abs(nw - 1) > 2e-3 or nc < 1e-6:
        return False
    if abs(nb / na - aspect) > 0.004:
        return False
    if max(abs(dot(a, b)) / (na * nb), abs(dot(a, w)) / na, abs(dot(b, w)) / nb) > 2e-3:
        return False
    # La ligne de profondeur est parallèle à la direction de visée.
    return abs(abs(dot(c, w)) / nc - 1) <= 1e-3


def main():
    if len(sys.argv) != 2:
        sys.exit(__doc__)
    found = collections.defaultdict(list)
    for frame, kind, root, data, context in records(sys.argv[1]):
        for offset in range(0, len(data) - 63, 16):
            m = struct.unpack_from("<16f", data, offset)
            if all(math.isfinite(v) and abs(v) < 1e7 for v in m) and is_view_projection(m, 16 / 9):
                found[tuple(round(v, 4) for v in m)].append((frame, root, offset, context))
    for m, uses in sorted(found.items(), key=lambda item: -len(item[1]))[:8]:
        print(f"{len(uses)} fois, images {sorted({u[0] for u in uses})}, "
              f"(paramètre, décalage) {collections.Counter((u[1], u[2]) for u in uses).most_common(3)}")
        for i in range(4):
            print("    " + " ".join(f"{v:11.4f}" for v in m[4 * i:4 * i + 4]))


if __name__ == "__main__":
    main()
