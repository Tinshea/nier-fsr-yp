"""Read-only search of the running game for the characters present (research B4: aiming a fight choreography).

Finds every object whose first word is the vtable of an enemy class (Em....) or of the player (Pl....), keeps its first
bytes for offline study, then lists who holds a pointer to each one (to find the game's own list).
Opens the NAMS process with read access only; nothing is written to it.

usage: entities.py <game.bin on disk> <out.json> [--holders]
"""
import ctypes
import json
import re
import struct
import sys
from ctypes import wintypes as wt

from gamebin import Image
from live import Process, k32

OBJECT_BYTES = 0x1400
CHUNK = 16 << 20


class MemoryInfo(ctypes.Structure):
    _fields_ = [("BaseAddress", ctypes.c_void_p), ("AllocationBase", ctypes.c_void_p), ("AllocationProtect", wt.DWORD),
                ("PartitionId", wt.WORD), ("RegionSize", ctypes.c_size_t), ("State", wt.DWORD), ("Protect", wt.DWORD),
                ("Type", wt.DWORD)]


k32.VirtualQueryEx.argtypes = [wt.HANDLE, ctypes.c_void_p, ctypes.c_void_p, ctypes.c_size_t]
k32.VirtualQueryEx.restype = ctypes.c_size_t


def writable_regions(process):
    info, address = MemoryInfo(), 0
    while k32.VirtualQueryEx(process.handle, address, ctypes.byref(info), ctypes.sizeof(info)):
        base = info.BaseAddress or 0
        # committed, read-write, not guarded
        if info.State == 0x1000 and info.Protect & 0xCC and not info.Protect & 0x100:
            yield base, info.RegionSize
        address = base + info.RegionSize
        if address >= 0x7FFFFFFF0000:
            break


def find_values(process, values):
    """(address, value) for every aligned 8-byte word of writable memory that equals one of `values`."""
    highs = {struct.pack("<Q", v)[3:] for v in values}
    pattern = re.compile(b"|".join(re.escape(h) for h in highs))
    for base, size in writable_regions(process):
        for start in range(0, size, CHUNK):
            data = process.read(base + start, min(CHUNK, size - start))
            if not data:
                continue
            for match in pattern.finditer(data):
                at = match.start() - 3
                if at >= 0 and at % 8 == 0:
                    value = struct.unpack_from("<Q", data, at)[0]
                    if value in values:
                        yield base + start + at, value


def main():
    image, process = Image(sys.argv[1]), Process()
    classes = {}
    for part in ("AVEm", "AVPl"):
        for name, vtable, offset in image.classes(part):
            if offset == 0 and re.match(r"\.\?AV(Em|Pl)[0-9a-f]{4}", name):
                classes[process.base + vtable] = name[4:-2]
    objects = {}
    for address, value in find_values(process, set(classes)):
        raw = process.read(address, OBJECT_BYTES)
        if raw:
            objects[address] = {"address": hex(address), "class": classes[value], "bytes": raw.hex()}
    result = {"base": hex(process.base), "objects": list(objects.values())}
    if "--holders" in sys.argv and objects:
        holders = {}
        for address, value in find_values(process, set(objects)):
            rva = address - process.base
            holders.setdefault(hex(value), []).append(
                {"at": hex(address), "game_rva": hex(rva) if 0 <= rva < 0x2000000 else None})
        result["holders"] = {k: v[:200] for k, v in holders.items()}
    with open(sys.argv[2], "w", encoding="utf-8") as f:
        json.dump(result, f)
    counts = {}
    for item in objects.values():
        counts[item["class"]] = counts.get(item["class"], 0) + 1
    print("objects:", counts)


if __name__ == "__main__":
    main()
