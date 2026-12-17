"""early_stop_test.py: a gate run whose suites are split into single game starts, plays a failure again at once and ends at the first
certain new one (gate.py, starts.py, places.py), with the stand-in runner (fake_runner.py) and no game."""
import contextlib
import io
import json
import pathlib
import sys
import tempfile
import threading
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
import gate  # noqa: E402
import kinds  # noqa: E402
import places  # noqa: E402
import starts  # noqa: E402
from places_test import Machine, Needs  # noqa: E402
from result_kinds_test import CHECK, Scratch, record_of, row  # noqa: E402


class Runs(unittest.TestCase):
    TESTS = ("a", "b", "c", "d")

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.s = Scratch(folder.name, self.TESTS)
        self.addCleanup(self.s.close)
        self.addCleanup(self.reset)

    def reset(self):
        gate.STOPPED.clear()
        gate.STOPPED_WHY[0] = ""

    def make(self, early=True, most=2, known=None):
        g = self.s.gate(known=known)
        g.history = starts.History(self.s.t / "live" / "test-history.json")
        g.main_results = starts.MainResults(self.s.t / "live" / "main-results")
        g.early.on = early
        g.places = places.Places(Machine(), Needs(), most=most, say=lambda text: None)
        g.places.open()
        g.pool = starts.Pool(1)
        self.addCleanup(g.places.close)
        self.said = io.StringIO()
        return g

    def play(self, g, check=CHECK, label="tour"):
        with contextlib.redirect_stdout(self.said):
            g.check(check, gate.harness(g, self.s.suite, "d3d12", label), ())
        return row(g, check)

    def end(self, g):
        with contextlib.redirect_stdout(self.said):
            g.settle()
            g.write()
        return g

    def test_a_suite_is_one_runner_for_each_start(self):
        g = self.make()
        self.assertEqual(self.play(g)["state"], "pass")
        log = (g.work / "tour-d3d12.log").read_text(encoding="utf-8")
        self.assertEqual(log.count("--test"), 4, "one test a runner")
        self.assertEqual([w.split()[0] for w in log.splitlines() if " pass" in w], list(self.TESTS), "the log reads in the suite's order")
        self.assertFalse(list(g.work.glob("*.lock")))
        self.assertEqual(g.ended[CHECK], {t: ("pass", "") for t in self.TESTS})

    def test_the_last_failure_is_played_first(self):
        g = self.make()
        g.history.add(CHECK, {"x/c": (9, False), "x/b": (30, True), "x/a": (5, True)})
        self.play(g)
        played = sorted((g.work / "runs-tour-d3d12" / "runs" / "x").glob("*/d3d12/result.json"), key=lambda f: f.stat().st_mtime_ns)
        self.assertEqual([f.parent.parent.name for f in played], ["c", "b", "d", "a"], "then the longest; one never timed counts 10 s")
        self.assertFalse(starts.History(g.history.path).failed(CHECK, "x/c"), "and what it did is known to the next run")

    def test_a_new_failure_ends_the_run(self):
        self.s.keep_main()
        self.s.plan({"a": {"first": "fail:dark", "again": "fail:dark", "main": "pass"}})
        g = self.make()
        self.assertEqual(self.play(g)["state"], "fail")
        self.assertEqual(g.early.found, (CHECK, "a", "dark"))
        self.assertFalse((g.work / "runs-tour-d3d12" / "runs" / "x" / "b").exists(), "the next was not started")
        with contextlib.redirect_stdout(self.said):
            g.check("rust", lambda log: self.fail("it was run"))
        self.end(g)
        self.assertEqual((row(g, "rust")["state"], g.verdict, g.code), ("env", "fail", 1))
        self.assertIn("not run: the run stops", row(g, "rust")["detail"])
        self.assertIn("3 of 4 tests not run", row(g)["detail"])
        self.assertEqual(record_of(g, "a")["note"], "failed again at once on the same build")
        self.assertEqual([r["kind"] for r in row(g)["records"]], ["fail", "env"], "one line for all that was not run")

    def test_a_failure_of_mains_does_not(self):
        self.s.change()
        self.s.keep_main()
        self.s.plan({"a": {"first": "fail:dark", "again": "fail:dark", "main": "fail:dark"}})
        g = self.end_of(self.make())
        self.assertFalse(g.early.stopped)
        self.assertEqual((record_of(g, "a")["kind"], g.verdict), ("main", "not-judged"))
        self.assertTrue((g.work / "runs-tour-d3d12" / "runs" / "x" / "d").exists())

    def test_mains_result_is_looked_up_before_it_is_played(self):
        self.s.change()
        self.s.plan({"a": {"first": "fail:dark", "again": "fail:dark", "main": "pass"}})
        g = self.make()
        g.main_results.keep(self.s.main_sha, {CHECK: {"a": ("fail", "dark")}})
        self.end_of(g)
        self.assertEqual((g.early.stopped, record_of(g, "a")["kind"], (g.work / "main").exists()), (False, "main", False))

    def test_a_flake_goes_on_and_its_second_play_counts(self):
        self.s.plan({"b": {"first": "fail:dark", "again": "pass"}})
        g = self.end_of(self.make())
        self.assertFalse(g.early.stopped)
        self.assertEqual((record_of(g, "b")["kind"], g.verdict, len(self.s.flake_lines())), ("flake", "fail", 1))
        self.assertEqual((g.work / "runs-tour-d3d12" / "runs" / "x" / "b" / "d3d12" / "phase.txt").read_text(), "again", "the pictures are its second play's")
        self.assertEqual(g.ended[CHECK]["b"], ("pass", ""))
        self.assertFalse((g.work / "rerun" / "tour-d3d12").exists(), "and it is not played a third time at the end")

    def test_a_busy_machines_verdict_is_settled_alone(self):
        self.s.plan({"a": {"first": "fail:timeout: 180 s", "again": "fail:timeout: 180 s"}})
        g = self.end_of(self.make())
        self.assertEqual((g.early.stopped, g.verdict), (False, "fail"))
        self.assertFalse((g.work / "rerun" / "now").exists())
        self.assertTrue((g.work / "runs-tour-d3d12" / "runs" / "x" / "d").exists(), "the others were played")

    def test_a_known_failure_and_the_tools_fault_end_nothing(self):
        self.s.plan({"a": {"first": "fail:dark", "again": "fail:dark"}, "b": {"first": "tool"}})
        g = self.end_of(self.make(known={CHECK: {"a": {"ledger row": "P-1"}}}))
        self.assertEqual((g.early.stopped, g.verdict), (False, "not-judged"))

    def test_every_failure_when_asked(self):
        self.s.plan({t: {"first": "fail:dark", "again": "fail:dark"} for t in self.TESTS})
        g = self.end_of(self.make(early=False))
        self.assertEqual(len([r for r in row(g)["records"] if r["kind"] == "fail"]), 4)

    def test_a_check_without_tests_ends_it_too(self):
        g = self.make()
        with contextlib.redirect_stdout(self.said):
            g.check("rust", lambda log: (False, "2 failed"))
        self.assertEqual(g.early.found, ("rust", "-", "2 failed"))
        self.reset()
        g = self.make()
        g.main_results.keep(self.s.main_sha, {"rust": {"-": ("fail", "2 failed")}})
        with contextlib.redirect_stdout(self.said):
            g.check("rust", lambda log: (False, "2 failed"))
            g.check("env", lambda log: (False, "no room", None, "env"))
        self.assertFalse(g.early.stopped, "main fails it the same way; and what is not the change's never ends a run")

    def test_a_running_program_is_ended_and_not_blamed(self):
        g = self.make()
        begun = threading.Event()

        def slow(log):
            begun.set()
            code = gate.run([sys.executable, "-c", "import time; time.sleep(60)"], log)
            return code == 0, "exit %d" % code
        lanes = [lambda: g.check("rust", slow), lambda: begun.wait(10) and g.check("unit/game", lambda log: (False, "1 failed"))]
        with contextlib.redirect_stdout(self.said):
            g.lanes(lanes)
        self.assertEqual((row(g, "rust")["state"], row(g, "unit/game")["state"]), ("env", "fail"))
        self.assertLess(row(g, "rust")["seconds"], 30)

    def end_of(self, g):
        self.play(g)
        return self.end(g)


