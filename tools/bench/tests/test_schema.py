"""schema.py: a minimal valid results file, then the mistakes it must catch.

With the environment variable NIERBENCH_SAMPLE set (ctest), the file written by tests/bench_stats_test.cpp is checked
too: the C++ writer and the Python schema agree.
"""
import copy
import json
import os
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))

import schema  # noqa: E402

DIST = {"mean": 10.0, "median": 10.0, "stddev": 0.0, "p99": 10.0, "p999": 10.0, "max": 10.0, "count": 2}
VALID = {
    "schema_version": 1, "run_id": "r", "mode": "in_game", "preset": "dev_segment", "started": "2026-12-08T14:03:12",
    "system": {k: "" for k in schema.SYSTEM},
    "settings": {"nier_fsr": {"fsr": True, "upscaler": "4", "mode": "quality", "sharpness": 50,
                              "frame_generation": False, "reactive_mask": False, "object_velocity": False},
                 "lodmod": {"render_scale": 1}, "nier_fsr_file": None},
    "scenes": [{"id": "park_fireworks", "spawn_error_m": None, "segments": [{
        "name": "s", "variant": "", "seconds": 0.02, "warmup_seconds": 0, "frames_rendered": 2, "frames_warmup": 0,
        "frames_displayed": 2, "fps_rendered": {"mean": 100, "p1_low": 100, "p01_low": 100},
        "fps_displayed": {"mean": 100, "source": "rendered"}, "frame_ms": DIST, "stutters": 0,
        "stutters_per_min": 0, "pacing": {"mean_abs_diff_ms": 0, "share_over_1_5x": 0}, "gpu_ms": None,
        "fsr_cost_ms": None, "vram_mb": {"peak": None, "mean": None, "nonlocal_peak": None},
        "process_private_peak_mb": None, "cpu_threads": [], "uncap": "not_waited", "waited_uncap_s": 0,
        "flags": ["no_gpu_time"], "frame_times_ms": [10, 10], "gpu_times_ms": [None, None]}]}],
    "safety": None, "aborted": None,
}


class SchemaTest(unittest.TestCase):
    def test_valid(self):
        self.assertEqual(schema.validate(VALID), [])

    def broken(self, change):
        run = copy.deepcopy(VALID)
        change(run)
        return schema.validate(run)

    def test_mistakes(self):
        seg = lambda r: r["scenes"][0]["segments"][0]  # noqa: E731
        self.assertTrue(self.broken(lambda r: r.pop("system")))
        self.assertTrue(self.broken(lambda r: r.update(schema_version=2)))
        self.assertTrue(self.broken(lambda r: r.update(extra=1)))
        self.assertTrue(self.broken(lambda r: seg(r).update(frames_rendered=True)))
        self.assertTrue(self.broken(lambda r: seg(r).update(frame_times_ms=[10])))
        self.assertTrue(self.broken(lambda r: seg(r).update(flags=["weird"])))
        self.assertTrue(self.broken(lambda r: seg(r).update(uncap="maybe")))
        self.assertTrue(self.broken(lambda r: seg(r).update(frames_displayed=1)))
        self.assertTrue(self.broken(lambda r: r["settings"]["nier_fsr"].update(upscaler="3")))
        self.assertTrue(self.broken(lambda r: r.update(aborted={"code": "oops", "message": ""})))

    @unittest.skipUnless(os.environ.get("NIERBENCH_SAMPLE"), "set by ctest after bench_stats_test")
    def test_cpp_sample(self):
        run = json.loads(pathlib.Path(os.environ["NIERBENCH_SAMPLE"]).read_text(encoding="utf-8"))
        self.assertEqual(schema.validate(run), [])


if __name__ == "__main__":
    unittest.main()
