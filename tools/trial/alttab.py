"""Réduit puis rétablit la fenêtre du jeu plusieurs fois et dit si le jeu reste vivant."""
import ctypes, ctypes.wintypes as wt, subprocess, time
u = ctypes.WinDLL('user32'); u.SetProcessDPIAware()
u.FindWindowW.restype = wt.HWND
h = u.FindWindowW('NieR:Automata_MainWindow', None)
for i in range(1, 7):
    u.ShowWindowAsync(h, 6)
    time.sleep(3)
    u.keybd_event(0x12, 0, 0, 0)
    u.ShowWindowAsync(h, 9)
    u.SetForegroundWindow(h)
    u.keybd_event(0x12, 0, 2, 0)
    time.sleep(4)
    hung = u.IsHungAppWindow(h)
    print(f'cycle {i} : réduit {bool(u.IsIconic(h))}, bloqué {bool(hung)}', flush=True)
    if hung:
        break
import os
if u.IsHungAppWindow(h):
    import os, sys
    pid = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(pid))
    here = os.path.dirname(os.path.abspath(__file__))
    out = subprocess.run([sys.executable, os.path.join(here, 'stacks.py'), str(pid.value),
                          'D:/Projet/nier-fsr-yp/build/Release', str(h)], capture_output=True)
    open(os.path.join(here, 'stacks.txt'), 'wb').write(out.stdout + out.stderr)
    os.system('taskkill /F /PID %d >nul' % pid.value)
    print('piles relevées, jeu bloqué fermé')
