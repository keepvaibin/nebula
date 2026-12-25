#!/usr/bin/env python3
"""tools/gate/rt_places.py refuses each kind of wrong ray traced picture and passes right ones; and the suite it judges
(tests/rt-places) asks for what it reads."""

import json
import pathlib
import sys
import tempfile
import unittest

import numpy as np
from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))

import rt_places  # noqa: E402

SUITE = HERE.parents[2] / "tests" / "rt-places"
LINE = "[   12.000] [rt] frame 600: coverage {0:.1f}% ({1} of 1000000 drawn scene pixels named; the sky's 0; left out {2}), de-baked 0\n"


LIGHT = "[   12.000] [rt] frame 600: light: sun {0:.3f} {0:.3f} {0:.3f}, sky 0.120 0.126 0.160 (dome mean 0.000)\n"


def log(named=1000000, left=0, started=True, sun=0.9, extra="") -> str:
    head = "[    1.000] [rt] ray tracing started\n" if started else "[    1.000] [rt] the raster is shown\n"
    return head + LINE.format(named / 10000, named, left) + LIGHT.format(sun) + extra


def scene(seed: int) -> np.ndarray:
    """A picture with ground, sky and grain: nothing full white, full black, pink or cyan."""
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[0:384, 0:640]
    im = np.stack([60 + x // 8, 90 + y // 8, 120 + (x + y) // 16], -1).astype(np.float32)
    im += rng.integers(-12, 13, im.shape)
    return np.clip(im, 4, 250).astype(np.uint8)


def run_folder(root: pathlib.Path, seed=1, said=None, **pictures) -> pathlib.Path:
    folder = root / "factory" / "d3d12"
    (folder / "pictures").mkdir(parents=True)
    (folder / "run.log").write_text(log() if said is None else said, encoding="utf-8")
    base = scene(seed)
    rng = np.random.default_rng(seed + 100)
    for name in rt_places.PICTURES:
        im = base
        if name == "moved":     # not settled yet: a little more grain
            im = np.clip(base.astype(np.int16) + rng.integers(-6, 7, base.shape), 4, 250).astype(np.uint8)
        im = pictures.get(name, lambda a: a)(im.copy())
        if im is not None:
            Image.fromarray(im).save(folder / "pictures" / f"{name}.png")
    return folder


def dots(colour, count=60):
    def plant(im):
        for n in range(count):
            im[20 + 5 * (n % 10), 20 + 9 * (n // 10) + 40 * (n % 3)] = colour
        return im
    return plant


def box(colour, x0=0, y0=0, x1=640, y1=384):
    def plant(im):
        im[y0:y1, x0:x1] = colour
        return im
    return plant


def shifted(x0, y0, x1, y1, by):
    def plant(im):
        im[y0:y1, x0:x1] = np.clip(im[y0:y1, x0:x1].astype(np.int16) + by, 4, 250).astype(np.uint8)
        return im
    return plant


def both(plant):
    """The same fault in the two settled pictures and in the moved one: a picture wrong all the time."""
    return {name: plant for name in rt_places.PICTURES}


class Judge(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.tmp.name)

    def tearDown(self):
        self.tmp.cleanup()

    def faults(self, **how) -> list:
        with tempfile.TemporaryDirectory(dir=self.root) as folder:
            return rt_places.judge_folder(run_folder(pathlib.Path(folder), **how), "factory")

    def test_ten_right_pictures_pass(self):
        for seed in range(10):
            self.assertEqual(self.faults(seed=seed), [], seed)

    def test_each_wrong_picture_is_refused(self):
        planted = [
            ("ray tracing did not run", dict(said=log(started=False))),
            ("device was lost", dict(said=log(extra="[ 13.0] d3d12: DEVICE REMOVED 0x887a0005\n"))),
            ("missing from the surface buffer", dict(said=log(named=900000))),
            ("left out of the tracing", dict(said=log(left=20000))),
            ("far off paper white", dict(said=log(sun=2.6))),
            ("far off paper white", dict(said=log(sun=0.05))),
            ("black holes", both(dots((0, 0, 0)))),
            ("pink dots", both(dots((255, 20, 255)))),
            ("cyan dots", both(dots((10, 255, 255)))),
            ("full white", both(box((255, 255, 255), 0, 0, 640, 60))),
            ("full black", both(box((0, 0, 0), 0, 0, 640, 140))),
            ("standing still differ", dict(again=shifted(0, 0, 640, 100, 40))),
            ("left behind", dict(moved=shifted(200, 100, 392, 292, 90))),
            ("no picture `again`", dict(again=lambda im: None)),
            ("differ in size", dict(again=lambda im: im[:320])),
        ]
        for words, how in planted:
            found = self.faults(**how)
            self.assertTrue(any(words in f for f in found), f"{words}: {found}")

    def test_no_log_and_no_coverage_fail(self):
        folder = run_folder(self.root)
        (folder / "run.log").unlink()
        self.assertIn("no run.log", rt_places.judge_folder(folder, "factory"))
        (folder / "run.log").write_text("[rt] ray tracing started\n", encoding="utf-8")
        self.assertIn("the log has no coverage of a drawn scene", rt_places.judge_folder(folder, "factory"))

    def test_the_gate_judges_only_runs_that_passed(self):
        folder = run_folder(self.root, said=log(started=False))
        out = rt_places.judge(lambda test: folder, {"factory": ("pass", ""), "dark-room": ("tool", "no result.json")})
        self.assertEqual(out["factory"][0], "fail")
        self.assertIn("ray tracing did not run", out["factory"][1])
        self.assertEqual(out["dark-room"], ("tool", "no result.json"))


class Suite(unittest.TestCase):
    def test_every_place_asks_for_what_the_judge_reads(self):
        names = json.loads((SUITE / "suite.json").read_text(encoding="utf-8"))["tests"]
        self.assertGreaterEqual(len(names), 18)
        for name in names:
            test = json.loads((SUITE / name / "test.json").read_text(encoding="utf-8"))
            self.assertEqual(test["name"], name)
            self.assertIn("GALAXY_LOOK=ray_traced", test["settings"], name)
            self.assertIn("rt-frame-counts", test["diagnostics"], name)
            self.assertEqual([s["picture"] for s in test["steps"] if "picture" in s], list(rt_places.PICTURES), name)
            self.assertTrue(any(s.get("freeze") for s in test["steps"]), name)
        for name in rt_places.PLACES:
            self.assertIn(name, names, "a limit for a place that is not played")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])      # the gate gives every self-test --work
