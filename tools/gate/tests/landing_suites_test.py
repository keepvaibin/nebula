"""landing_suites_test.py: fewer suites for a landing, by the paths it changes (mend M-032, the owner's order of 11-29).

python -X utf8 -I tools/gate/tests/landing_suites_test.py

1. pace/tablet runs only for Android, render or pacing code, and a section's full picture tour only for render or game code;
   a render change keeps both; documents, tools and plan files get neither (scope.py and landing.Landing).
2. A move of main starts a long run only at night, and a long run's part takes gate.lock only at night.
3. The A/B rule asks for 3 runs a side.
4. The Icarus lane runs beside the main gate's checks; its refusal refuses the run, and a run that failed stops it.
5. A red quarantined pacing row causes no second run (this held before the mend; the case pins it).
"""
import datetime
import pathlib
import sys
import tempfile
import threading
import types
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import frametimeline  # noqa: E402
import gate  # noqa: E402
import icarus  # noqa: E402
import landing  # noqa: E402
import pace  # noqa: E402
import quarantine  # noqa: E402
import scope  # noqa: E402

TABLE = scope.read_table()
DOCS = ("docs/plan/native/AGENT.md",)
TOOLS = ("tools/gate/gate.py", "tools/plan/plan.py", "docs/plan/native/steps.tsv")
RENDER = ("runtime/src/render/vk/renderer_vk.cpp",)
GAME = ("native/petari/src/Game/Player/MarioWalk.cpp",)
ANDROID = ("platform/android/app/build.gradle",)
PACING = ("tools/gate/pace.py",)
TABLET = "pace/tablet"


def plan(paths):
    return scope.plan_for(list(paths), TABLE)


class Suites(unittest.TestCase):
    def test_pace_tablet_by_the_paths(self):
        for paths in (RENDER, ANDROID, PACING, ("tests/pace/tablet.json",), ("native/host/host_main.cpp",), DOCS + RENDER,
                      ("installer/x.ps1",)):
            self.assertEqual(scope.also_for(plan(paths), [TABLET, "stress"]), ([TABLET, "stress"], []), paths)
        for paths in (DOCS, TOOLS, GAME):
            self.assertEqual(scope.also_for(plan(paths), [TABLET, "stress"]), (["stress"], [TABLET]), paths)
        self.assertEqual(scope.also_for(scope.Plan(["repo"], False, [], {}), [TABLET]), ([TABLET], []),
                         "groups given by hand name no path: what is asked runs")

    def test_the_full_tour_by_the_paths(self):
        for paths in (RENDER, GAME, ("crates/nebula-import/src/a.rs",), DOCS + GAME, ("installer/x.ps1",), ("tests/replays/a.tsv",)):
            got = scope.section_plan(scope.step_plan(plan(paths)))
            self.assertTrue(got.is_section and got.takes_pictures, paths)
            self.assertEqual(gate.landing_level(got, []), "main", paths)
        for paths in (DOCS, TOOLS, ANDROID, ("tools/gate/gate_tour.py",)):
            got = scope.section_plan(plan(paths))
            self.assertFalse(got.is_section, paths)
            self.assertFalse({"validate", "measure_pc", "measure_tablet"} & set(got.groups), paths)
            self.assertEqual(gate.landing_level(got, []), gate.LAND_LEVEL, paths)
        self.assertEqual(scope.section_plan(plan(DOCS)).groups, ["repo"])
        self.assertEqual(scope.section_plan(plan(TOOLS)).groups, ["repo", "tools"])
        self.assertIn("tour3", scope.section_plan(plan(("tools/gate/gate_tour.py",))).groups, "the quick tour stays")

    def test_a_render_change_keeps_its_pace_and_picture_checks(self):
        known, planned, _ = gate.read_lists()
        args = gate.parser().parse_args(["--main", "--tablet", "T"])
        p = plan(RENDER)
        also, _ = scope.also_for(p, [TABLET])
        p = scope.section_plan(scope.step_plan(p))
        args.mode, args.also = gate.landing_level(p, also), ",".join(also)
        got = gate.landing_selection(args, p, also, known, planned)
        must = {"pace/pc", TABLET, "tour/d3d12", "tour/vulkan", "tour/d3d11", "tour-RMGP01/d3d12", "pictures/tour/d3d11",
                "pictures/tablet", "pictures/declared"}
        self.assertTrue(must <= got, sorted(must - got))

    def landed(self, paths, asked="pace/tablet,@section"):
        said, calls = [], []
        runner = landing.Landing.__new__(landing.Landing)
        t = pathlib.Path(tempfile.mkdtemp())

        class Checker:
            def run(self, tree, tip, names, groups_text, also=""):
                calls.append((groups_text, also))
                return landing.Result("not-judged", [], [], t, why="a stand-in")
        runner.__dict__.update(tree=t, source=None, main_ref="origin/main", say=said.append, checker=Checker(), table=TABLE,
                               precheck=None, runs=0, last={}, alsos={"b": asked},
                               repo=types.SimpleNamespace(git="git"), faults=None,
                               queue=types.SimpleNamespace(row=lambda b: None, requeue=lambda *a: None, finish=lambda *a, **k: None))
        prep = landing.Prepared()
        prep.order, prep.tip = ["b"], "a" * 40
        with mock.patch.object(landing, "prepare", lambda *a, **k: prep), \
                mock.patch.object(landing.scope, "changed_paths", lambda *a: (list(paths), None)):
            runner.attempt(["b"])
        return calls[0][0], calls[0][1], said

    def test_the_landing_leaves_them_out_and_says_so(self):
        groups, also, said = self.landed(DOCS)
        self.assertEqual((groups, also), ("repo", ""))
        self.assertTrue(any("pace/tablet left out" in l for l in said), said)
        self.assertTrue(any("no full picture tour" in l for l in said), said)
        groups, also, said = self.landed(RENDER)
        self.assertEqual(also, TABLET)
        self.assertIn("section", groups)
        self.assertFalse(any("left out" in l or "no full picture tour" in l for l in said), said)


    def test_no_landing_plays_the_speed_anchor_and_it_says_so(self):
        # The planner's order of 11-30: speed/anchor is the long run's, every night; a step's extra check that names it is left out.
        for asked, kept in (("speed/anchor,@section", ""), ("speed/anchor", ""), ("speed/anchor,soak,@section", "soak"),
                            ("speed/anchor,pace/tablet", TABLET)):
            groups, also, said = self.landed(RENDER, asked)
            self.assertEqual(also, kept, asked)
            self.assertTrue(any(l.startswith("gate.py: speed/anchor left out: no landing plays it") for l in said), said)
        self.assertFalse(any("speed/anchor" in l for l in self.landed(RENDER)[2]), "nothing is said where it was not asked")
        args = gate.parser().parse_args(["--main", "--tablet", "T"])
        self.assertEqual(gate.landing_level(scope.step_plan(plan(DOCS)), []), gate.LAND_LEVEL,
                         "without it a landing asked for nothing else keeps its own level")
        self.assertEqual(gate.also_problem(args, ["speed/anchor"], *gate.read_lists()[:2]), "",
                         "the name stays known: a step's extra check and a plant run may give it")


