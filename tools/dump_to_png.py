"""Convertit les copies de textures (nier_fsr_dump_*.raw) en PNG et affiche des statistiques.

Usage : python tools/dump_to_png.py <dossier des .raw> <dossier de sortie>
Sans dépendance (pas de numpy).
"""
import array
import bisect
import pathlib
import struct
import sys
import zlib

R11G11B10F, RGBA8, R32F, D24S8, R8 = 26, 28, 41, 45, 61


def write_png(path, width, height, rows):
    """rows : une suite d'octets RGB par ligne."""
    def chunk(tag, data):
        return struct.pack('>I', len(data)) + tag + data + struct.pack('>I', zlib.crc32(tag + data))

    raw = b''.join(b'\0' + row for row in rows)
    path.write_bytes(b'\x89PNG\r\n\x1a\n' + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
                     + chunk(b'IDAT', zlib.compress(raw, 6)) + chunk(b'IEND', b''))


def small_float(bits, mantissa_bits):
    exponent, mantissa = bits >> mantissa_bits, bits & ((1 << mantissa_bits) - 1)
    if exponent == 0:
        return mantissa / (1 << mantissa_bits) * 2.0 ** -14
    if exponent == 31:
        return 65504.0
    return (1 + mantissa / (1 << mantissa_bits)) * 2.0 ** (exponent - 15)


def display(value):
    """HDR -> 8 bits : compression x/(1+x) puis gamma."""
    return int((value / (1 + value)) ** (1 / 2.2) * 255 + 0.5)


def convert(path, output):
    data = path.read_bytes()
    head, _, body = data.partition(b'\n')
    _, fmt, width, height, pitch = head.split()
    fmt, width, height, pitch = int(fmt), int(width), int(height), int(pitch)
    lines = [body[y * pitch:y * pitch + width * 4] for y in range(height)]

    if fmt == R8:
        # Masque réactif : 0 = pas réactif, 255 = réactif. Affiché tel quel.
        values = [line[:width] for line in (body[y * pitch:y * pitch + pitch] for y in range(height))]
        flat = b''.join(values)
        hist = [0] * 5
        for v in flat:
            hist[0 if v == 0 else 1 if v < 64 else 2 if v < 128 else 3 if v < 224 else 4] += 1
        total = len(flat)
        print(f'{path.name} : {width}x{height} R8, max {max(flat)}, nul {hist[0] / total:.2%}, 1..63 {hist[1] / total:.2%}, '
              f'64..127 {hist[2] / total:.2%}, 128..223 {hist[3] / total:.2%}, 224..255 {hist[4] / total:.2%}')
        rows = []
        for line in values:
            row = bytearray(width * 3)
            row[0::3] = row[1::3] = row[2::3] = line
            rows.append(bytes(row))
    elif fmt == RGBA8:
        # Vitesse : neutre à 0.5. On amplifie l'écart pour le rendre visible.
        red = [v for line in lines for v in line[0::4]]
        green = [v for line in lines for v in line[1::4]]
        deviation = max(max(abs(v - 127.5) for v in (min(c), max(c))) for c in (red, green))
        gain = 127.0 / deviation if deviation > 1 else 1.0
        moving = sum(1 for r, g in zip(red, green) if abs(r - 127.5) > 1 or abs(g - 127.5) > 1) / len(red)
        print(f'{path.name} : {width}x{height} RGBA8, R {min(red)}..{max(red)}, G {min(green)}..{max(green)}, '
              f'B {min(body[2::4])}..{max(body[2::4])}, A {min(body[3::4])}..{max(body[3::4])}, '
              f'{moving:.1%} de pixels en mouvement, gain d\'affichage x{gain:.1f}')
        lut = bytes(max(0, min(255, int(127.5 + (v - 127.5) * gain + 0.5))) for v in range(256))
        rows = []
        for line in lines:
            row = bytearray(width * 3)
            row[0::3] = line[0::4].translate(lut)
            row[1::3] = line[1::4].translate(lut)
            row[2::3] = bytes([128]) * width
            rows.append(bytes(row))
    elif fmt in (R32F, D24S8):
        if fmt == R32F:
            values = [array.array('f', line) for line in lines]
        else:
            values = [array.array('f', [(v & 0xFFFFFF) / 0xFFFFFF for v in array.array('I', line)]) for line in lines]
        sample = sorted(v for line in values[::4] for v in line[::4])
        print(f'{path.name} : {width}x{height}, min {sample[0]:.6f}, médiane {sample[len(sample) // 2]:.6f}, '
              f'max {sample[-1]:.6f}, centre de l\'image {values[height // 2][width // 2]:.6f}')
        # Égalisation : le gris suit le rang de la valeur, les détails restent visibles.
        steps = [sample[i * (len(sample) - 1) // 255] for i in range(256)]
        rows = []
        for line in values:
            row = bytearray(width * 3)
            gray = bytes(min(255, bisect.bisect_left(steps, v)) for v in line)
            row[0::3] = row[1::3] = row[2::3] = gray
            rows.append(bytes(row))
    elif fmt == R11G11B10F:
        eleven = bytes(display(small_float(v, 6)) for v in range(2048))
        ten = bytes(display(small_float(v, 5)) for v in range(1024))
        rows = []
        for line in lines:
            pixels = array.array('I', line)
            row = bytearray(width * 3)
            row[0::3] = bytes(eleven[v & 0x7FF] for v in pixels)
            row[1::3] = bytes(eleven[(v >> 11) & 0x7FF] for v in pixels)
            row[2::3] = bytes(ten[v >> 22] for v in pixels)
            rows.append(bytes(row))
        print(f'{path.name} : {width}x{height} R11G11B10F')
    else:
        print(f'{path.name} : format {fmt} non pris en charge')
        return
    write_png(output / (path.stem + '.png'), width, height, rows)


def main():
    source, output = pathlib.Path(sys.argv[1]), pathlib.Path(sys.argv[2])
    output.mkdir(parents=True, exist_ok=True)
    for path in sorted(source.glob('nier_fsr_dump_*.raw')):
        convert(path, output)


if __name__ == '__main__':
    main()
