"""Downloads the benchmark's third-party sources: Dear ImGui (MIT) and the Noto Sans font (SIL OFL 1.1).

Same principle as fetch_ffx.py: every file comes from a pinned tag or commit of the official repository and is
compared with its Git blob hash before it is written. Nothing is committed: third_party/ is ignored by git.

Usage: python -I tools/fetch_bench_deps.py
"""
import hashlib
import pathlib
import urllib.request

IMGUI_TAG = "v1.93.1"
IMGUI_BASE = f"https://raw.githubusercontent.com/ocornut/imgui/{IMGUI_TAG}/"
IMGUI_FILES = {
    "LICENSE.txt": "d5ba3155f0f438ba765551a5e2419bf3eaa8be64",
    "imconfig.h": "d9c05692faa1402d928029af4c4ecea7d8744838",
    "imgui.cpp": "a6130a1ac3cb995131cf955c853eba5f745dae9f",
    "imgui.h": "a21ef47d23f7bbdc73a0e1679baa2174cbe02523",
    "imgui_demo.cpp": "e24697ea1f08dfe613f47edd5bf2809047eefe38",
    "imgui_draw.cpp": "ccf9de99bb182379eea3f761688aef1e2e76ac9e",
    "imgui_internal.h": "6df2192fdcf43dcbb2ecb13577ac1f290e6b415a",
    "imgui_tables.cpp": "ff181847a5797aab1fdc36bb17d319ab4f2dd5b1",
    "imgui_widgets.cpp": "a6826002d4edb29821119e77e1ca9184441e7833",
    "imstb_rectpack.h": "a80217382292358297a07b37c45a47f22e0034a7",
    "imstb_textedit.h": "a5b0b26874fbcf670e3dd2f5e86d5c29cd940814",
    "imstb_truetype.h": "0bc602f6c8a5e2c399f5840b2f117beaf99084bb",
    "backends/imgui_impl_dx12.cpp": "cf6ebd277b66a666e856786151cb04000b230816",
    "backends/imgui_impl_dx12.h": "106b4b4d2743561d33ee31877bf900298cea263d",
    "backends/imgui_impl_win32.cpp": "787329bf619b837e444121356d1349fc23ee8e4d",
    "backends/imgui_impl_win32.h": "d2a96005960262e664ba30afdc69fdfdbfa60a0e",
}

# Fonts: official Noto distribution (notofonts.github.io), pinned commit. Licence: OFL.txt of the source repository,
# at the tag of the same family release.
NOTO_COMMIT = "265bd13935d6ceead9fd47043e435612dccb7efa"
NOTO_FILES = {
    f"https://raw.githubusercontent.com/notofonts/notofonts.github.io/{NOTO_COMMIT}/fonts/NotoSans/hinted/ttf/"
    "NotoSans-Regular.ttf": ("NotoSans-Regular.ttf", "f27f4ff59562d58480f1cb94194393484b8da9e9"),
    f"https://raw.githubusercontent.com/notofonts/notofonts.github.io/{NOTO_COMMIT}/fonts/NotoSans/hinted/ttf/"
    "NotoSans-SemiBold.ttf": ("NotoSans-SemiBold.ttf", "556c5e7097320a199ebca15802fa9c7df342524b"),
    "https://raw.githubusercontent.com/notofonts/latin-greek-cyrillic/NotoSans-v2.015/OFL.txt":
        ("OFL.txt", "6843f31878c9945e1e71e1baa275546b4eefead8"),
}


def git_blob_sha1(data: bytes) -> str:
    return hashlib.sha1(b"blob %d\0" % len(data) + data).hexdigest()


def fetch(url: str, target: pathlib.Path, expected: str) -> None:
    data = urllib.request.urlopen(url, timeout=120).read()
    actual = git_blob_sha1(data)
    if actual != expected:
        raise SystemExit(f"{url}: hash {actual}, expected {expected}. Nothing written for this file.")
    target.parent.mkdir(parents=True, exist_ok=True)
    target.write_bytes(data)
    print(f"{target.name}: {len(data)} bytes, hash OK")


def main():
    root = pathlib.Path(__file__).resolve().parent.parent / "third_party"
    imgui = root / "imgui"
    for name, expected in IMGUI_FILES.items():
        fetch(IMGUI_BASE + name, imgui / name, expected)
    (imgui / "VERSION").write_text(IMGUI_TAG + "\n", encoding="utf-8")
    for url, (name, expected) in NOTO_FILES.items():
        fetch(url, root / "noto-sans" / name, expected)


if __name__ == "__main__":
    main()
