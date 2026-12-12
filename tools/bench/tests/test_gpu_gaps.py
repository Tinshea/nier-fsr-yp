"""gpu_gaps.py on made-up frames of 10 ms: 2 ms nobody asked for, 1 ms asked for but not started, a second queue."""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import gpu_gaps as gg  # noqa: E402


def frames(count):
    out = []
    for f in range(count):
        t = f * 10000
        out += [f"S,{f},0,0,3,7,{t},{t + 100},{t + 4000}",
                f"S,{f},0,0,1,7,{t + 6000},{t + 6000},{t + 8000}",   # 2 ms idle, submitted late
                f"S,{f},0,0,1,9,{t + 7000},{t + 9000},{t + 10100}",  # 1 ms idle, submitted long before
                f"S,{f},1,2,1,9,{t + 200},{t + 300},{t + 3000}",     # beside the first one: changes nothing
                f"P,{f},{t + 9500}"]
    return out


class GpuGaps(unittest.TestCase):
    def test_idle(self):
        presents, work = gg.parse(frames(10))
        gaps = gg.idle(work, 9500, 99500)
        self.assertAlmostEqual(sum(g[1] for g in gaps) / 9, 3000)
        self.assertAlmostEqual(sum(g[2] for g in gaps) / 9, 2000)

    def test_report(self):
        text = "\n".join(gg.report(*gg.parse(frames(10)), 0))
        self.assertIn("9 frames of 10.00 ms", text)
        self.assertIn("card idle: 3.000 ms a frame (30.0 %), of which 2.000 ms with nothing submitted yet", text)
        self.assertIn("queue 0 type 0 rank  2: 2.000 ms", text)

    def test_too_short(self):
        with self.assertRaises(ValueError):
            gg.report(*gg.parse(frames(1)), 0)


if __name__ == "__main__":
    unittest.main()
