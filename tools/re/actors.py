"""Read-only list of the characters present in the running game, from the game's entity registry (research B4).

The registry is an array of {u32 handle, record*} entries of 16 bytes at *(game.bin+0x1029860); a record holds its
object at +0x48. An object's class comes from its RTTI; position (three floats) at +0x50, health and maximum health at
+0x858. Opens the NAMS process with read access only.

usage: actors.py
"""
import struct

from live import Process

ENTRIES, CAPACITY, SLOT, OBJECT = 0x1029860, 0x1029850, 0x10, 0x48
POSITION, HEALTH = 0x50, 0x858


def class_name(process, obj):
    vtable = process.u64(obj)
    if not vtable or not process.base <= vtable < process.base + 0x2000000:
        return None
    locator = process.u64(vtable - 8)
    descriptor = process.u32(locator + 0xC) if locator else None
    if not descriptor:
        return None
    raw = process.read(process.base + descriptor + 0x10, 64) or b""
    return raw.split(b"\0")[0].decode(errors="replace")


def actors(process):
    slots = min(process.u32(process.base + CAPACITY) or 0, 0x10000)
    table = process.read(process.u64(process.base + ENTRIES), SLOT * slots) or b""
    out = []
    for index in range(len(table) // SLOT):
        handle, record = struct.unpack_from("<I4xQ", table, SLOT * index)
        obj = process.u64(record + OBJECT) if handle and record > 0x10000 else None
        if not obj or obj < 0x10000:
            continue
        name = class_name(process, obj)
        if not name or name[:6] not in (".?AVEm", ".?AVPl") or name[10:12] != "@@":
            continue
        position = process.read(obj + POSITION, 12)
        health = process.read(obj + HEALTH, 8)
        if position and health:
            out.append((index, name[4:-2], struct.unpack("<fff", position), struct.unpack("<ii", health)))
    return out


if __name__ == "__main__":
    game = Process()
    for index, name, position, health in actors(game):
        print(f"{index:4d} {name:12s} at {position[0]:9.1f} {position[1]:7.1f} {position[2]:9.1f}  hp {health[0]}/{health[1]}")
