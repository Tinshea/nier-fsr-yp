"""Génère src/capture/shadow_mask_vs.inc : vertex shader du masque d'ombres, un par ratio de zone et par format.

Le jeu a le masque sous deux formes, selon le lieu : en DXIL (SM 6) ou en SM 5. D3D12 refuse de mélanger les deux
formats dans un pipeline, et dxc n'est pas disponible dans le plugin : les versions sont précompilées ici.
Usage : python -I make_shadow_vs.py <dxc.exe> <fxc.exe>
"""
import pathlib
import subprocess
import sys
import tempfile

RATIOS = [1.5, 1.7, 2.0, 3.0, 4.0]
SOURCE = """
cbuffer SceneBuffer : register(b0) { float4 c[16]; };
struct In { float4 p : POSITION; float2 uv : TEXCOORD0; };
struct Out { float4 p : SV_Position; float2 uv : TEXCOORD0; float4 ray : TEXCOORD1; };
Out main(In i) {
  Out o;
  o.p = float4(i.p.x * 2 + 1, i.p.y * 2 + 1, 1, i.p.w);
  o.uv = i.uv * SCALE;
  o.ray = float4(i.uv.x * 2 - 1, 1 - i.uv.y * 2, 1 / c[4].x, 1 / c[5].y);
  return o;
}
"""

dxc, fxc = sys.argv[1], sys.argv[2]
out = ['// Généré par tools/dxbc/make_shadow_vs.py : ne pas modifier à la main.\n']
names = []
with tempfile.TemporaryDirectory() as tmp:
    src = pathlib.Path(tmp, 'vs.hlsl')
    src.write_text(SOURCE, encoding='utf-8')
    for ratio in RATIOS:
        for dxil in (True, False):
            cso = pathlib.Path(tmp, 'vs.cso')
            define = f'SCALE={1.0 / ratio:.9g}f'
            command = ([dxc, '-T', 'vs_6_5', '-E', 'main', '-D', define, str(src), '-Fo', str(cso)] if dxil else
                       [fxc, '/nologo', '/T', 'vs_5_0', '/E', 'main', '/D', define, '/Fo', str(cso), str(src)])
            subprocess.run(command, check=True, capture_output=True)
            data = cso.read_bytes()
            name = f'kShadowVs{int(ratio * 10)}{"" if dxil else "Sm5"}'
            names.append((ratio, dxil, name, len(data)))
            out.append(f'static const unsigned char {name}[] = {{' + ','.join(str(b) for b in data) + '};\n')
out.append('static const struct { float ratio; bool dxil; const unsigned char* code; unsigned size; } kShadowVs[] = {\n')
for ratio, dxil, name, size in names:
    out.append(f'    {{{ratio}f, {"true" if dxil else "false"}, {name}, {size}}},\n')
out.append('};\n')
pathlib.Path(__file__).resolve().parents[2].joinpath('src/capture/shadow_mask_vs.inc').write_text(''.join(out), encoding='utf-8')
print([(r, d, s) for r, d, _, s in names])
