"""both_paths_test.py: the gate's paths/<renderer> judge (tools/gate/both_paths.py, R3.2a), without the game.

    python -X utf8 -I tools/gate/tests/both_paths_test.py [--work FOLDER]

Two run folders made by hand, the normal tour's and the second run's with `paths new`: equal pictures and step hashes pass, and
so do pictures a channel apart by the tolerance of 1; the plant of R3.2a (one pixel 8/255 apart, NEBULA_TEST_PATHS_PLANT) fails
the stop, naming the stop, the picture, the renderer and the groups, with the difference picture kept in the second run; a
picture in one run only, pictures of two sizes, a run that kept none, step hashes that differ and a normal run that did not pass
fail too; a test of the second run that did not pass is left as it was. The internal display copies (*.display.png) are not judged.
"""
import json
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import both_paths  # noqa: E402

SUITE, NORMAL_SUITE, TEST, RENDERER = "tour-paths", "tour", "001-CosmosRoom-1", "vulkan"


def png(path, size=(16, 8), moved=None):
    """A picture of `size`, its pixel (3, 2) moved by `moved` in red."""
    from PIL import Image
    image = Image.new("RGB", size, (100, 150, 200))
    if moved:
        image.putpixel((3, 2), (100 + moved, 150, 200))
    image.save(path)


def run(folder, kind="pass", hashes=("a1", "b2", "c3")):
    """A run folder as luma_test.py leaves it: result.json, and facts.jsonl with a step hash a frame."""
    (folder / "pictures").mkdir(parents=True)
    (folder / "result.json").write_text(json.dumps({"test": TEST, "renderer": RENDERER, "kind": kind}), encoding="utf-8")
    facts = [{"frame": i + 1, "key": "hash.step", "value": {"h": h, "actors": 40}} for i, h in enumerate(hashes)]
    (folder / "facts.jsonl").write_text("".join(json.dumps(f) + "\n" for f in facts), encoding="utf-8")


class Judge(unittest.TestCase):
    def setUp(self):
        self.work = pathlib.Path(tempfile.mkdtemp())
        self.normal_work = pathlib.Path(tempfile.mkdtemp())
        self.run = self.work / "runs" / SUITE / TEST / RENDERER
        self.normal = self.normal_work / "runs" / NORMAL_SUITE / TEST / RENDERER
        run(self.run)
        run(self.normal)
        self.folder, self.normal_folder = self.run / "pictures", self.normal / "pictures"

    def judge(self, kind="pass"):
        return both_paths.held_results(self.work, SUITE, self.normal_work, NORMAL_SUITE, RENDERER, {TEST: (kind, "")},
                                       "plain-unlit")[TEST]

    def picture(self, name, moved=None, size=(16, 8)):
        png(self.normal_folder / (name + ".png"))
        png(self.folder / (name + ".png"), size, moved)

    def test_the_facts_are_read_as_step_hashes(self):
        # The hand-made facts are what step_hash.read_facts reads: three steps, so the hash comparison below is a real one.
        import step_hash
        self.assertEqual(len(step_hash.read_facts(self.run)[0]), 3)

    def test_equal_runs_pass(self):
        self.picture("arrive")
        self.picture("after")
        self.assertEqual(self.judge(), ("pass", ""))

    def test_the_tolerance_is_one(self):
        self.picture("arrive", moved=1)
        self.assertEqual(self.judge(), ("pass", ""))
        self.picture("after", moved=2)
        self.assertEqual(self.judge()[0], "fail")

    def test_the_plant_is_refused_by_name(self):
        self.picture("arrive")
        self.picture("after", moved=8)
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        for word in ("tour-paths/001-CosmosRoom-1", "the picture after", "vulkan", "plain-unlit", "1 pixels past 1", "largest 8"):
            self.assertIn(word, why)
        self.assertTrue((self.folder / "after.paths-difference.png").is_file(), "the difference picture is kept")
        self.assertFalse((self.folder / "arrive.paths-difference.png").exists(), "none for an equal picture")
        self.assertFalse(any(self.normal_folder.glob("*difference*")), "the normal run is left as it was")

    def test_a_picture_in_the_normal_run_only_fails(self):
        self.picture("arrive")
        png(self.normal_folder / "after.png")
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("after is in the normal run only", why)

    def test_a_picture_in_the_second_run_only_fails(self):
        self.picture("arrive")
        png(self.folder / "after.png")
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("after is in the run with the new path of plain-unlit only", why)

    def test_two_sizes_fail(self):
        self.picture("arrive", size=(8, 8))
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("sizes differ", why)

    def test_no_picture_kept_fails(self):
        self.assertEqual(self.judge()[0], "fail")

    def test_step_hashes_that_differ_fail(self):
        self.picture("arrive")
        facts = (self.run / "facts.jsonl").read_text(encoding="utf-8").replace('"h": "b2"', '"h": "b9"')
        (self.run / "facts.jsonl").write_text(facts, encoding="utf-8")
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("step hashes", why)
        self.assertIn("differs from step 2", why)

    def test_a_run_without_step_hashes_fails(self):
        self.picture("arrive")
        (self.normal / "facts.jsonl").unlink()
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("no hash.step facts", why)

    def test_a_normal_run_that_did_not_pass_fails(self):
        self.picture("arrive")
        (self.normal / "result.json").write_text(json.dumps({"test": TEST, "kind": "fail"}), encoding="utf-8")
        kind, why = self.judge()
        self.assertEqual(kind, "fail")
        self.assertIn("the normal run of the stop did not pass", why)

    def test_the_display_copies_are_not_judged(self):
        # As a run leaves them: each picture with its internal display copy (<name>.ppm.display.png), which tools/gate/pictures.py
        # does not judge either; a difference in one is no fault, a difference in the picture is.
        self.picture("arrive")
        png(self.normal_folder / "arrive.ppm.display.png")
        png(self.folder / "arrive.ppm.display.png", moved=8)
        self.assertEqual(self.judge(), ("pass", ""))
        self.picture("after", moved=8)
        self.assertEqual(self.judge()[0], "fail")

    def test_a_test_that_did_not_pass_is_left(self):
        self.picture("after", moved=8)
        self.assertEqual(self.judge("fail"), ("fail", ""))


def main():
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("both_paths_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