class First(unittest.TestCase):
    def test_harness_self_runs_beside_the_build(self):
        """run_checks begins harness/self before the build, and what judges time waits for its end."""
        order, inside = [], threading.Event()
        saved = {k: getattr(gate, k) for k in ("build_part", "unit_part", "harness_self", "machine_ready")}

        def build(g):
            order.append("build")
            self.assertTrue(inside.wait(10), "harness/self runs while the build does")
            return True

        def self_check(g, here):
            def fn(log):
                inside.set()
                order.append("self began")
                threading.Event().wait(0.2)
                order.append("self ended")
                return True, "ok"
            return fn
        with tempfile.TemporaryDirectory() as folder:
            args = gate.parser().parse_args(["--main", "--work", folder + "/w", "--build-root", folder + "/b", "--board", "", "--status", "",
                                             "--live", folder + "/live"])
            gate.build_part, gate.harness_self = build, self_check
            gate.unit_part = lambda g: order.append("units")
            gate.machine_ready = lambda *a, **k: True
            joined = gate.Gate.join_first

            def join(g):
                joined(g)
                order.append("joined")
            try:
                gate.Gate.join_first = join
                with contextlib.redirect_stdout(io.StringIO()):
                    g = gate.run_checks(args, {}, {}, {"harness/self"})
            finally:
                gate.Gate.join_first = joined
                for k, v in saved.items():
                    setattr(gate, k, v)
        self.assertEqual([r["check"] for r in g.results], ["harness/self"])
        self.assertLess(order.index("build"), order.index("self ended"))
        self.assertLess(order.index("units"), order.index("joined"))
        self.assertEqual(order.count("self ended"), 1)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
