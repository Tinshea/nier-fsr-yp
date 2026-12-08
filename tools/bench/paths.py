"""Machine paths for lab mode: read from tools/bench/local.toml, otherwise detected.

Nothing here is hard-coded for one machine (SPEC_BENCH.md § 3). Each path records where it came from, so that
`doctor` can explain a wrong or missing value.
"""
from __future__ import annotations

import ctypes
import dataclasses
import os
import pathlib
import re
import subprocess
import tomllib
import uuid

from errors import E_CONFIG_KEY, BenchError

HERE = pathlib.Path(__file__).resolve().parent
REPO = HERE.parent.parent
LOCAL_TOML = HERE / "local.toml"
STEAM_APP_ID = "524220"
SHORTCUT_NAME = "NieR Automata (YoRHa Protocol).lnk"
KEYS = ("steam", "game", "saves", "launcher", "backup_root")


@dataclasses.dataclass
class Found:
    path: pathlib.Path | None
    source: str  # "local.toml", "detected: <how>", or "not found: <why>"


@dataclasses.dataclass
class Paths:
    steam: Found
    game: Found
    saves: Found
    launcher: Found
    backup_root: Found

    @property
    def plugins(self) -> pathlib.Path | None:
        return self.launcher.path / "assets" / "bins" / "plugins" if self.launcher.path else None

    @property
    def nams_log(self) -> pathlib.Path | None:
        return self.launcher.path / "assets" / "bins" / "logs" / "nams.log" if self.launcher.path else None

    @property
    def nams_dir(self) -> pathlib.Path | None:
        return self.game.path / "nams" if self.game.path else None

    @property
    def lodmod(self) -> pathlib.Path | None:
        return self.nams_dir / "lodmod.toml" if self.nams_dir else None

    @property
    def nams_toml(self) -> pathlib.Path | None:
        return self.nams_dir / "nams.toml" if self.nams_dir else None

    @property
    def nier_fsr_json(self) -> pathlib.Path | None:
        return self.nams_dir / "_internal" / "nier_fsr.json" if self.nams_dir else None

    @property
    def bench_dir(self) -> pathlib.Path | None:
        """Benchmark folder next to the plugin (SPEC_BENCH.md § 5)."""
        return self.plugins / "nier_fsr_bench" if self.plugins else None


# --- detection -----------------------------------------------------------------------------------------------------

def _steam_from_registry() -> pathlib.Path | None:
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_CURRENT_USER, r"Software\Valve\Steam") as key:
            value, _ = winreg.QueryValueEx(key, "SteamPath")
        return pathlib.Path(value)
    except OSError:
        return None


def steam_libraries(steam: pathlib.Path) -> list[pathlib.Path]:
    """Steam library folders, from steamapps/libraryfolders.vdf (the main folder first)."""
    libraries = [steam]
    vdf = steam / "steamapps" / "libraryfolders.vdf"
    if vdf.is_file():
        for match in re.finditer(r'"path"\s+"([^"]+)"', vdf.read_text(encoding="utf-8", errors="replace")):
            path = pathlib.Path(match.group(1).replace("\\\\", "\\"))
            if path not in libraries:
                libraries.append(path)
    return libraries


def find_game(steam: pathlib.Path) -> pathlib.Path | None:
    for library in steam_libraries(steam):
        if (library / "steamapps" / f"appmanifest_{STEAM_APP_ID}.acf").is_file():
            game = library / "steamapps" / "common" / "NieRAutomata"
            if game.is_dir():
                return game
    return None


def documents_folder() -> pathlib.Path | None:
    """The user's Documents folder, following a OneDrive redirection (SHGetKnownFolderPath)."""
    folder_id = uuid.UUID("{FDD39AD0-238F-46AF-ADB4-6C85480369C7}")  # FOLDERID_Documents
    guid = (ctypes.c_byte * 16).from_buffer_copy(folder_id.bytes_le)
    out = ctypes.c_wchar_p()
    if ctypes.windll.shell32.SHGetKnownFolderPath(ctypes.byref(guid), 0, None, ctypes.byref(out)) != 0:
        return None
    try:
        return pathlib.Path(out.value)
    finally:
        ctypes.windll.ole32.CoTaskMemFree(out)


def desktop_folders() -> list[pathlib.Path]:
    folders = []
    for name in ("{B4BFCC3A-DB2C-424C-B029-7FE99A87C641}", "{C4AA340D-F20F-4863-AFEF-F87EF2E6BA25}"):  # user, public
        guid = (ctypes.c_byte * 16).from_buffer_copy(uuid.UUID(name).bytes_le)
        out = ctypes.c_wchar_p()
        if ctypes.windll.shell32.SHGetKnownFolderPath(ctypes.byref(guid), 0, None, ctypes.byref(out)) == 0:
            folders.append(pathlib.Path(out.value))
            ctypes.windll.ole32.CoTaskMemFree(out)
    return folders


