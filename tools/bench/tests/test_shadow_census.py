"""shadow_census.py on a made-up scene: light straight down, camera at the origin looking along -z."""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import shadow_census as sc  # noqa: E402

IDENTITY = [1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1]


def light(half: float, centre_z: float) -> list:
    """World x -> square x, world -z -> square y."""
    return [1 / half, 0, 0, 0, 0, 0, -1 / half, -centre_z / half, 0, -0.001, 0, 0.5, 0, 0, 0, 1]


def scene(draws=()) -> str:
    matrices = [light(10, 5), light(20, 15), light(60, 50), light(400, 300)]
    block = [10, 20, 100, 600] + [0.0] * 8 + IDENTITY + [v for m in matrices for v in m]
    lines = ["block " + " ".join(map(str, block)), "view " + " ".join(map(str, IDENTITY)),
             "projection " + " ".join(map(str, IDENTITY))]
    lines += ["light 3 " + " ".join(map(str, matrices[3]))]
    lines += [f"draw {c} 86c1ddec00000000 s {n} 1 abc " + " ".join(map(str, (x0, x1, y0, y1, 0, 1) * 2))
              for c, n, x0, x1, y0, y1 in draws]
    return "\n".join(lines + ["end"]) + "\n"


class ShadowCensus(unittest.TestCase):
    def setUp(self):
        self.regions = sc.Regions(sc.parse(scene()))

    def needed(self, *box, c=3, margin=0.0):
        return self.regions.needed(c, (*box, 0, 1), margin)

    def test_in_front_of_the_camera_is_needed(self):
        self.assertTrue(self.needed(-0.05, 0.05, 0.0, 0.1))  # 300 m ahead

    def test_behind_the_camera_is_not(self):
        self.assertFalse(self.needed(-0.05, 0.05, -0.95, -0.80))

    def test_beside_the_view_is_not_until_the_margin_reaches_it(self):
        # 200 m ahead (y = -0.25) the view is 200 m wide on each side (x = 0.5).
        self.assertFalse(self.needed(0.55, 0.60, -0.26, -0.25))
        self.assertTrue(self.needed(0.55, 0.60, -0.26, -0.25, margin=0.1))

    def test_outside_the_square_is_not(self):
        self.assertFalse(self.needed(1.2, 1.5, 0.0, 0.1))

    def test_a_mesh_crossing_the_view_is_needed(self):
        self.assertTrue(self.needed(-5, 5, -5, 5))

    def test_under_the_nearer_cascade_is_not(self):
        # Cascade 2 covers 60 m around (0, 50): on cascade 3, x within 0.147, y from -0.772 to -0.478.
        rect = self.regions.inner[3]
        for value, expected in zip(rect, (-0.147, 0.147, -0.772, -0.478)):
            self.assertAlmostEqual(value, expected, places=3)
        self.assertFalse(self.needed(-0.02, 0.02, -0.65, -0.62))  # 40 to 52 m ahead
        self.assertTrue(self.needed(-0.02, 0.02, -0.52, -0.49))  # 92 to 104 m: the scatter reads it

    def test_read_share(self):
        for c in range(4):
            self.assertTrue(0 < self.regions.read_share(c) < 1)

    def test_report_weighs_by_indices(self):
        census = sc.parse(scene([(3, 900, -0.05, 0.05, -0.95, -0.80), (3, 100, -0.05, 0.05, 0.0, 0.1)]))
        shares = sc.report("test", census)
        self.assertAlmostEqual(shares[(5.0, 3, 0.02, "exact")], 0.9)
        self.assertAlmostEqual(max(sc.same_matrices(census)), 0, places=6)

    def test_unknown_box_and_cut_file(self):
        text = scene().replace("end\n", "draw 1 ab s 30 2 ff ? formats 0/0/0\nend\n")
        draw = sc.parse(text).draws[0]
        self.assertEqual((draw.indices, draw.exact, draw.why), (60, None, "formats 0/0/0"))
        with self.assertRaises(ValueError):
            sc.parse(scene().replace("end\n", ""))


if __name__ == "__main__":
    unittest.main()
