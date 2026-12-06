"""Lit un inventaire des passes (P1) : pour chaque passe, les textures d'écran que ses shaders lisent vraiment,
leurs entrées et leurs constantes.

Usage : python -I tools/passes.py <dossier du relevé> [numéro | coords] [--shader <empreinte>]
« coords » : pour chaque lecture d'une texture d'écran, d'où viennent les coordonnées (3 relevés réunis).
Les désassemblages sont gardés à côté des shaders (.asm).
"""
import json
import pathlib
import re
import struct
import subprocess
import sys

FXC = r'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\fxc.exe'
DXC = r'C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe'


def disassemble(folder, digest):
    cached = folder / f'{digest}.asm'
    if not cached.exists():
        code = folder / f'{digest}.cso'
        dxil = b'DXIL' in code.read_bytes()
        command = [DXC, '-dumpbin', str(code)] if dxil else [FXC, '/nologo', '/dumpbin', str(code)]
        cached.write_text(subprocess.run(command, capture_output=True, text=True, errors='replace').stdout,
                          encoding='utf-8')
    return cached.read_text(encoding='utf-8')


class Shader:
    def __init__(self, folder, digest):
        self.text = disassemble(folder, digest)
        self.dxil = 'target datalayout' in self.text
        lines = self.text.splitlines()
        self.textures, self.uavs, self.cbuffer_slots = {}, {}, {}
        self.inputs, self.variables, self.code = [], [], []
        section, cbuffer = None, None
        for line in lines:
            body = line[2:].strip() if line.startswith('//') else None
            if body is None:
                if line.strip() and not self.dxil:
                    self.code.append(line.strip())
                continue
            if body.startswith('Resource Bindings'):
                section = 'bindings'
            elif body.startswith('Input signature'):
                section = 'inputs'
            elif body.startswith('Output signature'):
                section = None
            elif body.startswith('cbuffer ') and section != 'bindings':
                cbuffer, section = body.split()[1], 'variables'
            elif section == 'bindings':
                found = re.match(r'(\S+)\s+(\S+)\s+\S+\s+\S+\s+(cb|t|u|s)(\d+)\s', body + ' ')
                if found:
                    name, kind, letter, number = found.groups()
                    target = {'t': self.textures, 'u': self.uavs, 'cb': self.cbuffer_slots}.get(letter)
                    if target is not None and (letter == 'cb' or kind == 'texture' or kind == 'UAV'):
                        target[int(number)] = name
            elif section == 'inputs':
                found = re.match(r'(\S+)\s+(\d+)\s+([xyzw ]+?)\s+(\d+)\s+(\S+)\s+(\S+)\s*([xyzw ]*)$', body)
                if found and found.group(1) != 'Name':
                    self.inputs.append((found.group(1), int(found.group(2)), int(found.group(4)), found.group(7).replace(' ', '')))
            elif section == 'variables':
                found = re.search(r'(\w+)(\[\d+\])?;\s*// Offset:\s*(\d+) Size:\s*(\d+)(\s*\[unused\])?', body)
                if found:
                    self.variables.append((cbuffer, found.group(1), int(found.group(3)), int(found.group(4)),
                                           not found.group(5)))

    def used_inputs(self):
        return [f'{name}{index}.{used}=v{register}' for name, index, register, used in self.inputs if used]

    def samples(self, slot):
        """Instructions qui lisent la texture t<slot>."""
        pattern = re.compile(rf'\bt{slot}\b')
        return [line for line in self.code if pattern.search(line) and not line.startswith('dcl_')]


COMPONENTS = 'xyzw'


def split_operands(text):
    parts, depth, current = [], 0, ''
    for char in text:
        depth += char in '([' 
        depth -= char in ')]'
        if char == ',' and not depth:
            parts.append(current.strip())
            current = ''
        else:
            current += char
    return parts + [current.strip()]


