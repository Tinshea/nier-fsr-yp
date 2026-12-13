import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))

import lanes  # noqa: E402

TEXT = """segment 10:00:00.000 looks 4
T 0 100 9.0 (present) main
T 1 200 9.0 worker
T 2 300 9.0 AMD FSR Presenter Thread
C 0 ntdll.dll+0x1 game.bin+0x20 game.bin+0x30
C 1 NAMS.exe+0x40
L 0 0 0:1000:0
L 1000 10 0:1000:0 2:1000
L 2000 20 0:0:0 1:800:1 2:1000
L 3000 30 0:500:0 1:700:1
"""


class Lanes(unittest.TestCase):
    def test_alone_and_waits(self):
        (segment,) = lanes.parse(TEXT.splitlines())
        r = lanes.study(segment)
        self.assertAlmostEqual(r["total"], 3.0)
        self.assertAlmostEqual(r["work"][0], 1.5)
        self.assertAlmostEqual(r["alone"][0], 1.0)  # AMD's thread does not count
        self.assertAlmostEqual(r["alone"][1], 0.8 + 0.2)
        self.assertNotIn(2, r["work"])
        self.assertEqual(r["waits"], {("game.bin+0x20 < game.bin+0x30", "worker"): 1.0})


if __name__ == "__main__":
    unittest.main()
