"""hidden_census.py on a made-up frame: a wall, an object behind it, one covered later, one off screen, glass."""
import contextlib
import io
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import hidden_census as hc  # noqa: E402


def line(kind, world, visible, primitives, vertices=100, blends=0):
    return (f"{kind} {1:016x} {2:016x} 4 1 {blends} 300 1 {3:016x} {world:016x} {visible} {vertices} "
            f"{primitives} {visible}")


FRAME = "\n".join([
    "frame 0 left_out 0 time 20:01:02",
    line("p", 1, 900, 50), line("p", 2, 0, 50), line("p", 3, 40, 50), line("p", 4, 0, 0), line("p", 0, 10, 5),
    line("s", 1, 900, 50), line("s", 2, 0, 50), line("s", 3, 0, 50), line("s", 4, 0, 0, vertices=700),
    line("s", 5, 7, 2, blends=1),
    "end"]) + "\n"


def quiet(text):
    with contextlib.redirect_stdout(io.StringIO()):
        return hc.report("test", hc.parse(text), True)


class HiddenCensus(unittest.TestCase):
    def test_groups(self):
        frame = hc.parse(FRAME)[0]
        self.assertEqual(frame.time, "20:01:02")
        groups, alone = hc.sort_frame(frame)
        count = {key: len(draws) for key, draws in groups.items()}
        self.assertEqual(count, {
            ("pre-pass", "seen"): 2, ("pre-pass", "hidden"): 1, ("pre-pass", "covered"): 1,
            ("pre-pass", "off screen"): 1, ("scene, opaque", "seen"): 1, ("scene, opaque", "hidden"): 2,
            ("scene, opaque", "off screen"): 1, ("scene, blended", "seen"): 1})
        self.assertEqual(alone, 1)  # the matrix that could not be read matches nothing

    def test_shares(self):
        shares = quiet(FRAME * 2)
        self.assertEqual(shares[("scene, opaque", "off screen")], (0.25, 0.7))
        self.assertEqual(shares[("pre-pass", "covered")], (0.2, 0.2))

    def test_skippable(self):
        def draw(kind, world, visible, pixel=hc.PLAIN_PREPASS):
            return (f"{kind} {1:016x} {pixel} 4 1 0 3000 1 {3:016x} {world:016x} {visible} 100 50 {visible}")
        other = "0" * 15 + "2"
        text = "\n".join(["frame 0 left_out 0 time 20:01:02",
                          draw("p", 1, 9), draw("p", 2, 0), draw("p", 3, 0), draw("p", 3, 0), draw("p", 4, 0, other),
                          draw("p", 5, 0), draw("s", 1, 0), draw("s", 2, 0), draw("s", 3, 0), draw("s", 4, 0),
                          draw("s", 5, 7), draw("s", 6, 0), "end"]) + "\n"
        self.assertEqual(hc.skippable(hc.parse(text)[0]), (2, 200, 1))  # 2, and 5 which was seen: an error to report

    def test_an_unfinished_frame_is_ignored(self):
        self.assertEqual(len(hc.parse(FRAME + FRAME[:-4])), 1)

    def test_an_empty_file(self):
        self.assertEqual(quiet(""), {})


if __name__ == "__main__":
    unittest.main()
