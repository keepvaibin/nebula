"""gate_tour_test.py: the tour's tests (tools/gate/gate_tour.py) say which pictures are black, without the game.

    python -X utf8 -I tools/gate/tests/gate_tour_test.py

  the_black_pictures_are_declared   the stops of gate_tour.BLACK_AFTER are the ones whose approved picture is black, on every disc and
                                    renderer, and no other picture of the tour is (a stop too many and one too few both fail it)
  the_runner_takes_the_declaration  luma_test.py reads each of those tests, in the PC's window and a device's, as a picture that may be of
                                    one colour, and no other stop's test says so
Exit 0 when every case holds.
"""
import hashlib
import json
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path[:0] = [str(HERE.parent), str(TREE / "tools" / "lumacore")]
import gate_tour  # noqa: E402
import luma_test  # noqa: E402
import pictures  # noqa: E402


def black(width, height):
    return pictures.pixel_hash(width, height, bytes(width * height * 3))


class GateTour(unittest.TestCase):
    def test_the_black_pictures_are_declared(self):
        names = dict(zip(gate_tour.test_names(), ((stage, scenario) for _, stage, scenario in gate_tour.stops())))
        seen = {}
        for (place, suite, test, _, picture), (width, height, sha) in pictures.read_manifest(pictures.MANIFEST)[1].items():
            if suite.split("-")[0] != "tour" or place != "pc":
                continue
            stop = names[test.partition("-")[2] if suite != "tour" else test]  # a disc's tests carry its name first
            seen.setdefault((stop, picture), set()).add(sha == black(width, height))
        self.assertEqual(len(seen), 2 * len(names))
        self.assertEqual({k for k, v in seen.items() if True in v}, {(stop, "after") for stop in gate_tour.BLACK_AFTER})
        self.assertTrue(all(len(v) == 1 for v in seen.values()), "black on one disc or renderer only")

    def test_the_runner_takes_the_declaration(self):
        for window in (None, (2960, 1848)):
            with tempfile.TemporaryDirectory() as folder:
                suite = gate_tour.write(pathlib.Path(folder) / "tour", window=window)
                said = set()
                for name in json.loads(suite.read_text(encoding="utf-8"))["tests"]:
                    test = luma_test.read_test(suite.parent / name)
                    if any(c.get("one_colour") and c["picture"] == "after" for c in test["expect"]):
                        said.add(name)
                self.assertEqual(said, {"076-PhantomGalaxy-4", "084-SandClockGalaxy-3"})


if __name__ == "__main__":
    result = unittest.main(argv=[sys.argv[0]], exit=False).result      # the gate gives every self-test --work
    print("gate_tour_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
