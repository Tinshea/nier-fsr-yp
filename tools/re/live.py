"""Read-only look at the running game (SPEC_BENCH.md § 8.2): code bytes, current phase, phase table.

Opens the NAMS process with read access only; nothing is written.

usage: live.py <game.bin on disk> <out.json>
"""
import ctypes
import json
import struct
import subprocess
import sys
from ctypes import wintypes as wt

from gamebin import Image

PHASE_COUNT, PHASE_ENTRIES = 0x13ECE24, 0x13ECE38  # read by game.bin+0x85dfb0 (default subphase of a phase)
SUBPHASE_SIZE = 56                                 # char[0x28] name, u32 hash, u32, u64
DESTINATION = 0xF64AF0                             # u32 phase, u32 hash, char[0x20] subphase (game.bin+0x85f200)
CHECKED_CODE = (0x7613E0, 0x7614A0, 0x85F200, 0x85DFB0)

k32 = ctypes.WinDLL("kernel32", use_last_error=True)
psapi = ctypes.WinDLL("psapi", use_last_error=True)
k32.OpenProcess.restype = wt.HANDLE
k32.ReadProcessMemory.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t, ctypes.c_void_p]
psapi.EnumProcessModulesEx.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p, wt.DWORD]
psapi.GetModuleBaseNameW.argtypes = [wt.HANDLE, ctypes.c_void_p, wt.LPWSTR, wt.DWORD]


class Process:
    def __init__(self):
        out = subprocess.run(["powershell", "-NoProfile", "-Command", "(Get-Process NAMS).Id"],
                             capture_output=True, text=True).stdout.split()
        if not out:
            sys.exit("the game is not running")
        self.handle = k32.OpenProcess(0x0410, False, int(out[0]))  # query information, read memory
        modules = (ctypes.c_void_p * 1024)()
        needed = wt.DWORD()
        psapi.EnumProcessModulesEx(self.handle, modules, ctypes.sizeof(modules), ctypes.byref(needed), 3)
        self.base = None
        for module in modules[: needed.value // 8]:
            name = ctypes.create_unicode_buffer(260)
            psapi.GetModuleBaseNameW(self.handle, module, name, 260)
            if name.value.lower() == "game.bin":
                self.base = module
        if not self.base:
            sys.exit("game.bin is not loaded")

    def read(self, address, size):
        buffer = ctypes.create_string_buffer(size)
        done = ctypes.c_size_t()
        if not k32.ReadProcessMemory(self.handle, address, buffer, size, ctypes.byref(done)):
            return None
        return buffer.raw[: done.value]

    def u32(self, address):
        raw = self.read(address, 4)
        return struct.unpack("<I", raw)[0] if raw else None

    def u64(self, address):
        raw = self.read(address, 8)
        return struct.unpack("<Q", raw)[0] if raw else None


def text(raw):
    return raw.split(b"\0")[0].decode("utf-8", errors="replace") if raw else ""


def main():
    image = Image(sys.argv[1])
    game = Process()
    result = {"base": hex(game.base), "code": {}}
    for rva in CHECKED_CODE:
        disk = image.data[image.offset(rva): image.offset(rva) + 32]
        live = game.read(game.base + rva, 32)
        result["code"][hex(rva)] = "same" if live == disk else f"differs: {live.hex() if live else None}"
    current = game.read(game.base + DESTINATION, 0x28)
    result["destination"] = {"phase": hex(struct.unpack_from("<I", current)[0]), "subphase": text(current[8:])}
    count, entries = game.u32(game.base + PHASE_COUNT), game.u64(game.base + PHASE_ENTRIES)
    result["phase_count"] = count
    phases = []
    for index in range(min(count or 0, 2000)):
        raw = game.read(entries + 0x20 * index, 0x20)
        if not raw:
            break
        phase, = struct.unpack_from("<I", raw)
        names_at, = struct.unpack_from("<Q", raw, 0x10)
        names, = struct.unpack_from("<I", raw, 0x18)
        entry = {"phase": hex(phase), "count": names, "raw": raw.hex()}
        if names_at and 0 < names < 4000:
            block = game.read(names_at, SUBPHASE_SIZE * names) or b""
            entry["subphases"] = [text(block[at: at + 0x28]) for at in range(0, len(block), SUBPHASE_SIZE)]
        phases.append(entry)
    result["phases"] = phases
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        json.dump(result, f, indent=1)
    print("code:", result["code"])
    print("destination:", result["destination"])
    print("phases:", count)
    print("subphases:", sum(len(p.get("subphases", [])) for p in phases))


if __name__ == "__main__":
    main()
