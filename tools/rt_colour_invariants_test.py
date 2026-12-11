"""rt_colour_invariants.py's own checks, run by ctest (galaxy_rt_colour_invariants_tests): pictures the same but for
light pass; planted, a box turned magenta (RTAAA-019's (129,64,106) over a grey-blue tower), a hue moved past 45
degrees (another colour; 30 passes), a beacon that stays dark where RT off's brightens and one that keeps its hue where RT off's turns are
refused; a lock box is scaled from 3840 wide to the picture's width."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import rt_colour_invariants as tool  # noqa: E402

BOX = (1680, 480, 2160, 840)


def picture(colour, size=(3840, 2160), box=BOX, rest=(40, 40, 50)):
    """A picture of `rest` with the lock box at 3840 wide filled with `colour`."""
    pixels = np.empty((size[1], size[0], 3), np.uint8)
    pixels[:, :] = rest
    s = size[0] / 3840
    x0, y0, x1, y1 = (int(round(v * s)) for v in box)
    pixels[y0:y1, x0:x1] = colour
    return pixels


def measure(colour, size=(3840, 2160)):
    return tool.measure(tool.box_pixels(picture(colour, size), BOX))


class Hue(unittest.TestCase):
    def test_light_alone_passes(self):
        self.assertEqual(tool.judge_hue(measure((150, 120, 60)), measure((100, 80, 40))), [])  # brighter, same hue

    def test_a_magenta_box_is_refused(self):
        faults = tool.judge_hue(measure((129, 64, 106)), measure((110, 125, 140)))
        self.assertTrue(any("magenta" in f for f in faults), faults)
        self.assertTrue(any("degrees" in f for f in faults), faults)

    def test_a_hue_past_the_limit_is_refused(self):
        self.assertEqual(tool.judge_hue(measure((200, 120, 40)), measure((200, 110, 40))), [])  # a few degrees
        self.assertEqual(tool.judge_hue(measure((200, 180, 40)), measure((200, 100, 40))), [])  # orange to yellow: 30
        self.assertTrue(tool.judge_hue(measure((60, 200, 40)), measure((200, 100, 40))))  # orange to green: another colour
        self.assertTrue(tool.judge_hue(measure((200, 40, 160)), measure((200, 40, 40))))  # red to pink-magenta

    def test_a_grey_box_has_no_hue_to_judge(self):
        self.assertEqual(tool.judge_hue(measure((120, 118, 121)), measure((80, 82, 79))), [])

    def test_the_box_scales_to_the_picture(self):
        small = measure((129, 64, 106), size=(2560, 1440))
        self.assertGreater(small.magenta, 0.99)  # the whole scaled box, nothing of the rest

    def test_the_command_reads_the_captures(self):
        with tempfile.TemporaryDirectory() as folder:
            cap = pathlib.Path(folder)
            locks = cap / "locks.tsv"
            locks.write_text("L-TOWER\tlk-tower\t1680 480 2160 840\tthe tower\nL-ARRIVE\tf:qa-sw-Egg\t1680 480 2160 840\tarrival\n",
                             encoding="utf-8")
            Image.fromarray(picture((110, 125, 140))).save(cap / "lk-tower-off-d3d12.png")
            Image.fromarray(picture((129, 64, 106))).save(cap / "lk-tower-on-d3d12.png")
            Image.fromarray(picture((90, 90, 40), (2560, 1440))).save(cap / "qa-sw-Egg-off-d3d12.png")
            Image.fromarray(picture((120, 120, 52), (2560, 1440))).save(cap / "qa-sw-Egg-on-d3d12.png")
            with contextlib.redirect_stdout(io.StringIO()) as out:
                self.assertEqual(tool.main(["hue", str(cap), str(locks)]), 1)
            self.assertIn("REFUSED L-TOWER", out.getvalue())
            self.assertNotIn("REFUSED L-ARRIVE", out.getvalue())
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(tool.main(["hue", str(cap), str(locks), "--only", "L-ARRIVE"]), 0)
                self.assertEqual(tool.main(["hue", str(cap), str(locks), "--api", "vulkan"]), 2)  # no pictures


class Beacon(unittest.TestCase):
    OFF = [(90, 20, 10), (200, 120, 40), (220, 200, 80), (240, 240, 200)]  # ember red to near white, brighter each

    def judge(self, on):
        return tool.judge_beacon([measure(c) for c in on], [measure(c) for c in self.OFF])

    def test_following_rt_off_passes(self):
        self.assertEqual(self.judge([(110, 25, 12), (230, 140, 45), (250, 228, 90), (255, 255, 215)]), [])

    def test_a_beacon_that_stays_dark_is_refused(self):
        faults = self.judge([(110, 25, 12), (230, 140, 45), (170, 100, 30), (255, 255, 215)])
        self.assertTrue(any("1 -> 3 Grand Stars: RT off brightens" in f for f in faults), faults)

    def test_a_beacon_that_keeps_its_colour_is_refused(self):
        faults = self.judge([(110, 25, 12), (180, 40, 20), (250, 228, 90), (255, 255, 215)])
        self.assertTrue(any("0 -> 1 Grand Stars: RT off's beacon turns" in f for f in faults), faults)

    def test_the_command_needs_all_four_counts(self):
        with tempfile.TemporaryDirectory() as folder:
            cap = pathlib.Path(folder)
            locks = cap / "locks.tsv"
            locks.write_text("".join(f"L-ASTRO-g{n}-beacon\tlk-astro-g{n}\t1680 480 2160 840\tbeacon\n" for n in tool.COUNTS),
                             encoding="utf-8")
            on = [(110, 25, 12), (230, 140, 45), (250, 228, 90), (255, 255, 215)]
            for n, a, b in zip(tool.COUNTS, on, self.OFF):
                Image.fromarray(picture(a)).save(cap / f"lk-astro-g{n}-on-d3d12.png")
                Image.fromarray(picture(b)).save(cap / f"lk-astro-g{n}-off-d3d12.png")
            with contextlib.redirect_stdout(io.StringIO()):
                self.assertEqual(tool.main(["beacon", str(cap), str(locks)]), 0)
            (cap / "lk-astro-g3-on-d3d12.png").unlink()
            with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(tool.main(["beacon", str(cap), str(locks)]), 2)


if __name__ == "__main__":
    unittest.main()
