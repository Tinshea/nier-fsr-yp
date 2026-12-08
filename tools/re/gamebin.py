"""Static reading of the game's executable (research for the benchmark, SPEC_BENCH.md § 8.2). Read only.

Needs capstone (pip install capstone). The image is never modified or copied into the repository.

usage:
  gamebin.py <game.bin> class NAME        vtables of RTTI classes whose name contains NAME, with their methods
  gamebin.py <game.bin> str TEXT          strings containing TEXT and the functions that refer to them
  gamebin.py <game.bin> xref RVA          functions that refer to (call, jump, rip-relative) an address
  gamebin.py <game.bin> dis RVA [LINES]   disassembly of the function at RVA, with strings and names
"""
import bisect
import re
import struct
import sys

import capstone


class Image:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        d = self.data
        pe = struct.unpack_from("<I", d, 0x3C)[0]
        count = struct.unpack_from("<H", d, pe + 6)[0]
        opt = struct.unpack_from("<H", d, pe + 20)[0]
        self.base = struct.unpack_from("<Q", d, pe + 24 + 24)[0]
        self.sections = {}
        for i in range(count):
            s = pe + 24 + opt + 40 * i
            name = d[s:s + 8].rstrip(b"\0").decode(errors="replace")
            vsize, va, rsize, raw = struct.unpack_from("<IIII", d, s + 8)
            self.sections[name] = (va, vsize, raw, rsize)
        va, vsize, raw, _ = self.sections[".pdata"]
        self.functions = sorted(struct.unpack_from("<II", d, raw + i)[:2] for i in range(0, vsize - 11, 12)
                                if struct.unpack_from("<I", d, raw + i)[0])
        self.starts = [f[0] for f in self.functions]
        self._refs = None

    def offset(self, rva):
        for va, vsize, raw, rsize in self.sections.values():
            if va <= rva < va + max(vsize, rsize):
                return raw + rva - va if rva - va < rsize else None
        return None

    def rva_of_offset(self, off):
        for va, _, raw, rsize in self.sections.values():
            if raw <= off < raw + rsize:
                return va + off - raw
        return None

    def function_at(self, rva):
        i = bisect.bisect_right(self.starts, rva) - 1
        if i >= 0 and rva < self.functions[i][1]:
            return self.functions[i]
        return None

    def string_at(self, rva):
        off = self.offset(rva)
        if off is None:
            return None
        end = self.data.find(b"\0", off, off + 200)
        raw = self.data[off:end] if end > off else b""
        if len(raw) < 3:
            return None
        try:
            text = raw.decode("utf-8")
        except UnicodeDecodeError:
            return None
        return text if text.isprintable() else None

    def classes(self, part):
        """(name, vtable rva) of every complete object locator whose type name contains `part`."""
        out = []
        rdata_va, _, rdata_raw, rdata_size = self.sections[".rdata"]
        blob = self.data[rdata_raw:rdata_raw + rdata_size]
        types = {}
        for m in re.finditer(rb"\.\?A[VU][^\0]+\0", self.data):
            name = m.group()[:-1].decode(errors="replace")
            if part in name:
                rva = self.rva_of_offset(m.start() - 16)  # TypeDescriptor: vftable, spare, name
                if rva is not None:
                    types[rva] = name
        locators = {}
        for off in range(0, rdata_size - 23, 4):
            signature, vbase, _, type_rva, _, self_rva = struct.unpack_from("<IIIIII", blob, off)
            if signature == 1 and type_rva in types and self_rva == rdata_va + off:
                locators[self.base + rdata_va + off] = (types[type_rva], vbase)
        for off in range(0, rdata_size - 7, 8):
            value = struct.unpack_from("<Q", blob, off)[0]
            if value in locators:
                name, vbase = locators[value]
                out.append((name, rdata_va + off + 8, vbase))
        return out

    def methods(self, vtable):
        text_va, text_size = self.sections[".text"][:2]
        out = []
        off = self.offset(vtable)
        while True:
            value = struct.unpack_from("<Q", self.data, off + 8 * len(out))[0] - self.base
            if not text_va <= value < text_va + text_size:
                return out
            out.append(value)

    def refs(self):
        """target rva -> list of code rvas holding a 32-bit relative reference to it (approximate: byte scan)."""
        if self._refs is None:
            va, vsize, raw, rsize = self.sections[".text"]
            code = self.data[raw:raw + rsize]
            self._refs = {}
            low, high = va, max(s[0] + s[1] for s in self.sections.values())
            view = memoryview(code)
            for shift in range(4):
                words = view[shift:shift + (len(code) - shift) // 4 * 4].cast("i")
                for index, disp in enumerate(words):
                    at = va + shift + 4 * index
                    target = at + 4 + disp
                    if low <= target < high and disp:
                        self._refs.setdefault(target, []).append(at)
        return self._refs

    def referers(self, rva):
        found = {}
        for at in self.refs().get(rva, []):
            f = self.function_at(at)
            if f:
                found.setdefault(f[0], at)
        return found

    def disassemble(self, rva, limit=200):
        f = self.function_at(rva)
        end = f[1] if f else rva + 0x200
        md = capstone.Cs(capstone.CS_ARCH_X86, capstone.CS_MODE_64)
        md.detail = True
        off = self.offset(rva)
        for count, ins in enumerate(md.disasm(self.data[off:off + end - rva], rva)):
            if count >= limit:
                break
            note = ""
            for op in ins.operands:
                if op.type == capstone.x86.X86_OP_MEM and op.mem.base == capstone.x86.X86_REG_RIP:
                    target = ins.address + ins.size + op.mem.disp
                    text = self.string_at(target)
                    note = f"  ; [{target:#x}]" + (f' "{text}"' if text else "")
                elif op.type == capstone.x86.X86_OP_IMM and ins.mnemonic in ("call", "jmp"):
                    note = f"  ; {op.imm:#x}"
            yield f"{ins.address:#09x}  {ins.mnemonic:7} {ins.op_str}{note}"


def main():
    image = Image(sys.argv[1])
    command, arg = sys.argv[2], sys.argv[3]
    if command == "class":
        for name, vtable, vbase in image.classes(arg):
            print(f"{name}  vtable {vtable:#x} (offset {vbase})")
            print("   ", " ".join(f"{m:#x}" for m in image.methods(vtable)))
    elif command == "str":
        for m in re.finditer(rb"[ -~]*" + re.escape(arg.encode()) + rb"[ -~]*\0", image.data):
            rva = image.rva_of_offset(m.start())
            if rva is None:
                continue
            users = " ".join(f"{k:#x}(@{v:#x})" for k, v in image.referers(rva).items())
            print(f"{rva:#x} {m.group()[:-1].decode()[:120]!r}  <- {users}")
    elif command == "xref":
        for function, at in image.referers(int(arg, 16)).items():
            print(f"{function:#x} (@{at:#x})")
    elif command == "dis":
        for line in image.disassemble(int(arg, 16), int(sys.argv[4]) if len(sys.argv) > 4 else 200):
            print(line)


if __name__ == "__main__":
    main()