class Night(unittest.TestCase):
    def setUp(self):
        self.t = pathlib.Path(tempfile.mkdtemp())
        t = self.t
        self.args = gate.parser().parse_args([
            "--long", "--tablet", "T", "--work", str(t / "runs"), "--board", "", "--status", "", "--gate-lock", str(t / "gate.lock"),
            "--long-lock", str(t / "long.lock"), "--queue-file", str(t / "queue.tsv"), "--runner-lock", str(t / "runner.lock"),
            "--wait", "1", "--long-night", "01:00-06:45"])

    def test_the_default_is_the_machines_own_lock_only(self):
        a = gate.parser().parse_args(["--long"])
        with mock.patch.dict(gate.os.environ, {}):
            gate.os.environ.pop("NEBULA_SELF_TEST", None)
            a.gate_lock = gate.LIVE_GATE_LOCK
            self.assertEqual(gate.long_night(a), gate.LONG_NIGHT)
            a.gate_lock = str(self.t / "gate.lock")
            self.assertEqual(gate.long_night(a), "")
        a.long_night = "off"
        self.assertEqual(gate.long_night(a), "")

    def test_a_day_move_starts_none_and_a_night_move_does(self):
        started = []
        with mock.patch.object(gate, "long_tree_at", lambda *a, **k: None), \
                mock.patch.object(gate.machine, "start_outliving", lambda popen, cmd, **k: started.append(cmd)):
            for hour, minute in ((12, 0), (6, 50), (0, 30), (23, 0)):
                cmd, what = gate.start_long("a" * 40, self.args, tree=self.t / "long", source=self.t,
                                            now=datetime.datetime(2026, 11, 30, hour, minute))
                self.assertIsNone(cmd, (hour, minute, what))
                self.assertIn("only at night", what)
            self.assertFalse((self.t / "runs" / "long-started.txt").exists(), "the run stays due")
            cmd, what = gate.start_long("a" * 40, self.args, tree=self.t / "long", source=self.t,
                                        now=datetime.datetime(2026, 11, 30, 1, 5))
            self.assertIsNotNone(cmd, what)
        self.assertEqual(len(started), 1)

    def test_a_part_takes_the_gate_lock_only_at_night(self):
        g = gate.Gate(self.args)
        now = [datetime.datetime(2026, 11, 30, 22, 0).timestamp()]
        taken = []

        def sleep(seconds):
            self.assertFalse((self.t / "gate.lock").exists(), "no lock is held while it waits")
            now[0] += 900
        with mock.patch.object(gate, "PART_CLOCK", lambda: now[0]), mock.patch.object(gate, "PART_SLEEP", sleep):
            got = gate.locked_part(g, "tours", lambda: taken.append(datetime.datetime.fromtimestamp(now[0])) or "ran")
        self.assertEqual(got, "ran", g.results)
        self.assertEqual((taken[0].day, taken[0].hour), (1, 1), taken)


