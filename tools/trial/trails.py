"""Mesure de traînées sur une rafale de captures PNG de gamectl (lignes sans filtre, RGB 8 bits).

Zone : haut-centre de l'image, là où sont les feux d'artifice. Par capture :
  - surface lumineuse : part des pixels de luminance > 200 ;
  - netteté : moyenne, sur ces pixels lumineux, du gradient horizontal absolu (une étincelle nette a des bords
    raides, une traînée étalée en a de doux).
Usage : python -I tools/trial/trails.py <préfixe> [<préfixe> ...]   (lit <préfixe>_*.png)
"""
import glob
import statistics
import struct
import sys
import zlib


def read_png(path):
    data = open(path, 'rb').read()
    pos, idat, width, height = 8, b'', 0, 0
    while pos < len(data):
        size, tag = struct.unpack('>I4s', data[pos:pos + 8])
        body = data[pos + 8:pos + 8 + size]
        if tag == b'IHDR':
            width, height = struct.unpack('>II', body[:8])
        elif tag == b'IDAT':
            idat += body
        pos += 12 + size
    raw = zlib.decompress(idat)
    stride = width * 3 + 1
    rows = []
    for y in range(height):
        if raw[y * stride] != 0:
            raise SystemExit(f'{path} : filtre PNG {raw[y * stride]} non géré')
        rows.append(raw[y * stride + 1:(y + 1) * stride])
    return width, height, rows


def measure(path):
    width, height, rows = read_png(path)
    x0, x1, y0, y1 = int(width * 0.25), int(width * 0.75), 0, int(height * 0.35)
    bright = 0
    grad = 0.0
    total = (x1 - x0) * (y1 - y0)
    for y in range(y0, y1):
        row = rows[y]
        luma = [(row[3 * x] * 299 + row[3 * x + 1] * 587 + row[3 * x + 2] * 114) // 1000 for x in range(x0, x1)]
        for i, v in enumerate(luma):
            if v > 200:
                bright += 1
                if 0 < i < len(luma) - 1:
                    grad += abs(luma[i + 1] - luma[i - 1]) / 2
    return bright / total, (grad / bright if bright else 0.0)


def main():
    for prefix in sys.argv[1:]:
        files = sorted(glob.glob(prefix + '_*.png'))
        if not files:
            print(prefix, ': aucune capture')
            continue
        results = [measure(f) for f in files]
        area = [r[0] for r in results]
        sharp = [r[1] for r in results if r[0] > 0.0005]
        print(f'{prefix}: {len(files)} captures | surface lumineuse moyenne {100 * statistics.mean(area):.3f} %'
              f' (écart-type {100 * statistics.pstdev(area):.3f}) | netteté moyenne '
              + (f'{statistics.mean(sharp):.1f} sur {len(sharp)} captures avec étincelles' if sharp else 'sans étincelles'))


if __name__ == '__main__':
    main()
