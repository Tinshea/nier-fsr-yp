"""Observe une partie jouée à la main : touches du jeu (avec l'heure) et captures réduites.

Usage : python tools/trial/watch.py <dossier de sortie> [minutes]   (s'arrête aussi si le fichier « stop » apparaît)

Ne note que les touches de jeu listées plus bas, et seulement quand la fenêtre de NAMS est au premier plan.
Rien n'est envoyé au jeu ; les fichiers restent dans le dossier de sortie.
"""
import ctypes
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import gamectl  # noqa: E402

KEYS = {'w': 0x57, 'a': 0x41, 's': 0x53, 'd': 0x44, 'e': 0x45, 'q': 0x51, 'f': 0x46, 'r': 0x52, 'space': 0x20,
        'shift': 0x10, 'ctrl': 0x11, 'enter': 0x0D, 'esc': 0x1B, 'tab': 0x09, 'up': 0x26, 'down': 0x28,
        'left': 0x25, 'right': 0x27, 'souris-gauche': 0x01, 'souris-droite': 0x02, 'souris-milieu': 0x04}


def main():
    out = pathlib.Path(sys.argv[1])
    out.mkdir(parents=True, exist_ok=True)
    stop = out / 'stop'
    stop.unlink(missing_ok=True)
    minutes = float(sys.argv[2]) if len(sys.argv) > 2 else 15
    state = {name: False for name in KEYS}
    start = time.time()
    last_shot = 0.0
    shots = 0
    with open(out / 'touches.txt', 'w', encoding='utf-8') as log:
        while time.time() - start < minutes * 60 and not stop.exists():
            time.sleep(0.02)
            try:
                focused = gamectl.user32.GetForegroundWindow() == gamectl.game_window()
            except SystemExit:
                focused = False
            now = time.time() - start
            if not focused:
                for name in KEYS:
                    state[name] = False
                continue
            for name, vk in KEYS.items():
                down = bool(gamectl.user32.GetAsyncKeyState(vk) & 0x8000)
                if down != state[name]:
                    state[name] = down
                    log.write(f'{now:8.2f} s  {name} {"enfoncée" if down else "relâchée"}\n')
                    log.flush()
            if now - last_shot >= 3:
                last_shot = now
                shots += 1
                gamectl.shot(str(out / f'vue_{shots:03d}_{int(now):04d}s.png'), 4)
    print(f'{shots} captures, touches dans {out / "touches.txt"}')


if __name__ == '__main__':
    main()
