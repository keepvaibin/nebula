"""both_paths_test.py: the gate's paths/<renderer> judge (tools/gate/both_paths.py, R3.2a), without the game.

    python -X utf8 -I tools/gate/tests/both_paths_test.py

A run's pictures folder made by hand: a kept picture with equal .old and .new pictures passes, and so does one a channel
apart by the tolerance of 1; the plant of R3.2a (one pixel 8/255 apart, NEBULA_TEST_PATHS_PLANT) fails the test, naming
the stop, the picture, the renderer and the groups, with the difference picture kept; a picture without its pair, half a
pair, a pair without its picture, pictures of two sizes and a run that kept none fail too; a test that did not pass is
left as it was.
The internal display copies a run leaves beside each picture and side (*.display.png) are not judged.
"""
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import both_paths  # noqa: E402

SUITE, TEST, RENDERER = "tour-paths", "001-CosmosRoom-1", "vulkan"


def png(path, size=(16, 8), moved=None):
    """A picture of `size`, its pixel (3, 2) moved by `moved` in red."""
    from PIL import Image
    image = Image.new("RGB", size, (100, 150, 200))
    if moved:
        image.putpixel((3, 2), (100 + moved, 150, 200))
    image.save(path)


class Judge(unittest.TestCase):
    def setUp(self):
        self.work = pathlib.Path(tempfile.mkdtemp())
        self.folder = self.work / "runs" / SUITE / TEST / RENDERER / "pictures"
        self.folder.mkdir(parents=True)

    def judge(self, kind="pass"):
        return both_paths.pair_results(self.work, SUITE, RENDERER, {TEST: (kind, "")}, "plain-unlit")[TEST]

    def pair(self, name, moved=None, new_size=(16, 8)):
        png(self.folder / (name + ".png"))
        png(self.folder / (name + ".old.png"))
        png(self.folder / (name + ".new.png"), new_size, moved)

    def test_equal_pairs_pass(self):
        self.pair("arrive")
        self.pair("after")
        self.assertEqual(self.judge(), ("pass", ""))

    def test_the_tolerance_is_one(self):
        self.pair("arrive", moved=1)
        self.assertEqual(self.judge(), ("pass", ""))
        self.pair("after", moved=2)
        self.assertEqual(self.judge()[0], "fail")

    def test_the_plant_is_refused_by_name(self):
        self.pair("arrive")
        self.pair("after", moved=8)
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        for word in ("tour-paths/001-CosmosRoom-1", "the picture after", "vulkan", "plain-unlit", "1 pixels past 1", "largest 8"):
            self.assertIn(word, why)
        self.assertTrue((self.folder / "after.paths-difference.png").is_file(), "the difference picture is kept")
        self.assertFalse((self.folder / "arrive.paths-difference.png").exists(), "none for an equal pair")

    def test_a_missing_side_fails(self):
        png(self.folder / "arrive.png")
        png(self.folder / "arrive.old.png")
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("arrive.new", why)

    def test_a_picture_without_its_pair_fails(self):
        png(self.folder / "arrive.png")
        self.assertEqual(self.judge()[0], "fail")

    def test_a_pair_without_its_picture_fails(self):
        self.pair("arrive")
        png(self.folder / "gone.old.png")
        png(self.folder / "gone.new.png")
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("gone.", why)

    def test_two_sizes_fail(self):
        self.pair("arrive", new_size=(8, 8))
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("sizes differ", why)

    def test_no_picture_kept_fails(self):
        self.assertEqual(self.judge()[0], "fail")

    def test_the_display_copies_are_not_judged(self):
        # As a run leaves them: each picture and each side with its internal display copy (<name>.ppm.display.png), which
        # tools/gate/pictures.py does not judge either; a difference in one is no fault, a difference in the picture is.
        self.pair("arrive")
        for name in ("arrive.ppm.display", "arrive.old.ppm.display"):
            png(self.folder / (name + ".png"))
        png(self.folder / "arrive.new.ppm.display.png", moved=8)
        self.assertEqual(self.judge(), ("pass", ""))
        self.pair("after", moved=8)
        self.assertEqual(self.judge()[0], "fail")

    def test_a_test_that_did_not_pass_is_left(self):
        self.pair("after", moved=8)
        self.assertEqual(self.judge("fail"), ("fail", ""))


if __name__ == "__main__":
    unittest.main()
