import ctypes, ctypes.wintypes as wt, subprocess
u = ctypes.WinDLL('user32'); u.SetProcessDPIAware()
pid = int(subprocess.check_output(['tasklist', '/FI', 'IMAGENAME eq NAMS.exe', '/FO', 'CSV', '/NH']).decode(errors='replace').split('","')[1])
def cb(h, _):
    p = wt.DWORD(); u.GetWindowThreadProcessId(h, ctypes.byref(p))
    if p.value == pid:
        t = ctypes.create_unicode_buffer(100); u.GetWindowTextW(h, t, 100)
        c = ctypes.create_unicode_buffer(100); u.GetClassNameW(h, c, 100)
        r = wt.RECT(); u.GetWindowRect(h, ctypes.byref(r))
        if r.right - r.left > 100:
            print(h, repr(t.value), c.value, 'visible', u.IsWindowVisible(h), 'réduite', u.IsIconic(h), (r.left, r.top, r.right, r.bottom))
    return True
u.EnumWindows(ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)(cb), 0)
f = u.GetForegroundWindow(); t = ctypes.create_unicode_buffer(100); u.GetWindowTextW(f, t, 100); print('premier plan :', f, repr(t.value))
