"""Calibre le décodage de la vitesse des objets du jeu (P4, SPEC point 3).

Usage : python -I tools/calibrate_velocity.py <dossier du relevé> <numéro de relevé> [<numéro> ...]

Il faut les copies nier_fsr_dump_N_f1_* / f2_* de deux images successives (scène R11G11B10F 2560x1440 et vitesse
RGBA8 1280x720), prises avec la variante corrigée de la vitesse (nier_fsr_p4.flag).

Pour chaque texel de la vitesse de l'image 2 qui s'écarte du neutre (128) de plus d'un octet, on décode
    d = (octet - 128) / 255 / 20          (NDC, courante moins précédente, y vers le haut)
    m = (-d.x * W / 2, +d.y * H / 2)      = « précédente moins courante » en pixels de la scène
puis, pour plusieurs facteurs k, on compare un bloc de 13x13 pixels de l'image 2 au bloc de l'image 1 décalé de
k x m. Le bon facteur donne l'écart moyen le plus faible : k = 1 si le décodage est exact, k = 0 pour une image
immobile, k < 0 si le signe est inversé. Le signe de chaque axe est aussi testé séparément.
Limites : un seul relevé en course ; les membres de 2B bougent différemment du corps ; le minimum est peu marqué.
"""
import math
import pathlib
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from check_reprojection import GREEN, load  # noqa: E402

HALF = 6
FACTORS = (-2.0, -1.5, -1.0, -0.5, 0.0, 0.5, 1.0, 1.5, 2.0)
SAMPLES = 1200


def load_velocity(path):
    data = path.read_bytes()
    head, _, body = data.partition(b"\n")
    _, _format, width, height, pitch = (int(v) if v != b"NFSR" else 0 for v in head.split())
    return width, height, pitch, body


def object_pixels(velocity, scene_width, scene_height):
    """Texels hors neutre : (x, y du centre en pixels de la scène, mouvement décodé x, y en pixels)."""
    width, height, pitch, body = velocity
    found = []
    for j in range(height):
        row = j * pitch
        for i in range(width):
            r, g = body[row + 4 * i], body[row + 4 * i + 1]
            if abs(r - 128) <= 1 and abs(g - 128) <= 1:
                continue
            dx, dy = (r - 128) / 255 / 20, (g - 128) / 255 / 20
            found.append(((i + 0.5) * scene_width / width, (j + 0.5) * scene_height / height,
                          -dx * scene_width / 2, dy * scene_height / 2))
    return found


def grey(scene):
    """Luminance entière (canal vert, 0..255) de chaque pixel de la scène."""
    width, height, pitch, pixels = scene
    return [[int(GREEN[(pixels[y * pitch + x] >> 11) & 0x7FF]) for x in range(width)] for y in range(height)]


def mean_error(texels, now, before, width, height, fx, fy):
    """Écart moyen par pixel entre les blocs de l'image 2 et ceux de l'image 1 décalés de (fx x mx, fy x my)."""
    total, count = 0.0, 0
    for x, y, mx, my in texels:
        cx, cy = int(x), int(y)
        ux, uy = int(round(fx * mx)), int(round(fy * my))
        if not (HALF <= cx < width - HALF and HALF <= cy < height - HALF and
                HALF <= cx + ux < width - HALF and HALF <= cy + uy < height - HALF):
            continue
        s = 0
        for j in range(-HALF, HALF + 1):
            a = now[cy + j][cx - HALF:cx + HALF + 1]
            b = before[cy + uy + j][cx + ux - HALF:cx + ux + HALF + 1]
            s += sum(abs(p - q) for p, q in zip(a, b))
        total += s / (2 * HALF + 1) ** 2
        count += 1
    return (total / count if count else float("nan")), count


def main():
    if len(sys.argv) < 3:
        sys.exit(__doc__)
    folder = pathlib.Path(sys.argv[1])
    for index in sys.argv[2:]:
        prefix = f"nier_fsr_dump_{index}_"
        previous = load(folder / f"{prefix}f1_scene.raw")
        current = load(folder / f"{prefix}f2_scene.raw")
        velocity = load_velocity(folder / f"{prefix}f2_velocity.raw")
        pixels = object_pixels(velocity, current[0], current[1])
        print(f"relevé {index} : {len(pixels)} texels de vitesse hors neutre")
        now, before = grey(current), grey(previous)
        for low in (3.0, 8.0):
            moving = [q for q in pixels if math.hypot(q[2], q[3]) >= low]
            if len(moving) < 100:
                print(f"  mouvement décodé >= {low:.0f} px : {len(moving)} texels, trop peu pour conclure")
                continue
            sample = moving[::max(1, len(moving) // SAMPLES)]
            print(f"  mouvement décodé >= {low:.0f} px : {len(sample)} texels")
            print("    k      " + "".join(f"{k:>8}" for k in FACTORS))
            row = [mean_error(sample, now, before, current[0], current[1], k, k)[0] for k in FACTORS]
            print("    écart  " + "".join(f"{v:>8.2f}" for v in row))
            if low == 3.0:
                for label, fx, fy in (("x et y comme décodés", 1, 1), ("y inversé", 1, -1), ("x inversé", -1, 1),
                                      ("x et y inversés", -1, -1)):
                    value, count = mean_error(sample, now, before, current[0], current[1], fx, fy)
                    print(f"    k = 1, {label} : {value:.2f} sur {count} texels")


if __name__ == "__main__":
    main()
