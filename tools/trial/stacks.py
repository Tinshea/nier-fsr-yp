"""Où sont bloqués les threads d'un processus : adresses de retour trouvées sur leur pile (lecture seule).

Usage : python stacks.py <pid> <dossier du pdb>
"""
import ctypes as c
import ctypes.wintypes as w
import sys

k = c.WinDLL('kernel32', use_last_error=True)
psapi = c.WinDLL('psapi')
dbg = c.WinDLL('dbghelp')
nt = c.WinDLL('ntdll')
pid = int(sys.argv[1])
k.OpenProcess.restype = k.OpenThread.restype = k.CreateToolhelp32Snapshot.restype = w.HANDLE
k.ReadProcessMemory.argtypes = [w.HANDLE, c.c_void_p, c.c_void_p, c.c_size_t, c.POINTER(c.c_size_t)]
process = k.OpenProcess(0x0410, False, pid)


class ModuleInfo(c.Structure):
    _fields_ = [('base', c.c_void_p), ('size', w.DWORD), ('entry', c.c_void_p)]


modules = []
handles = (w.HMODULE * 1024)()
needed = w.DWORD()
psapi.EnumProcessModulesEx(w.HANDLE(process), handles, c.sizeof(handles), c.byref(needed), 3)
psapi.GetModuleInformation.argtypes = [w.HANDLE, w.HMODULE, c.c_void_p, w.DWORD]
psapi.GetModuleFileNameExW.argtypes = [w.HANDLE, w.HMODULE, w.LPWSTR, w.DWORD]
for i in range(needed.value // c.sizeof(w.HMODULE)):
    info = ModuleInfo()
    name = c.create_unicode_buffer(520)
    psapi.GetModuleInformation(process, handles[i], c.byref(info), c.sizeof(info))
    psapi.GetModuleFileNameExW(process, handles[i], name, 520)
    modules.append((info.base, info.size, name.value))

dbg.SymInitialize.argtypes = [w.HANDLE, c.c_char_p, w.BOOL]
dbg.SymSetOptions(0x2 | 0x4)
dbg.SymInitialize(process, sys.argv[2].encode(), False)
dbg.SymLoadModuleEx.argtypes = [w.HANDLE, w.HANDLE, c.c_char_p, c.c_char_p, c.c_uint64, w.DWORD, c.c_void_p, w.DWORD]
dbg.SymLoadModuleEx.restype = c.c_uint64
for base, size, path in modules:
    dbg.SymLoadModuleEx(process, None, path.encode('mbcs'), None, base, size, None, 0)


class Symbol(c.Structure):
    _fields_ = [('SizeOfStruct', w.ULONG), ('TypeIndex', w.ULONG), ('Reserved', c.c_uint64 * 2), ('Index', w.ULONG),
                ('Size', w.ULONG), ('ModBase', c.c_uint64), ('Flags', w.ULONG), ('Value', c.c_uint64),
                ('Address', c.c_uint64), ('Register', w.ULONG), ('Scope', w.ULONG), ('Tag', w.ULONG),
                ('NameLen', w.ULONG), ('MaxNameLen', w.ULONG), ('Name', c.c_char * 256)]


dbg.SymFromAddr.argtypes = [w.HANDLE, c.c_uint64, c.POINTER(c.c_uint64), c.POINTER(Symbol)]


def describe(address):
    for base, size, path in modules:
        if base <= address < base + size:
            symbol = Symbol(SizeOfStruct=88, MaxNameLen=255)
            offset = c.c_uint64()
            name = ''
            if dbg.SymFromAddr(process, address, c.byref(offset), c.byref(symbol)):
                name = f' {symbol.Name.decode(errors="replace")}+{offset.value:#x}'
            return path.rsplit('\\', 1)[-1], f'+{address - base:#x}{name}'
    return None


def is_return_address(address):
    # L'instruction précédente doit être un appel.
    data = (c.c_ubyte * 7)()
    got = c.c_size_t()
    if not k.ReadProcessMemory(process, address - 7, data, 7, c.byref(got)):
        return False
    b = bytes(data)
    return b[2] == 0xE8 or any(b[i] == 0xFF and (b[i + 1] >> 3) & 7 == 2 for i in range(0, 6))


class ThreadEntry(c.Structure):
    _fields_ = [('size', w.DWORD), ('usage', w.DWORD), ('tid', w.DWORD), ('owner', w.DWORD), ('base', w.LONG),
                ('delta', w.LONG), ('flags', w.DWORD)]


class Basic(c.Structure):
    _fields_ = [('status', c.c_long), ('teb', c.c_void_p), ('pid', c.c_void_p), ('tid', c.c_void_p),
                ('affinity', c.c_void_p), ('priority', c.c_long), ('basepriority', c.c_long)]


def read_pointer(address):
    value = c.c_uint64()
    got = c.c_size_t()
    ok = k.ReadProcessMemory(process, address, c.byref(value), 8, c.byref(got))
    return value.value if ok else 0


u = c.WinDLL('user32')
window_tid = u.GetWindowThreadProcessId(w.HWND(int(sys.argv[3])), None)
snapshot = k.CreateToolhelp32Snapshot(4, 0)
entry = ThreadEntry(size=c.sizeof(ThreadEntry))
ok = k.Thread32First(w.HANDLE(snapshot), c.byref(entry))
nt.NtQueryInformationThread.argtypes = [w.HANDLE, c.c_int, c.c_void_p, w.ULONG, c.c_void_p]
while ok:
    if entry.owner == pid:
        thread = k.OpenThread(0x0040 | 0x0008 | 0x0002, False, entry.tid)
        info = Basic()
        if thread and nt.NtQueryInformationThread(thread, 0, c.byref(info), c.sizeof(info), None) == 0 and info.teb:
            high, low = read_pointer(info.teb + 8), read_pointer(info.teb + 16)
            # À partir du sommet réel de la pile : en dessous ne restent que d'anciennes traces.
            k.SuspendThread(w.HANDLE(thread))
            raw = c.create_string_buffer(1232 + 16)
            context = c.c_void_p((c.addressof(raw) + 15) & ~15)
            c.c_uint32.from_address(context.value + 0x30).value = 0x100003
            rsp = rip = 0
            if k.GetThreadContext(w.HANDLE(thread), context):
                rsp = c.c_uint64.from_address(context.value + 0x98).value
                rip = c.c_uint64.from_address(context.value + 0xF8).value
            k.ResumeThread(w.HANDLE(thread))
            size = min(high - rsp, 1 << 20) if low <= rsp < high else 0
            if size > 0:
                stack = (c.c_uint64 * (size // 8))()
                got = c.c_size_t()
                k.ReadProcessMemory(process, high - size, stack, size, c.byref(got))
                frames = []
                for value in stack:
                    found = describe(value)
                    if found and is_return_address(value):
                        frames.append(found)
                names = {f[0].lower() for f in frames}
                window_thread = entry.tid == window_tid
                if window_thread or names & {'nier_fsr.dll', 'amd_fidelityfx_dx12.dll'}:
                    print(f'--- thread {entry.tid}{" (fenêtre)" if window_thread else ""} en {describe(rip)}')
                    for module, where in frames[:30]:
                        print('  ', module, where[:130])
    ok = k.Thread32Next(w.HANDLE(snapshot), c.byref(entry))
