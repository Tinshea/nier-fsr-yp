"""Lit, dans le jeu en cours, la table renvoyée par yorha_protocol et la structure hôte de NAMS.

Lecture seule. Adresses valables pour YP 4.0.1 uniquement (voir notes/abi_plugin.md).
"""
import ctypes
import ctypes.wintypes as wt
import struct
import subprocess

YP_TABLE_RVA = 0xE25E60  # table statique renvoyée par nams_plugin_entry
HOST_RVA = 0x817048      # structure hôte dans NAMS.exe

k = ctypes.WinDLL('kernel32', use_last_error=True)
psapi = ctypes.WinDLL('psapi')
k.OpenProcess.restype = wt.HANDLE
k.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
psapi.EnumProcessModulesEx.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p, wt.DWORD]
psapi.GetModuleFileNameExW.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.LPWSTR, wt.DWORD]

pid = int(subprocess.run(['powershell', '-NoProfile', '-Command', '(Get-Process NAMS).Id'],
                         capture_output=True, text=True, check=True).stdout.split()[0])
h = k.OpenProcess(0x0410, False, pid)

mods = (ctypes.c_void_p * 1024)()
need = wt.DWORD()
psapi.EnumProcessModulesEx(h, mods, ctypes.sizeof(mods), ctypes.byref(need), 3)
modules = {}
for m in mods[:need.value // 8]:
    name = ctypes.create_unicode_buffer(520)
    psapi.GetModuleFileNameExW(h, m, name, 520)
    modules[name.value.rsplit('\\', 1)[-1].lower()] = m


def read(address, size):
    buf = ctypes.create_string_buffer(size)
    return buf.raw if k.ReadProcessMemory(h, address, buf, size, None) else None


def describe(value):
    for name, base in modules.items():
        if 0 <= value - base < 0x4000000:
            near = [b for b in modules.values() if base < b <= value]
            if not near:
                text = read(value, 64)
                text = text.split(b'\0')[0] if text else b''
                extra = f'  "{text.decode()}"' if len(text) > 2 and all(32 <= c < 127 for c in text) else ''
                return f'{name}+0x{value - base:X}{extra}'
    if value > 0x10000:
        text = read(value, 64)
        if text:
            text = text.split(b'\0')[0]
            if len(text) > 2 and all(32 <= c < 127 for c in text):
                return f'-> "{text.decode()}"'
            return '-> mémoire'
    return ''


def dump(title, address, size):
    data = read(address, size)
    print(f'== {title} (0x{address:X})')
    if data is None:
        print('lecture impossible')
        return
    for offset in range(0, size, 8):
        value = struct.unpack_from('<Q', data, offset)[0]
        if value:
            print(f'+0x{offset:03X}  0x{value:016X}  {describe(value)}')


dump('hôte NAMS', modules['nams.exe'] + HOST_RVA, 0x50)
dump('table yorha_protocol', modules['yorha_protocol.dll'] + YP_TABLE_RVA, 0x1D8)