def shortcut_target(lnk: pathlib.Path) -> pathlib.Path | None:
    """Target of a .lnk file, through the WScript.Shell COM object (no extra Python package)."""
    # -Command takes no arguments: the path goes through an environment variable, never into the script text.
    script = "$s=(New-Object -ComObject WScript.Shell).CreateShortcut($env:NIERBENCH_LNK);" \
             "[Console]::OutputEncoding=[Text.Encoding]::UTF8;$s.TargetPath"
    try:
        out = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-Command", script],
                             env=os.environ | {"NIERBENCH_LNK": str(lnk)},
                             capture_output=True, timeout=30, check=True).stdout.decode("utf-8").strip()
    except (OSError, subprocess.SubprocessError):
        return None
    return pathlib.Path(out) if out else None


def launcher_from_nams(nams_exe: pathlib.Path) -> pathlib.Path | None:
    """<launcher>/assets/bins/NAMS.exe -> <launcher>."""
    if nams_exe.name.lower() != "nams.exe":
        return None
    bins = nams_exe.parent
    if bins.name.lower() == "bins" and bins.parent.name.lower() == "assets":
        return bins.parent.parent
    return None


def find_launcher() -> tuple[pathlib.Path | None, str]:
    for desktop in desktop_folders():
        lnk = desktop / SHORTCUT_NAME
        if lnk.is_file():
            target = shortcut_target(lnk)
            launcher = launcher_from_nams(target) if target else None
            if launcher and (launcher / "assets" / "bins" / "NAMS.exe").is_file():
                return launcher, f"detected: desktop shortcut \"{SHORTCUT_NAME}\""
            return None, f"not found: the shortcut \"{SHORTCUT_NAME}\" does not point to assets\\bins\\NAMS.exe"
    return None, f"not found: no desktop shortcut \"{SHORTCUT_NAME}\"; set [paths] launcher in local.toml"


def default_backup_root() -> pathlib.Path:
    """Outside the repository, never synced by OneDrive (SPEC_BENCH.md § 6.3)."""
    base = os.environ.get("LOCALAPPDATA") or str(pathlib.Path.home() / "AppData" / "Local")
    return pathlib.Path(base) / "nier-fsr-yp" / "bench"


# --- loading -------------------------------------------------------------------------------------------------------

def read_local(path: pathlib.Path = LOCAL_TOML) -> dict[str, str]:
    if not path.is_file():
        return {}
    with path.open("rb") as f:
        data = tomllib.load(f)
    section = data.get("paths", {})
    unknown = sorted(set(section) - set(KEYS))
    if unknown:
        raise BenchError(E_CONFIG_KEY, f"unknown key(s) in {path.name} [paths]: {', '.join(unknown)}")
    return {k: v for k, v in section.items() if isinstance(v, str) and v.strip()}


def load(local: pathlib.Path = LOCAL_TOML) -> Paths:
    given = read_local(local)

    def pick(key, detect):
        if key in given:
            return Found(pathlib.Path(given[key]), "local.toml")
        return detect()

    def detect_steam():
        path = _steam_from_registry()
        return Found(path, "detected: registry HKCU\\Software\\Valve\\Steam") if path \
            else Found(None, "not found: Steam is not in the registry")

    steam = pick("steam", detect_steam)

    def detect_game():
        if not steam.path:
            return Found(None, "not found: needs the Steam folder")
        path = find_game(steam.path)
        return Found(path, "detected: Steam libraries") if path \
            else Found(None, f"not found: app {STEAM_APP_ID} is in no Steam library")

    def detect_saves():
        docs = documents_folder()
        return Found(docs / "My Games" / "NieR_Automata", "detected: Documents known folder") if docs \
            else Found(None, "not found: no Documents folder")

    def detect_launcher():
        path, source = find_launcher()
        return Found(path, source)

    return Paths(
        steam=steam,
        game=pick("game", detect_game),
        saves=pick("saves", detect_saves),
        launcher=pick("launcher", detect_launcher),
        backup_root=pick("backup_root", lambda: Found(default_backup_root(), "default: %LOCALAPPDATA%")),
    )


# --- Steam Cloud ---------------------------------------------------------------------------------------------------

def steam_cloud_files(steam: pathlib.Path) -> dict[str, list[str]]:
    """For each Steam account with NieR's cloud cache: the save files Steam Cloud tracks (remotecache.vdf)."""
    found = {}
    userdata = steam / "userdata"
    if not userdata.is_dir():
        return found
    for cache in userdata.glob(f"*/{STEAM_APP_ID}/remotecache.vdf"):
        text = cache.read_text(encoding="utf-8", errors="replace")
        found[cache.parent.parent.name] = re.findall(r'^\s*"([^"]+\.[A-Za-z0-9]+)"\s*$', text, re.MULTILINE)
    return found


def steam_cloud_disabled(steam: pathlib.Path, account: str) -> bool:
    """True if the per-game "Keep game saves in the Steam Cloud" switch is off (sharedconfig.vdf)."""
    shared = steam / "userdata" / account / "7" / "remote" / "sharedconfig.vdf"
    if not shared.is_file():
        return False
    text = shared.read_text(encoding="utf-8", errors="replace")
    block = re.search(rf'"{STEAM_APP_ID}"\s*\{{([^{{}}]*)\}}', text)
    return bool(block and re.search(r'"cloudenabled"\s+"0"', block.group(1)))