class AB(unittest.TestCase):
    def test_three_runs_a_side_decide(self):
        self.assertTrue(frametimeline.ab_wins([5, 5.1, 5.2], [4, 4.1, 4.2]))
        with self.assertRaisesRegex(ValueError, "the rule asks for 3"):
            frametimeline.ab_wins([5], [4])


class FakeLane:
    def __init__(self, outcome, hold=False):
        self.outcome, self.release, self.entered = outcome, threading.Event(), threading.Event()
        if not hold:
            self.release.set()

    def make(self, host, cancel):
        self.cancel = cancel
        return self

    def precheck(self, tree, tip, plan, names):
        self.entered.set()
        while not self.release.wait(0.01):
            if self.cancel.is_set():
                return None
        return self.outcome


class Beside(unittest.TestCase):
    def start(self, lane):
        return gate.IcarusBeside("icarus", plan(GAME), "a" * 40, ["b"], make=lane.make)

    def test_it_does_not_hold_the_checks_up(self):
        lane = FakeLane(None, hold=True)
        beside = self.start(lane)
        self.assertTrue(lane.entered.wait(5), "the lane runs while the caller goes on")
        lane.release.set()
        self.assertEqual(beside.end(wait=True), [])

    def test_a_refusal_refuses_the_run(self):
        refusal = landing.Result("fail", [], [("icarus/unit/windows", "fail", "planted")])
        self.assertEqual(self.start(FakeLane(refusal)).end(wait=True), [("icarus/unit/windows", "planted")])
        args = gate.parser().parse_args(["--main", "--work", tempfile.mkdtemp()])
        g = gate.Gate(args)
        g.record("repo/audit", "pass", 0.0, "")
        g.write()
        self.assertEqual(g.code, 0)
        gate.icarus_rows(g, [("icarus/unit/windows", "planted")])
        self.assertEqual((g.code, g.verdict), (1, "fail"))
        self.assertTrue(any(l.startswith("KIND fail icarus/unit/windows ") and "planted" in l for l in g.lines), g.lines)

    def test_a_failed_run_stops_it(self):
        lane = FakeLane(None, hold=True)
        beside = self.start(lane)
        self.assertEqual(beside.end(wait=False), [])
        self.assertTrue(lane.cancel.is_set() and not beside.thread.is_alive())

    def test_the_runner_hands_the_host_to_the_gate(self):
        args = gate.parser(land=True).parse_args(["x", "--icarus", "icarus"])
        cmd = gate.GateChecker(args).command(pathlib.Path("t"), ["x"], "repo")
        self.assertIn("--icarus", cmd)
        self.assertEqual(cmd[cmd.index("--icarus") + 1], "icarus")
        self.assertEqual(gate.parser().parse_args(cmd[5:]).icarus, "icarus")
        args.icarus = "off"
        self.assertNotIn("--icarus", gate.GateChecker(args).command(pathlib.Path("t"), ["x"], "repo"))

    def test_the_cancel_stops_the_task_there(self):
        ran = []

        class There(icarus.Ssh):
            def powershell(self, script, timeout=60):
                ran.append(script)
                return 0, ""

            def session(self, arguments, timeout=60):
                if "-Status" in arguments:
                    self.cancel.set()
                return 0, "session-run: still running"

            def call(self, command, timeout, env=None, cwd=None):
                return 0, ""
        there = There("icarus", cancel=threading.Event(), sleep=lambda s: None)
        folder = pathlib.Path(tempfile.mkdtemp())
        with self.assertRaisesRegex(icarus.NotJudged, "the main gate failed"):
            there.run(".", "a" * 40, "t", ["harness/self"], folder, lambda t: None)
        self.assertTrue(any("Stop-ScheduledTask" in s for s in ran), ran)


class SecondTry(unittest.TestCase):
    def test_a_red_quarantined_row_is_not_played_again(self):
        rows, _ = quarantine.apply_rows([("a row no line makes live", "x", "x", "FAIL")], quarantine.Quarantine("", ()))
        self.assertEqual(pace.failed_rows({"rows": rows}), [], "pace.py --again plays again only for a failed row")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
