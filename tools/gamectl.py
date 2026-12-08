"""Pilote la fenêtre du jeu pour les tests (clavier, souris, capture de la fenêtre).

Usage : python tools/gamectl.py "<action>; <action>; ..."
  focus                      met le jeu au premier plan
  shot <fichier.png> [full]  capture la fenêtre du jeu, réduite de moitié sauf avec full
  tap <touche>               appui bref
  hold <touche> / release <touche>
  mouse <dx> <dy> <ms>       mouvement relatif étalé sur la durée
  click                      clic gauche
  flag <dossier>             demande un relevé au plugin (nier_fsr_capture.flag)
  bench <segment> <dossier>  début d'un segment de benchmark ; benchend <dossier> pour le terminer
  sleep <ms>

Sécurité : aucune entrée ni capture si la fenêtre au premier plan n'est pas celle de NAMS.
"""
import ctypes
import ctypes.wintypes as wt
import pathlib
import struct
import subprocess
import sys
import time
import zlib

user32 = ctypes.WinDLL('user32', use_last_error=True)
gdi32 = ctypes.WinDLL('gdi32')
user32.SetProcessDPIAware()
for function, restype in ((user32.GetForegroundWindow, wt.HWND), (user32.GetDC, wt.HDC),
                          (gdi32.CreateCompatibleDC, wt.HDC), (gdi32.CreateCompatibleBitmap, wt.HBITMAP),
                          (gdi32.SelectObject, wt.HGDIOBJ)):
    function.restype = restype
gdi32.CreateCompatibleDC.argtypes = [wt.HDC]
gdi32.CreateCompatibleBitmap.argtypes = [wt.HDC, ctypes.c_int, ctypes.c_int]
gdi32.SelectObject.argtypes = [wt.HDC, wt.HGDIOBJ]
gdi32.StretchBlt.argtypes = [wt.HDC] + [ctypes.c_int] * 4 + [wt.HDC] + [ctypes.c_int] * 4 + [wt.DWORD]
gdi32.GetDIBits.argtypes = [wt.HDC, wt.HBITMAP, wt.UINT, wt.UINT, ctypes.c_void_p, ctypes.c_void_p, wt.UINT]
gdi32.SetStretchBltMode.argtypes = [wt.HDC, ctypes.c_int]
gdi32.DeleteObject.argtypes = [wt.HGDIOBJ]
gdi32.DeleteDC.argtypes = [wt.HDC]
user32.ReleaseDC.argtypes = [wt.HWND, wt.HDC]

SCAN = {'w': 0x11, 'a': 0x1E, 's': 0x1F, 'd': 0x20, 'e': 0x12, 'q': 0x10, 'f': 0x21, 'enter': 0x1C, 'esc': 0x01,
        'space': 0x39, 'tab': 0x0F, 'backspace': 0x0E, 'up': 0x148, 'down': 0x150, 'left': 0x14B, 'right': 0x14D,
        'alt': 0x38, 'home': 0x147, 'ctrl': 0x1D, 'f1': 0x3B, 'f7': 0x41, 'f8': 0x42, 'f10': 0x44, 'shift': 0x2A, 'r': 0x13, 'c': 0x2E,
        'v': 0x2F, 'g': 0x22, 'lmb': 0x201, 'rmb': 0x202, 'mmb': 0x203}  # 0x200 + bouton de souris


class MouseInput(ctypes.Structure):
    _fields_ = [('dx', wt.LONG), ('dy', wt.LONG), ('data', wt.DWORD), ('flags', wt.DWORD), ('time', wt.DWORD),
                ('extra', ctypes.c_size_t)]


class KeyInput(ctypes.Structure):
    _fields_ = [('vk', wt.WORD), ('scan', wt.WORD), ('flags', wt.DWORD), ('time', wt.DWORD),
                ('extra', ctypes.c_size_t)]


class _Union(ctypes.Union):
    _fields_ = [('mouse', MouseInput), ('key', KeyInput)]


class Input(ctypes.Structure):
    _fields_ = [('type', wt.DWORD), ('u', _Union)]


def send(item):
    if user32.SendInput(1, ctypes.byref(item), ctypes.sizeof(item)) != 1:
        raise OSError(f'SendInput refusé ({ctypes.get_last_error()})')


def key(name, up):
    code = SCAN[name]
    if code & 0x200:
        mouse(0, 0, ((0x2, 0x4), (0x8, 0x10), (0x20, 0x40))[(code & 0xFF) - 1][1 if up else 0])
        return
    flags = 0x8 | (0x1 if code > 0xFF else 0) | (0x2 if up else 0)
    send(Input(1, _Union(key=KeyInput(0, code & 0xFF, flags, 0, 0))))


def mouse(dx, dy, flags):
    send(Input(0, _Union(mouse=MouseInput(dx, dy, 0, flags, 0, 0))))


def game_pid():
    out = subprocess.run(['tasklist', '/fi', 'imagename eq NAMS.exe', '/fo', 'csv', '/nh'], capture_output=True,
                         text=True).stdout
    if 'NAMS.exe' not in out:
        raise SystemExit('le jeu n\'est pas lancé')
    return int(out.split('","')[1])


PID = game_pid()


def window_pid(window):
    pid = wt.DWORD()
    user32.GetWindowThreadProcessId(window, ctypes.byref(pid))
    return pid.value


