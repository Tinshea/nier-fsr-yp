"""paths.py and presentmon.py on fake folders: local.toml, Steam libraries, launcher, Steam Cloud, PresentMon lock."""
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))

import paths  # noqa: E402
import presentmon  # noqa: E402
from errors import E_CONFIG_KEY, BenchError  # noqa: E402


class PathsTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self._tmp.name)

    def tearDown(self):
        self._tmp.cleanup()

    def test_local_toml(self):
        local = self.root / "local.toml"
        local.write_text('[paths]\ngame = "X:\\\\Games\\\\NieRAutomata"\nsaves = ""\n', encoding="utf-8")
        self.assertEqual(paths.read_local(local), {"game": "X:\\Games\\NieRAutomata"})
        local.write_text('[paths]\ngmae = "typo"\n', encoding="utf-8")
        with self.assertRaises(BenchError) as e:
            paths.read_local(local)
        self.assertEqual(e.exception.code, E_CONFIG_KEY)
        self.assertEqual(paths.read_local(self.root / "absent.toml"), {})

    def test_local_toml_wins_over_detection(self):
        local = self.root / "local.toml"
        local.write_text('[paths]\nsteam = "S:\\\\Steam"\ngame = "G:\\\\NieR"\nsaves = "V:\\\\Saves"\n'
                         'launcher = "L:\\\\YP"\nbackup_root = "B:\\\\bk"\n', encoding="utf-8")
        p = paths.load(local)
        self.assertEqual(p.game.path, pathlib.Path("G:\\NieR"))
        self.assertEqual(p.game.source, "local.toml")
        self.assertEqual(p.plugins, pathlib.Path("L:\\YP\\assets\\bins\\plugins"))
        self.assertEqual(p.nier_fsr_json, pathlib.Path("G:\\NieR\\nams\\_internal\\nier_fsr.json"))
        self.assertEqual(p.bench_dir, pathlib.Path("L:\\YP\\assets\\bins\\plugins\\nier_fsr_bench"))

    def test_steam_libraries_and_game(self):
        steam = self.root / "Steam"
        other = self.root / "Lib2"
        (steam / "steamapps").mkdir(parents=True)
        (steam / "steamapps" / "libraryfolders.vdf").write_text(
            '"libraryfolders"\n{\n\t"0"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n\t"1"\n\t{\n\t\t"path"\t\t"%s"\n\t}\n}\n'
            % (str(steam).replace("\\", "\\\\"), str(other).replace("\\", "\\\\")), encoding="utf-8")
        self.assertEqual(paths.steam_libraries(steam), [steam, other])
        self.assertIsNone(paths.find_game(steam))
        (other / "steamapps" / "common" / "NieRAutomata").mkdir(parents=True)
        (other / "steamapps" / "appmanifest_524220.acf").write_text("", encoding="utf-8")
        self.assertEqual(paths.find_game(steam), other / "steamapps" / "common" / "NieRAutomata")

    def test_launcher_from_nams(self):
        launcher = pathlib.Path("D:\\Any\\YoRHa Protocol Launcher")
        self.assertEqual(paths.launcher_from_nams(launcher / "assets" / "bins" / "NAMS.exe"), launcher)
        self.assertIsNone(paths.launcher_from_nams(launcher / "NAMS.exe"))
        self.assertIsNone(paths.launcher_from_nams(launcher / "assets" / "bins" / "other.exe"))

    def test_steam_cloud(self):
        steam = self.root / "Steam"
        app = steam / "userdata" / "123" / "524220"
        app.mkdir(parents=True)
        (app / "remotecache.vdf").write_text(
            '"524220"\n{\n\t"ChangeNumber"\t\t"35"\n\t"My Games/NieR_Automata/SlotData_0.dat"\n\t{\n'
            '\t\t"size"\t\t"235980"\n\t}\n\t"My Games/NieR_Automata/SystemData.dat"\n\t{\n\t}\n}\n', encoding="utf-8")
        self.assertEqual(paths.steam_cloud_files(steam), {
            "123": ["My Games/NieR_Automata/SlotData_0.dat", "My Games/NieR_Automata/SystemData.dat"]})
        self.assertFalse(paths.steam_cloud_disabled(steam, "123"))
        shared = steam / "userdata" / "123" / "7" / "remote"
        shared.mkdir(parents=True)
        (shared / "sharedconfig.vdf").write_text(
            '"apps"\n{\n\t"524220"\n\t{\n\t\t"cloudenabled"\t\t"0"\n\t}\n\t"10"\n\t{\n\t}\n}\n', encoding="utf-8")
        self.assertTrue(paths.steam_cloud_disabled(steam, "123"))


class PresentMonTest(unittest.TestCase):
    def test_lock_and_verify(self):
        info = presentmon.lock()
        self.assertEqual(set(info), {"version", "file", "url", "sha256"})
        self.assertEqual(len(info["sha256"]), 64)
        self.assertTrue(info["url"].startswith("https://github.com/GameTechDev/PresentMon/releases/download/"))
        with tempfile.TemporaryDirectory() as tmp:
            with mock.patch.object(presentmon, "FOLDER", pathlib.Path(tmp)):
                self.assertFalse(presentmon.verify()[0])
                (pathlib.Path(tmp) / info["file"]).write_bytes(b"not presentmon")
                usable, why = presentmon.verify()
                self.assertFalse(usable)
                self.assertIn("SHA-256", why)


if __name__ == "__main__":
    unittest.main()
