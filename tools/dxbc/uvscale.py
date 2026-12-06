"""Retouche d'un pixel shader qui lit l'écran au TEXCOORD0 : les lectures de texture utilisent
les UV multipliés par une échelle, le reste (calcul de position) garde les UV d'origine.

Usage : python -I uvscale.py <entrée.cso> <sortie.cso> <échelle> [numéros d'instruction à laisser intacts]
Les numéros sont ceux de l'ordre des instructions du shader (hors déclarations), à partir de 0.
Par défaut, toute instruction qui lit le registre d'entrée v1 est retouchée SAUF celles listées.
"""
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(__file__))
import dxbc

OP_MUL = 0x38
OPCODES_DECL_MAX = 0x5F  # les déclarations (dcl_*) ont des codes à partir de 0x58 ; voir is_declaration
INPUT_TYPE, TEMP_TYPE = 1, 0


def is_declaration(op):
    return op >= 0x58 or op == dxbc.CUSTOMDATA


def operand_type(token):
    return (token >> 12) & 0xFF


def retarget(shader, scale, keep, input_reg=1):
    """Renvoie (nouveau shader, liste des numéros d'instruction retouchés)."""
    tokens = shader.tokens
    insts = shader.instructions()
    # Nombre de températures déclarées (dcl_temps) : le nouveau registre est le suivant.
    temps_at = next(p for p, op, n in insts if op == 0x68)
    temp = tokens[temps_at + 1]
    tokens[temps_at + 1] = temp + 1
    # Les déclarations forment le début du shader ; tout ce qui suit est une instruction.
    start = 0
    while start < len(insts) and is_declaration(insts[start][1]):
        start += 1
    body = insts[start:]
    first = body[0][0]
    changed = []
    for number, (p, op, n) in enumerate(body):
        if number in keep:
            continue
        i = p + 1
        while i < p + n - 1:
            t = tokens[i]
            if operand_type(t) == INPUT_TYPE and ((t >> 20) & 3) == 1 and tokens[i + 1] == input_reg:
                # Une destination ne peut pas être une entrée : seuls des opérandes sources sont touchés.
                tokens[i] = (t & ~(0xFF << 12)) | (TEMP_TYPE << 12)
                tokens[i + 1] = temp
                changed.append(number)
                i += 2
            else:
                i += 1
    # mul rT.xy, v1.xyxx, l(s, s, 0, 0)
    dst = (2 | (0 << 2) | (0x3 << 4) | (TEMP_TYPE << 12) | (1 << 20))  # masque xy, 4 composantes
    src = (2 | (1 << 2) | (0x04 << 4) | (INPUT_TYPE << 12) | (1 << 20))  # swizzle xyxx
    imm = (2 | (0 << 2) | (4 << 12))  # immédiat, 4 composantes
    s = struct.unpack('<I', struct.pack('<f', scale))[0]
    new = [OP_MUL | (10 << 24), dst, temp, src, input_reg, imm, s, s, 0, 0]
    tokens[first:first] = new
    tokens[1] += len(new)
    out = dxbc.Shader(shader.serialize())
    out.tokens = tokens
    return out, sorted(set(changed))


def main():
    source, target, scale = sys.argv[1], sys.argv[2], float(sys.argv[3])
    keep = {int(x) for x in sys.argv[4:]}
    shader = dxbc.Shader(open(source, 'rb').read())
    out, changed = retarget(shader, scale, keep)
    open(target, 'wb').write(out.serialize())
    print('instructions retouchées :', changed)


if __name__ == '__main__':
    main()
