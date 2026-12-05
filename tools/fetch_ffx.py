"""Télécharge le FidelityFX SDK (ffx-api 1.1.4, licence MIT) depuis le dépôt officiel GPUOpen.

Seuls la DLL signée, sa bibliothèque d'import, les en-têtes et la licence sont pris. Chaque fichier est
comparé à l'empreinte Git relevée dans le tag. La signature AMD de la DLL se vérifie ensuite avec
Get-AuthenticodeSignature (voir notes/fsr.md).
"""
import hashlib
import pathlib
import urllib.request

BASE = "https://raw.githubusercontent.com/GPUOpen-LibrariesAndSDKs/FidelityFX-SDK/v1.1.4/"
FILES = {
    "LICENSE.txt": "3712e34adea415aa00dab08625ce7224b27f1706",
    "PrebuiltSignedDLL/amd_fidelityfx_dx12.dll": "9bd0fbbf687888cceafd8ffb4ec3c91d66939a26",
    "PrebuiltSignedDLL/amd_fidelityfx_dx12.lib": "aede3d79ee6231c73688538adad095faa80bdeda",
    "ffx-api/include/ffx_api/dx12/ffx_api_dx12.h": "fd174ec8629356a8d43c3c71c66cc07f2ff6c7b8",
    "ffx-api/include/ffx_api/ffx_api.h": "e1361915ac3f554179537d0e2b21f425c7b7e14c",
    "ffx-api/include/ffx_api/ffx_api_loader.h": "9df9ac32b813d8ace5c2d506aa8aab8d0f9ff8d2",
    "ffx-api/include/ffx_api/ffx_api_types.h": "87a9d0bd3364565ea01133515f2f73ebde4cd93c",
    "ffx-api/include/ffx_api/ffx_framegeneration.h": "12f996d5a87371564c6b248f67e8be526a66cc53",
    "ffx-api/include/ffx_api/ffx_upscale.h": "e581b47c3da71ea0ec67f80fbff590b4c437aecb",
}


def main():
    target = pathlib.Path(__file__).resolve().parent.parent / "third_party" / "ffx-1.1.4"
    for name, expected in FILES.items():
        data = urllib.request.urlopen(BASE + name, timeout=120).read()
        actual = hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()
        if actual != expected:
            raise SystemExit(f"{name} : empreinte {actual}, attendue {expected}. Rien n'est écrit pour ce fichier.")
        path = target / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        print(f"{name} : {len(data)} octets, empreinte conforme")


if __name__ == "__main__":
    main()