def game_window():
    found = []

    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def visit(window, _):
        rect = wt.RECT()
        user32.GetClientRect(window, ctypes.byref(rect))
        if window_pid(window) == PID and user32.IsWindowVisible(window) and rect.right >= 640:
            found.append((rect.right * rect.bottom, window))
        return True

    user32.EnumWindows(visit, 0)
    if not found:
        raise SystemExit('fenêtre du jeu introuvable')
    return max(found)[1]


def process_name(pid):
    """Nom du programme seul (jamais le titre de la fenêtre, qui peut contenir des données privées)."""
    out = subprocess.run(['tasklist', '/fi', f'pid eq {pid}', '/fo', 'csv', '/nh'], capture_output=True, text=True,
                         errors='replace').stdout
    return out.split('","')[0].strip('"\r\n') or 'inconnu'


def require_focus():
    other = window_pid(user32.GetForegroundWindow())
    if other != PID:
        raise SystemExit(f'ARRÊT : le jeu n\'est plus au premier plan (devant : {process_name(other)})')


def restore_minimized():
    """Un jeu en plein écran se réduit en perdant le premier plan."""
    @ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    def visit(window, _):
        if window_pid(window) == PID and user32.IsWindowVisible(window) and user32.IsIconic(window):
            user32.ShowWindow(window, 9)
            time.sleep(1.0)
        return True

    user32.EnumWindows(visit, 0)


def focus():
    restore_minimized()
    window = game_window()
    if window_pid(user32.GetForegroundWindow()) != PID:
        # Windows n'autorise le changement de premier plan qu'après une entrée du processus appelant.
        key('alt', False)
        key('alt', True)
        user32.ShowWindow(window, 9)
        user32.SetForegroundWindow(window)
        time.sleep(0.5)
    require_focus()


def shot(path, scale=2):
    require_focus()
    window = game_window()
    rect, origin = wt.RECT(), wt.POINT()
    user32.GetClientRect(window, ctypes.byref(rect))
    user32.ClientToScreen(window, ctypes.byref(origin))
    width, height = rect.right // scale, rect.bottom // scale
    screen = user32.GetDC(None)
    memory = gdi32.CreateCompatibleDC(screen)
    bitmap = gdi32.CreateCompatibleBitmap(screen, width, height)
    gdi32.SelectObject(memory, bitmap)
    gdi32.SetStretchBltMode(memory, 4)
    gdi32.StretchBlt(memory, 0, 0, width, height, screen, origin.x, origin.y, rect.right, rect.bottom, 0x00CC0020)
    header = struct.pack('<IiiHHIIiiII', 40, width, -height, 1, 32, 0, 0, 0, 0, 0, 0)
    info = ctypes.create_string_buffer(header, 1064)
    pixels = ctypes.create_string_buffer(width * height * 4)
    gdi32.GetDIBits(memory, bitmap, 0, height, pixels, info, 0)
    gdi32.DeleteObject(bitmap)
    gdi32.DeleteDC(memory)
    user32.ReleaseDC(None, screen)
    data = pixels.raw
    rows = []
    for y in range(height):
        line = data[y * width * 4:(y + 1) * width * 4]
        row = bytearray(width * 3)
        row[0::3], row[1::3], row[2::3] = line[2::4], line[1::4], line[0::4]
        rows.append(b'\0' + bytes(row))

    def chunk(tag, body):
        return struct.pack('>I', len(body)) + tag + body + struct.pack('>I', zlib.crc32(tag + body))

    pathlib.Path(path).write_bytes(b'\x89PNG\r\n\x1a\n'
                                   + chunk(b'IHDR', struct.pack('>IIBBBBB', width, height, 8, 2, 0, 0, 0))
                                   + chunk(b'IDAT', zlib.compress(b''.join(rows), 6)) + chunk(b'IEND', b''))


def main():
    held = set()
    try:
        for action in filter(None, (part.strip() for part in sys.argv[1].split(';'))):
            verb, *args = action.split()
            if verb == 'focus':
                focus()
            elif verb == 'sleep':
                time.sleep(int(args[0]) / 1000)
            elif verb == 'shot':
                shot(args[0], 1 if args[1:] == ['full'] else 2)
            elif verb == 'bench':
                # bench <segment> <dossier des plugins> : le plugin mesure tant que le fichier existe.
                (pathlib.Path(' '.join(args[1:])) / 'nier_fsr_bench.flag').write_text(args[0])
            elif verb == 'benchend':
                (pathlib.Path(' '.join(args)) / 'nier_fsr_bench.flag').unlink(missing_ok=True)
            elif verb == 'flag':
                (pathlib.Path(' '.join(args)) / 'nier_fsr_capture.flag').write_bytes(b'')
            else:
                require_focus()
                if verb == 'tap':
                    key(args[0], False)
                    time.sleep(0.08)
                    key(args[0], True)
                elif verb == 'hold':
                    key(args[0], False)
                    held.add(args[0])
                elif verb == 'release':
                    key(args[0], True)
                    held.discard(args[0])
                elif verb == 'click':
                    mouse(0, 0, 0x2)
                    time.sleep(0.08)
                    mouse(0, 0, 0x4)
                elif verb == 'mouse':
                    dx, dy, duration = map(int, args)
                    steps = max(1, duration // 8)
                    for step in range(steps):
                        require_focus()
                        mouse(dx * (step + 1) // steps - dx * step // steps,
                              dy * (step + 1) // steps - dy * step // steps, 0x1)
                        time.sleep(0.008)
                else:
                    raise SystemExit(f'action inconnue : {verb}')
    finally:
        # Ne jamais laisser une touche enfoncée.
        for name in held:
            key(name, True)


if __name__ == '__main__':
    main()
