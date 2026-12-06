"""Compare des rafales de captures PNG de gamectl (lignes sans filtre, RGB 8 bits) prises pendant que 2B court.

Zone : le centre de l'image, là où se tient 2B (caméra à la troisième personne). Par capture : netteté, moyenne du
gradient de luminance (horizontal et vertical). Un personnage étalé ou doublé a des bords plus doux. Le fond change
d'une capture à l'autre (2B court en tournant) : la mesure est grossière, seule la moyenne sur la rafale compte.
Usage : python -I tools/trial/ghost.py <préfixe> [<préfixe> ...]   (lit <préfixe>_*.png)
        python -I tools/trial/ghost.py --montage <sortie.png> <numéro> <préfixe> [<préfixe> ...]
          (recadre le centre de la capture <numéro> de chaque préfixe, côte à côte)
"""
import glob
import statistics
import struct
import sys
import zlib

sys.path.insert(0, __file__.rsplit('\\', 1)[0] if '\\' in __file__ else '.')
from trails import read_png  # noqa: E402


def box(width, height):
    return int(width * 0.30), int(width * 0.70), int(height * 0.25), int(height * 0.85)


def luma_rows(rows, x0, x1, y0, y1, step):
    out = []
    for y in range(y0, y1, step):
        row = rows[y]
        out.append([(row[3 * x] * 299 + row[3 * x + 1] * 587 + row[3 * x + 2] * 114) // 1000 for x in range(x0, x1, step)])
    return out


def sharpness(path):
    width, height, rows = read_png(path)
    x0, x1, y0, y1 = box(width, height)
    luma = luma_rows(rows, x0, x1, y0, y1, 2)
    total = 0.0
    count = 0
    for y in range(1, len(luma) - 1):
        row, above, below = luma[y], luma[y - 1], luma[y + 1]
        for x in range(1, len(row) - 1):
            total += abs(row[x + 1] - row[x - 1]) / 2 + abs(below[x] - above[x]) / 2
            count += 1
    return total / count


def write_png(path, width, height, rows):
    raw = b''.join(b'\x00' + bytes(r) for r in rows)

    def chunk(tag, body):
        return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body) & 0xFFFFFFFF)

    with open(path, 'wb') as f:
        f.write(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0)) +
                chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def montage(output, number, prefixes):
    crops = []
    for prefix in prefixes:
        files = sorted(glob.glob(prefix + '_*.png'))
        if len(files) < number:
            raise SystemExit(f'{prefix} : moins de {number} captures')
        width, height, rows = read_png(files[number - 1])
        x0, y0 = int(width * 0.35), int(height * 0.20)
        crops.append([bytes(r[3 * x0:3 * (x0 + 640)]) for r in rows[y0:y0 + 720]])
    out = [b''.join(c[y] for c in crops) for y in range(720)]
    write_png(output, 640 * len(crops), 720, out)
    print(output, ':', len(crops), 'recadrages de 640x720')


def main():
    args = sys.argv[1:]
    if args and args[0] == '--montage':
        montage(args[1], int(args[2]), args[3:])
        return
    for prefix in args:
        files = sorted(glob.glob(prefix + '_*.png'))
        if not files:
            print(prefix, ': aucune capture')
            continue
        values = [sharpness(f) for f in files]
        spread = statistics.pstdev(values) if len(values) > 1 else 0.0
        print(f'{prefix} : {len(files)} captures, netteté {statistics.mean(values):.2f} (écart-type {spread:.2f})')


if __name__ == '__main__':
    main()
