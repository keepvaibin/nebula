"""runner_place_test.py: the runner's side of the gate's places (tools/lumacore/luma_test.py Place, mod_tests.py tell_gate), against the
gate's own (tools/gate/places.py), without the game."""
import json
import os
import pathlib
import sys
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE.parents[1] / "lumacore"))
import luma_test  # noqa: E402
import mod_tests  # noqa: E402
import places  # noqa: E402
sys.path.insert(0, str(HERE))
from places_test import Machine, Needs, until  # noqa: E402

TEST = {"folder": pathlib.Path("x") / "tests" / "mods" / "consent" / "6401-import"}


class RunnerSide(unittest.TestCase):
    def gate(self, **more):
        self.asked, self.told = [], []
        more.setdefault("most", 1)
        self.box = Machine()
        p = places.Places(self.box, Needs(), order=lambda place: self.asked.append(place) or (), say=lambda text: None,
                          failed=lambda *a: self.told.append(a), **more)
        self.addCleanup(p.close)
        env = {luma_test.PLACES: p.open(), "LUMA_TEST_CHECK": "mods/vulkan", "LUMA_TEST_BUILD": "sanitizer", "LUMA_TEST_ORIGIN": "lumalink/"}
        patch = mock.patch.dict(os.environ, env)
        patch.start()
        self.addCleanup(patch.stop)
        return p

    def test_without_a_gate_there_is_nothing_to_take(self):
        with mock.patch.dict(os.environ):
            os.environ.pop(luma_test.PLACES, None)
            with luma_test.Place(TEST, "vulkan") as place:
                place.started(5)
                self.assertEqual(place.limit(180), 180)
            mod_tests.tell_gate("a/b", "fail: x")

    def test_a_start_has_its_place_from_start_to_end(self):
        p = self.gate(usual=lambda place: 20.0)
        with luma_test.Place(TEST, "vulkan") as place:
            got = self.asked[0]
            self.assertEqual((got.renderer, got.build, got.check, got.test),
                             ("vulkan", "sanitizer", "mods/vulkan", "lumalink/consent/6401-import"))
            self.assertEqual(len(p.running), 1)
            place.started(41)
            self.assertTrue(until(lambda: p.running[0].pid == 41))
            self.assertEqual((place.limit(180), place.limit(30)), (60.0, 30), "three times its usual time, never over its own limit")
            place.usual = 2.0
            self.assertEqual(place.limit(180), 15.0, "and never under 15 s")
        self.assertTrue(until(lambda: not p.running))

    def test_the_place_goes_back_when_the_run_breaks(self):
        p = self.gate()
        with self.assertRaises(KeyError):
            with luma_test.Place(TEST, "d3d12"):
                raise KeyError("x")
        self.assertTrue(until(lambda: not p.running))

    def test_a_stopped_run_starts_no_game_and_blames_no_test(self):
        p = self.gate()
        p.stop("the run stops: rust failed")
        with self.assertRaisesRegex(luma_test.EnvRefused, "the run stops: rust failed"):
            luma_test.Place(TEST, "d3d12")

        def refused(*_):
            raise luma_test.EnvRefused("the game was not started: the run stops")
        with mock.patch.object(luma_test, "run_one", refused):
            verdict = luma_test.play_once({"continue_from": None}, "d3d12", None, pathlib.Path("none"), None)
        self.assertEqual((luma_test.kind_of(verdict[0]), verdict[6]), ("env", False), "the machine's kind, and not played once more")

    def test_a_gate_that_is_gone_is_the_machines_fault(self):
        p = self.gate()
        p.close()
        with self.assertRaisesRegex(luma_test.EnvRefused, "places did not answer|places are closed|run is over"):
            luma_test.Place(TEST, "d3d12")

    def test_a_mod_test_that_failed_twice_is_told(self):
        self.gate()
        mod_tests.tell_gate("consent/6401-import", "timeout: the menu\nwas not left")
        self.assertEqual(self.told, [("mods/vulkan", "consent/6401-import", "timeout: the menu\nwas not left")])


class PlayAgain(unittest.TestCase):
    """mod_tests.play_unit with a runner that is made up: `plays` holds the verdict of each play in turn."""

    def play(self, plays, again=True):
        import tempfile
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        root = pathlib.Path(folder.name)
        suite = root / "copy" / "consent"
        suite.mkdir(parents=True)
        told, said, checks = [], [], []

        def run_unit(args, unit, work):
            verdict, reason = plays.pop(0)
            run = unit["run_root"] / "runs" / "consent" / "6401" / "d3d12"
            run.mkdir(parents=True)
            (run / "result.json").write_text(json.dumps({"verdict": verdict, "reason": reason}), encoding="utf-8")
            checks.append(unit["tag"])
            return (0 if verdict == "pass" else 1), root / "log"
        args = mock.Mock(renderer="d3d12", play_again=again, dark_stop="")
        unit = {"origin": "", "prefix": "", "suite": suite, "tests": ["6401"], "run_root": root / "r", "index": 0, "tag": "",
                "judged": [("consent", suite, "6401", None, False)]}
        with mock.patch.object(mod_tests, "run_unit", run_unit), mock.patch.object(mod_tests, "tell_gate", lambda *a: told.append(a)), \
                mock.patch("builtins.print", lambda *a, **k: said.append(" ".join(map(str, a)))):
            code, _ = mod_tests.play_unit(args, unit, root)
        return code, told, said, checks, root

    def test_a_pass_is_played_once(self):
        self.assertEqual(self.play([("pass", "")])[:4], (0, [], [], [""]))

    def test_failed_twice_is_told_with_the_second_reason(self):
        code, told, said, checks, root = self.play([("fail", "dark"), ("fail", "still dark")])
        self.assertEqual((code, told, said, checks), (1, [("consent/6401", "fail: still dark")], [], ["", "-again"]))
        self.assertTrue((root / "r" / "runs-first" / "consent" / "6401" / "d3d12" / "result.json").is_file(), "the first play is kept")

    def test_failed_once_is_a_flake(self):
        code, told, said, _, _ = self.play([("crashed", "0xC0000005"), ("pass", "")])
        self.assertEqual((code, told, said), (0, [], ["mod_tests: flake consent/6401 crashed: 0xC0000005"]))

    def test_a_busy_machines_verdict_is_played_again_and_never_told(self):
        code, told, _, checks, _ = self.play([("timeout", "180 s"), ("timeout", "180 s")])
        self.assertEqual((code, told, checks), (1, [], ["", "-again"]))

    def test_the_tools_fault_is_not_the_games(self):
        self.assertEqual(self.play([("harness-error", "x")])[1:4], ([], [], [""]))

    def test_only_when_asked(self):
        self.assertEqual(self.play([("fail", "dark")], again=False)[1:4], ([], [], [""]))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
