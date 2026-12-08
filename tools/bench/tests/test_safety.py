"""safety.py on a fake saves folder: copy, change, restore, and recovery after a simulated crash."""
import json
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))

import safety  # noqa: E402
from errors import (E_GAME_RUNNING, E_LEFTOVER_FLAG, E_PENDING_RESTORE, E_SAFETY_MISMATCH,  # noqa: E402
                    E_STEAM_NOT_RUNNING, BenchError)

NO_GAME = {"steam.exe", "explorer.exe"}


class SafetyTest(unittest.TestCase):
    def setUp(self):
        self._tmp = tempfile.TemporaryDirectory()
        root = pathlib.Path(self._tmp.name)
        self.saves = root / "My Games" / "NieR_Automata"
        self.saves.mkdir(parents=True)
        (self.saves / "SlotData_0.dat").write_bytes(b"player progress " * 1000)
        (self.saves / "GameData.dat").write_bytes(b"game data")
        (self.saves / "SystemData.dat").write_bytes(bytes(range(72)))
        self.nams = root / "nams"
        self.nams.mkdir()
        self.lodmod = self.nams / "lodmod.toml"
        self.lodmod.write_text("render_scale = 1.0\nfps_cap_in_events = true\n", encoding="utf-8")
        self.settings = self.nams / "_internal" / "nier_fsr.json"  # absent at first
        self.backup_root = root / "backups"
        self.state = root / "backups" / "state"
        self.targets = {"saves": self.saves, "lodmod.toml": self.lodmod, "nier_fsr.json": self.settings}

    def tearDown(self):
        self._tmp.cleanup()

    def originals(self):
        return {p: p.read_bytes() for p in self.saves.iterdir()} | {self.lodmod: self.lodmod.read_bytes()}

    def damage(self):
        """What a run could do: write the dedicated slot, change settings, even lose a file."""
        (self.saves / "SlotData_2.dat").write_bytes(b"scene save")
        (self.saves / "SlotData_0.dat").write_bytes(b"overwritten by mistake")
        (self.saves / "GameData.dat").unlink()
        self.lodmod.write_text("render_scale = 0.5\n", encoding="utf-8")
        self.settings.parent.mkdir(parents=True)
        self.settings.write_text('{"fsr": false}', encoding="utf-8")

    def assert_back_to(self, before):
        self.assertEqual(sorted(p.name for p in self.saves.iterdir()), sorted(p.name for p in before if p.parent == self.saves))
        for path, data in before.items():
            self.assertEqual(path.read_bytes(), data, path)
        self.assertFalse(self.settings.exists())

    def test_snapshot_writes_manifest_and_marker(self):
        manifest = safety.snapshot(self.targets, self.backup_root, self.state)
        data = json.loads(manifest.read_text(encoding="utf-8"))
        names = {e["name"]: e for e in data["entries"]}
        self.assertEqual(set(names["saves"]["files"]), {"SlotData_0.dat", "GameData.dat", "SystemData.dat"})
        self.assertEqual(names["saves"]["files"]["GameData.dat"], safety.sha256(self.saves / "GameData.dat"))
        self.assertFalse(names["nier_fsr.json"]["exists"])
        self.assertEqual(safety.pending(self.state), manifest)
        self.assertEqual(safety.compare(manifest), [])

    def test_restore_after_changes(self):
        before = self.originals()
        manifest = safety.snapshot(self.targets, self.backup_root, self.state)
        self.damage()
        self.assertGreaterEqual(len(safety.compare(manifest)), 5)
        report = safety.restore(manifest, self.state, processes=NO_GAME)
        self.assertTrue(report["all_identical"])
        self.assert_back_to(before)
        # Files the run created are moved aside, never deleted.
        extra = manifest.parent / "extra"
        self.assertEqual((extra / "saves" / "SlotData_2.dat").read_bytes(), b"scene save")
        self.assertEqual((extra / "nier_fsr.json" / "nier_fsr.json").read_text(encoding="utf-8"), '{"fsr": false}')
        self.assertIsNone(safety.pending(self.state))
        self.assertTrue(json.loads((manifest.parent / "safety.json").read_text(encoding="utf-8"))["all_identical"])

    def test_restore_when_nothing_changed(self):
        manifest = safety.snapshot(self.targets, self.backup_root, self.state)
        report = safety.restore(manifest, self.state, processes=NO_GAME)
        self.assertEqual(report["restored"], [])
        self.assertEqual(report["moved_to_extra"], [])

    def test_crash_then_recover(self):
        before = self.originals()
        safety.snapshot(self.targets, self.backup_root, self.state)
        self.damage()
        # The process dies here: no restore. The next run must refuse to start...
        with self.assertRaises(BenchError) as e:
            safety.snapshot(self.targets, self.backup_root, self.state)
        self.assertEqual(e.exception.code, E_PENDING_RESTORE)
        # ...and the recovery at the next start puts everything back.
        self.assertTrue(safety.recover_pending(self.state, processes=NO_GAME)["all_identical"])
        self.assert_back_to(before)
        self.assertIsNone(safety.recover_pending(self.state, processes=NO_GAME))

    def test_guarded_restores_on_exception(self):
        before = self.originals()
        with self.assertRaises(RuntimeError):
            with safety.guarded(self.targets, self.backup_root, self.state, processes=NO_GAME):
                self.damage()
                raise RuntimeError("run failed")
        self.assert_back_to(before)
        self.assertIsNone(safety.pending(self.state))

    def test_restore_refuses_while_game_runs(self):
        manifest = safety.snapshot(self.targets, self.backup_root, self.state)
        self.damage()
        with self.assertRaises(BenchError) as e:
            safety.restore(manifest, self.state, processes=NO_GAME | {"nams.exe"})
        self.assertEqual(e.exception.code, E_GAME_RUNNING)
        self.assertEqual((self.saves / "SlotData_0.dat").read_bytes(), b"overwritten by mistake")
        self.assertIsNotNone(safety.pending(self.state))

    def test_corrupt_backup_is_a_mismatch_and_keeps_the_marker(self):
        manifest = safety.snapshot(self.targets, self.backup_root, self.state)
        self.damage()
        (manifest.parent / "copy" / "saves" / "SlotData_0.dat").write_bytes(b"corrupted backup")
        with self.assertRaises(BenchError) as e:
            safety.restore(manifest, self.state, processes=NO_GAME)
        self.assertEqual(e.exception.code, E_SAFETY_MISMATCH)
        self.assertTrue(any("SlotData_0.dat" in d for d in e.exception.details))
        self.assertIsNotNone(safety.pending(self.state))
        self.assertFalse(json.loads((manifest.parent / "safety.json").read_text(encoding="utf-8"))["all_identical"])

    def test_two_snapshots_same_second_do_not_collide(self):
        import datetime
        now = datetime.datetime(2026, 12, 8, 14, 3, 12)
        first = safety.snapshot(self.targets, self.backup_root, self.state, now=now)
        safety.restore(first, self.state, processes=NO_GAME)
        second = safety.snapshot(self.targets, self.backup_root, self.state, now=now)
        self.assertNotEqual(first.parent, second.parent)

    def test_preflight(self):
        plugins = self.nams / "plugins"
        plugins.mkdir()
        self.assertEqual(safety.preflight(plugins, self.backup_root, processes=NO_GAME), [])
        (plugins / "nier_fsr_fgonly.flag").write_text("", encoding="utf-8")
        codes = {e.code for e in safety.preflight(plugins, self.backup_root, processes={"nams.exe"})}
        self.assertEqual(codes, {E_GAME_RUNNING, E_STEAM_NOT_RUNNING, E_LEFTOVER_FLAG})


if __name__ == "__main__":
    unittest.main()
