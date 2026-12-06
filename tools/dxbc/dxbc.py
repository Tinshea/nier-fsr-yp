"""Lecture et réécriture de shaders DXBC (SM 5.0) avec recalcul de l'empreinte.

Sert à corriger les shaders du jeu qui lisent l'écran par des coordonnées 0..1 (P2).
"""
import math
import struct

CUSTOMDATA = 0x35

_S = [7, 12, 17, 22] * 4 + [5, 9, 14, 20] * 4 + [4, 11, 16, 23] * 4 + [6, 10, 15, 21] * 4
_K = [int(abs(math.sin(i + 1)) * 2 ** 32) & 0xFFFFFFFF for i in range(64)]
_END = bytes([0x80])


def _transform(state, block):
    a, b, c, d = state
    m = struct.unpack('<16I', block)
    for i in range(64):
        if i < 16:
            f, g = (b & c) | (~b & d), i
        elif i < 32:
            f, g = (d & b) | (~d & c), (5 * i + 1) % 16
        elif i < 48:
            f, g = b ^ c ^ d, (3 * i + 5) % 16
        else:
            f, g = c ^ (b | ~d), (7 * i) % 16
        f = (f + a + _K[i] + m[g]) & 0xFFFFFFFF
        a, d, c = d, c, b
        b = (b + (((f << _S[i]) | (f >> (32 - _S[i]))) & 0xFFFFFFFF)) & 0xFFFFFFFF
    return [(x + y) & 0xFFFFFFFF for x, y in zip(state, (a, b, c, d))]


def checksum(data):
    """Empreinte DXBC : MD5 des octets après les 20 premiers, avec un remplissage particulier :
    la longueur en bits ouvre le dernier bloc, (bits >> 2) | 1 le ferme."""
    body = data[20:]
    size = len(body)
    bits = size * 8
    bits2 = (bits >> 2) | 1
    state = [0x67452301, 0xEFCDAB89, 0x98BADCFE, 0x10325476]
    full = size - (size & 63)
    for i in range(0, full, 64):
        state = _transform(state, body[i:i + 64])
    left = body[full:]
    if len(left) >= 56:
        state = _transform(state, left + _END + bytes(63 - len(left)))
        last = struct.pack('<I', bits) + bytes(56) + struct.pack('<I', bits2)
    else:
        last = struct.pack('<I', bits) + left + _END + bytes(55 - len(left)) + struct.pack('<I', bits2)
    state = _transform(state, last)
    return struct.pack('<4I', *state)


class Shader:
    def __init__(self, data):
        assert data[:4] == b'DXBC'
        count = struct.unpack_from('<I', data, 28)[0]
        offsets = list(struct.unpack_from(f'<{count}I', data, 32))
        self.header = bytearray(data[:32 + 4 * count])
        self.chunks = []
        for offset in offsets:
            tag, size = struct.unpack_from('<4sI', data, offset)
            self.chunks.append([tag, bytearray(data[offset + 8:offset + 8 + size])])
        self.code_chunk = next((c for c in self.chunks if c[0] in (b'SHDR', b'SHEX')), None)

    @property
    def tokens(self):
        return list(struct.unpack(f'<{len(self.code_chunk[1]) // 4}I', bytes(self.code_chunk[1])))

    @tokens.setter
    def tokens(self, values):
        self.code_chunk[1] = bytearray(struct.pack(f'<{len(values)}I', *values))

    def instructions(self):
        """(position, opcode, longueur) de chaque instruction ou déclaration, en dwords."""
        tokens, i, out = self.tokens, 2, []
        while i < len(tokens):
            op = tokens[i] & 0x7FF
            length = tokens[i + 1] if op == CUSTOMDATA else (tokens[i] >> 24) & 0x7F
            out.append((i, op, length))
            i += length
        return out

    def serialize(self):
        body = bytearray()
        offsets = []
        base = len(self.header)
        for tag, payload in self.chunks:
            offsets.append(base + len(body))
            body += tag + struct.pack('<I', len(payload)) + payload
        header = bytearray(self.header)
        struct.pack_into('<I', header, 24, base + len(body))
        struct.pack_into(f'<{len(offsets)}I', header, 32, *offsets)
        data = bytearray(header + body)
        data[4:20] = checksum(bytes(data))
        return bytes(data)