def origins(shader):
    """D'où viennent les coordonnées de chaque lecture de texture : entrées (sémantiques) et constantes.

    Suivi composante par composante, dans l'ordre du code (les branches sont ignorées).
    Renvoie {registre t : ensemble d'origines} et les composantes « position reconstruite ».
    """
    inputs = {}
    for name, index, register, _ in shader.inputs:
        inputs.setdefault(register, []).append(f'{name}{index}' if name != 'SV_POSITION' else 'SV_Position')
    constants = {}
    for slot, buffer in shader.cbuffer_slots.items():
        for cbuffer, name, offset, size, used in shader.variables:
            if cbuffer == buffer and used:
                for row in range(offset // 16, (offset + size + 15) // 16):
                    constants.setdefault((slot, row), name)
    registers, reads, mixed = {}, {}, set()

    def value(operand, component):
        operand = operand.strip().strip('-').strip('|').strip('-')
        found = re.match(r'(r|v|x\d+\[|cb(\d+)\[)(.*?)(\.[xyzw]+)?$', operand)
        if operand.startswith('l(') or not found:
            return set()
        swizzle = (found.group(4) or '.xyzw')[1:]
        channel = swizzle[component] if component < len(swizzle) else swizzle[-1]
        if found.group(1) == 'r':
            return registers.get((operand.split('.')[0], channel), set())
        if found.group(1) == 'v':
            number = re.match(r'v(\d+)', operand)
            return set(inputs.get(int(number.group(1)), [])) if number else set()
        if found.group(2) is not None:
            slot = int(found.group(2))
            row = re.match(r'(\d+)\]', found.group(3))
            name = constants.get((slot, int(row.group(1))), f'cb{slot}') if row else f'cb{slot}[i]'
            return {f'{name}.{channel}'}
        return set()

    for line in shader.code:
        if line.startswith(('dcl_', 'ps_', 'cs_', 'vs_', 'ret', 'else', 'endif', 'loop', 'endloop', 'break')):
            continue
        parts = line.split(None, 1)
        if len(parts) < 2:
            continue
        opcode, operands = parts[0].split('(')[0], split_operands(re.sub(r'^\([^)]*\)(\([^)]*\))?\s*', '', parts[1]))
        if opcode.startswith(('if', 'discard', 'store', 'sync', 'atomic', 'switch', 'case', 'default', 'end',
                              'continue', 'call', 'label')):
            continue
        outputs = 2 if opcode.startswith(('sincos', 'udiv', 'imul', 'umul', 'swapc')) else 1
        texture = next((int(m.group(1)) for o in operands[outputs:]
                        for m in [re.match(r't(\d+)\.', o)] if m), None)
        results = []
        if texture is not None and opcode.startswith(('sample', 'ld', 'gather')):
            source = operands[outputs]
            used = set().union(*(value(source, c) for c in range(2)))
            reads.setdefault(texture, set()).update(used)
        for target in operands[:outputs]:
            found = re.match(r'(r\d+)\.([xyzw]+)$', target)
            if not found:
                continue
            for channel in found.group(2):
                component = COMPONENTS.index(channel)
                if texture is not None:
                    new = {f't{texture}'}
                elif opcode.startswith(('dp2', 'dp3', 'dp4')):
                    width = int(opcode[2])
                    new = set().union(*(value(o, c) for o in operands[outputs:] for c in range(width)))
                else:
                    new = set().union(set(), *(value(o, component) for o in operands[outputs:]))
                results.append(((found.group(1), channel), new))
        for key, new in results:
            registers[key] = new
            screen = {n for n in new if n == 'SV_Position' or n.startswith('TEXCOORD')}
            if screen and any(n.startswith('g_Proj.') or (n.startswith('g_CameraParam') and n[-1] in 'zw')
                              for n in new):
                mixed.update(screen)
    return reads, mixed


def short(names):
    """Regroupe les composantes d'une même constante."""
    grouped = {}
    for name in names:
        base, _, channel = name.partition('.')
        grouped.setdefault(base, set()).add(channel)
    return ' '.join(sorted(b + ('.' + ''.join(sorted(c)) if c != {''} else '') for b, c in grouped.items()))


def coordinates(folder, shaders, numbers):
    """Une ligne par (taille de cible, shader, texture d'écran lue)."""
    cache, rows = {}, {}
    for number in numbers:
        records = [json.loads(line) for line in
                   (folder / f'nier_fsr_passes_{number}.jsonl').read_text(encoding='latin-1').splitlines()]
        for record in records:
            for stage in ('ps', 'cs', 'vs'):
                digest = record[stage]
                if not int(digest, 16):
                    continue
                shader = cache.setdefault(digest, Shader(shaders, digest))
                if shader.dxil:
                    continue
                reads, mixed = origins(shader)
                for texture in record['textures']:
                    if texture['stage'] not in (stage, 'all') and stage != 'cs':
                        continue
                    slot = texture['reg']
                    if texture['type'] != 's' or slot not in shader.textures:
                        continue
                    name = texture['name'].split(' ', 1)[1]
                    size = record['targets'].split(' ', 1)[-1] or 'calcul'
                    key = (size, digest[:8], stage, shader.textures[slot], name)
                    rows[key] = (short(reads.get(slot, set())), short(mixed))
    print('Shaders qui reconstruisent une position à partir de coordonnées d’écran :')
    for digest, shader in cache.items():
        if not shader.dxil:
            mixed = {n for n in origins(shader)[1] if n.startswith(('SV_Position', 'TEXCOORD0'))}
            if mixed and any(l.startswith(('dcl_input_ps', 'cs_')) for l in shader.code):
                print(f'  {digest[:8]} {short(mixed)}')
    print()
    for (size, digest, stage, variable, name), (used, mixed) in rows.items():
        print(f'{stage} {digest} -> {size:22} lit {variable:20} [{name}] coords: {used or "(aucune)"}'
              + (f'   ** reconstruit la position avec {mixed}' if mixed else ''))


def floats(hexa, offset, size):
    data = bytes.fromhex(hexa)[offset:offset + min(size, 64)]
    return [round(v, 6) for v in struct.unpack(f'<{len(data) // 4}f', data[:len(data) // 4 * 4])]


def main():
    arguments = sys.argv[1:]
    only = None
    if '--shader' in arguments:
        at = arguments.index('--shader')
        only = arguments[at + 1]
        del arguments[at:at + 2]
    folder = pathlib.Path(arguments[0])
    number = arguments[1] if len(arguments) > 1 else '1'
    shaders = folder / 'nier_fsr_shaders'
    if number == 'coords':
        coordinates(folder, shaders, ('1', '2', '3'))
        return
    if only:
        print(disassemble(shaders, only))
        return
    records = [json.loads(line) for line in
               (folder / f'nier_fsr_passes_{number}.jsonl').read_text(encoding='latin-1').splitlines()]
    cache = {}
    previous = None
    for index, record in enumerate(records):
        head = (record['kind'], record['targets'], record['depth'], tuple(record['viewport']))
        if head != previous:
            print(f"\n=== {record['kind']} cibles [{record['targets']}] profondeur [{record['depth']}] "
                  f"viewport {record['viewport']} scissor {record['scissor']}")
            previous = head
        print(f"  #{index} x{record['count']} blend={record['blend']} z={record['depth_test']}{record['depth_write']} "
              f"stencil={record['stencil']}")
        for stage in ('vs', 'ps', 'cs'):
            digest = record[stage]
            if not int(digest, 16):
                continue
            shader = cache.setdefault(digest, Shader(shaders, digest))
            read = []
            for texture in record['textures']:
                if texture['stage'] not in (stage, 'all') and stage != 'cs':
                    continue
                names = shader.textures if texture['type'] == 's' else shader.uavs
                if texture['reg'] in names:
                    read.append(f"{texture['type']}{texture['reg']} {names[texture['reg']]} <- {texture['name']}")
            screen = [f'{cbuffer}.{name}={value} ({constant.get("heap")}, {constant.get("from")})'
                      for cbuffer, name, offset, size, used in shader.variables if used
                      and re.search(r'screen|viewport|resolution|texel|invsize|pixel|rtsize|target|uvoffset|uvscale',
                                    name, re.I)
                      for slot, bound in shader.cbuffer_slots.items() if bound == cbuffer
                      for constant in record['constants']
                      if constant['b'] == slot and constant['stage'] in (stage, 'all')
                      for value in [floats(constant['hex'], offset, size)]]
            line = f'    {stage} {digest[:8]}{" DXIL" if shader.dxil else ""}'
            if stage == 'ps':
                line += f" entrées {' '.join(shader.used_inputs())}"
            print(line)
            for item in read:
                print(f'       lit {item}')
            for item in screen:
                print(f'       constante {item}')


if __name__ == '__main__':
    main()
