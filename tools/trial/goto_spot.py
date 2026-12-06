"""Marche du point d'accès du parc jusqu'au point de vue des feux d'artifice, en boucle fermée.

La position et la direction de la caméra viennent des lignes « trajet : » du journal du plugin (une par seconde).
Usage : python tools/trial/goto_spot.py <dossier des plugins> <sortie.png>
Ne touche au jeu qu'à travers gamectl, donc seulement si sa fenêtre est au premier plan.
"""
import datetime
import math
import pathlib
import re
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
GAMECTL = HERE.parent / 'gamectl.py'
LOG = pathlib.Path(sys.argv[1]) / 'nier_fsr.log'
OUT = sys.argv[2]
# Position et direction mesurées pendant que le joueur y était (x, y, z ; avant x, y, z).
TARGET = (646.7, 14.3, 375.6)
FINAL_FORWARD = (0.87, 0.18, -0.46)
LINE = re.compile(r'^(\d{4}-\d\d-\d\d \d\d:\d\d:\d\d\.\d+) trajet : caméra (\S+) (\S+) (\S+), regarde (\S+) (\S+) (\S+)')


def game(actions):
    result = subprocess.run([sys.executable, '-I', str(GAMECTL), actions], capture_output=True, text=True)
    if result.returncode:
        print(result.stdout + result.stderr)
        raise SystemExit(f'ARRÊT : {result.stdout.strip() or result.stderr.strip()}')


def latest(after):
    """Dernière ligne de trajet postérieure à `after` (datetime), attendue jusqu'à 4 s."""
    deadline = time.time() + 4
    while time.time() < deadline:
        text = LOG.read_bytes()[-6000:].decode('utf-8', errors='replace')
        for line in reversed(text.split('\n')):
            m = LINE.match(line.strip())
            if m:
                stamp = datetime.datetime.strptime(m.group(1), '%Y-%m-%d %H:%M:%S.%f')
                if stamp > after:
                    v = [float(x) for x in m.groups()[1:]]
                    return v[0:3], v[3:6], stamp
                break
        time.sleep(0.2)
    raise SystemExit('ARRÊT : plus de ligne de trajet dans le journal')


def yaw(f):
    return math.degrees(math.atan2(f[2], f[0]))


def wrap(a):
    return (a + 180) % 360 - 180


def observe():
    now = datetime.datetime.now()
    time.sleep(1.2)
    return latest(now)


def turn_to(target_yaw, target_pitch=None, tol=2.5):
    k_x, k_y = None, None  # degrés par pixel de souris (signés)
    for _ in range(14):
        pos, fwd, _ = observe()
        err = wrap(target_yaw - yaw(fwd))
        pitch = math.degrees(math.asin(max(-1, min(1, fwd[1]))))
        perr = 0 if target_pitch is None else target_pitch - pitch
        if abs(err) < tol and abs(perr) < tol:
            return pos, fwd
        dx = dy = 0
        if abs(err) >= tol:
            dx = int(err / k_x) if k_x else (120 if err > 0 else -120)
        if abs(perr) >= tol:
            dy = int(perr / k_y) if k_y else (60 if perr > 0 else -60)
        dx, dy = max(-900, min(900, dx)), max(-400, min(400, dy))
        game(f'focus; mouse {dx} {dy} 300')
        pos2, fwd2, _ = observe()
        if dx and abs(wrap(yaw(fwd2) - yaw(fwd))) > 0.3:
            k_x = wrap(yaw(fwd2) - yaw(fwd)) / dx
        pitch2 = math.degrees(math.asin(max(-1, min(1, fwd2[1]))))
        if dy and abs(pitch2 - pitch) > 0.3:
            k_y = (pitch2 - pitch) / dy
    return pos, fwd


def main():
    game('focus; sleep 1500')
    pos, fwd, _ = observe()
    print(f'départ : {pos} regarde {fwd}')
    speed = None
    for step in range(30):
        dx, dz = TARGET[0] - pos[0], TARGET[2] - pos[2]
        dist = math.hypot(dx, dz)
        print(f'étape {step} : à {dist:.1f} m de la cible')
        if dist < 1.2:
            break
        pos, fwd = turn_to(math.degrees(math.atan2(dz, dx)), 0.0, tol=6)
        hold = 700 if speed is None else int(max(250, min(1800, 1000 * 0.7 * dist / speed)))
        before = pos
        game(f'focus; hold w; sleep {hold}; release w')
        pos, fwd, _ = observe()
        moved = math.hypot(pos[0] - before[0], pos[2] - before[2])
        if moved > 0.3:
            speed = moved / (hold / 1000 + 0.3)
    pos, fwd = turn_to(yaw(FINAL_FORWARD), math.degrees(math.asin(FINAL_FORWARD[1])), tol=2.5)
    print(f'arrivée : {pos} regarde {fwd}')
    game(f'focus; sleep 3000; shot {OUT} full')


if __name__ == '__main__':
    main()
