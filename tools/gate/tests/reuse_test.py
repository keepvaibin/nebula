"""reuse_test.py: a retry keeps the passes of the identical tree (tools/gate/reuse.py, mend M-039), without the game or a tablet.

    python -X utf8 -I tools/gate/tests/reuse_test.py [--work FOLDER]

The runs are the gate's own (gate.Gate writes them, the choice is gate.take_earlier_passes on the landing's real checks); git's
answers and the machine's facts are stand-ins.

  a_retry_plays_the_failed_check      the check that failed, the repository checks, the build and the data are played; every other
                                      pass is kept, and the verdict and each kept row name the run it came from
  planted_changed_source              another tree (a changed source file): everything is played
  planted_other_tree                  a run filed for another tree, for other facts, dirty, of another level, cut by --only or older
                                      than a day gives nothing; so does one fact that cannot be read
  only_a_plain_pass_is_kept           a flake, a known failure, a quarantined row, a row taken before, an owed or a new one is played
  what_is_read_goes_with_it           a check that plays again takes what it reads and what reads it; the declarations' check stays
                                      only where nothing was declared
  never_kept                          the repository checks, the build, the data, harness/self and the speed measures
  only_a_landing_asks                 off for a run that moves nothing and inside a self-test, unless --reuse on
  a_changed_tree_in_git               the tree hash of a real repository changes with one source line and nothing is taken
Exit 0 when every case holds.
"""
import argparse
import contextlib
import datetime
import io
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest
import unittest.mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import kinds  # noqa: E402
import reuse  # noqa: E402
import scope  # noqa: E402

TABLE = scope.read_table()
GAME = ["native/petari/src/Game/Player/MarioWalk.cpp"]
TREE_A, TREE_B = "a" * 40, "b" * 40
WORK = None
KNOWN, PLANNED, _ = gate.read_lists()


def folder():
    return pathlib.Path(tempfile.mkdtemp(dir=WORK))


class Case(unittest.TestCase):
    def setUp(self):
        self.t = folder()
        self.tree = TREE_A
        self.driver = "610.88"
        real = gate.git

        def git(*args):
            if args[0] == "status":
                return ""
            if args[-1] == "HEAD^{tree}":
                return self.tree
            return real(*args)
        patch = unittest.mock.patch.object(gate, "git", git)
        patch.start()
        self.addCleanup(patch.stop)

    def facts(self, options, discs, lists, tablet=None, **kwargs):
        return {"options": json.loads(json.dumps(options)), "machine": self.driver}

    def args(self, *extra):
        args = gate.parser().parse_args(["--main", "--tablet", "T", "--work", str(self.t / "runs"), "--reuse", "on", *extra])
        plan = scope.step_plan(scope.plan_for(GAME, TABLE))
        gate.narrow_tours(args, GAME, TABLE, self.t)
        args.mode, args.also = gate.landing_level(plan, []), ""
        with contextlib.redirect_stdout(io.StringIO()):
            selected = gate.landing_selection(args, plan, [], KNOWN, PLANNED)
        return args, selected

    def choose(self, *extra):
        args, selected = self.args(*extra)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            play = gate.take_earlier_passes(args, KNOWN, PLANNED, selected, machine_facts=self.facts)
        return args, selected, play, said.getvalue()

    def first_run(self, states=None, extra=None):
        """A landing's run that played every check of its choice; `states` {check: state} are not passes. Returns its result."""
        args, selected, play, _ = self.choose()
        self.assertEqual(play, selected, "nothing to keep before a first run")
        with contextlib.redirect_stdout(io.StringIO()):
            g = gate.Gate(args, known=KNOWN, planned=PLANNED, selected=play)
            for name in sorted(selected):
                state = (states or {}).get(name, "pass")
                detail = reuse.NOTHING_DECLARED if name == reuse.DECLARED else "played here"
                g.record(name, state, 1.0, detail, **(extra or {}).get(name, {}))
            out = g._save()[0]
        g.work.rename(g.work.with_name("first"))     # two runs of one second would share a folder's name; real runs do not
        return out, selected

    def kept(self, args):
        return {r["check"] for r in args.reused_rows}


class Retry(Case):
    def test_a_retry_plays_the_failed_check(self):
        first, selected = self.first_run({"pace/pc": "fail"})
        args, _, play, said = self.choose()
        kept = self.kept(args)
        must_play = {"pace/pc", "build/windows", "data/RMGE01", "repo/strictness", "repo/audit"}
        self.assertTrue(must_play <= play, sorted(must_play - play))
        keeps = {"unit/windows", "unit/game", "rust", "engine/d3d12", "tour/d3d12", "tour/vulkan", "pictures/tour/d3d11",
                 "replays/vulkan", "build/android", "tour/tablet", "pictures/tablet", "pictures/declared"}
        keeps &= selected
        self.assertTrue(keeps <= kept, sorted(keeps - kept))
        steps = set(reuse.HELPERS)      # the tablet is not prepared when its whole part is kept
        self.assertEqual((kept & play, kept | play | steps >= selected, play & steps), (set(), True, set()), sorted(selected - kept - play))
        self.assertIn("not played again", said)
        # The second run: the kept rows are its own, named; its verdict and its text name the run.
        with contextlib.redirect_stdout(io.StringIO()) as out:
            g = gate.Gate(args, known=KNOWN, planned=PLANNED, selected=play)
            for name in sorted(play & selected):
                g.check(name, lambda log: (True, "played again"))
            result = g._save()[0]
        self.assertEqual((result["verdict"], {r["check"] for r in result["checks"]} >= selected - steps), ("pass", True),
                         result["counts"])
        self.assertEqual(set(result["reused"]), kept)
        self.assertEqual(set(result["reused"].values()), {first["run"]})
        row = next(r for r in result["checks"] if r["check"] == "tour/d3d12")
        self.assertTrue(row["detail"].startswith("reused from run %s (identical tree aaaaaaaaaaaa)" % first["run"]), row["detail"])
        self.assertNotEqual(g.work.name, "first")
        text = (g.work / "result.txt").read_text(encoding="utf-8")
        self.assertIn("reused %d passes of the identical tree from run %s: " % (len(kept), first["run"]), text)
        # A third run keeps from the runs that played, never from a row that was itself taken.
        args, _, _, _ = self.choose()
        self.assertEqual({r["reused"] for r in args.reused_rows if r["check"] in kept}, {first["run"]})

    def test_planted_changed_source(self):
        self.first_run({"pace/pc": "fail"})
        self.tree = TREE_B          # one source line changed: another tree
        args, selected, play, _ = self.choose()
        self.assertEqual((play, args.reused_rows), (selected, []))

    def test_planted_other_tree(self):
        first, _ = self.first_run({"pace/pc": "fail"})
        path = self.t / "runs" / "first" / "result.json"
        for change in ({"tree": TREE_B}, {"reuse_facts": dict(first["reuse_facts"], machine="611.00")}, {"dirty": True},
                       {"mode": "quick"}, {"only": "unit/*"}, {"started": "2026-01-01T00:00:00"}, {"tree": None}):
            path.write_text(json.dumps(dict(first, **change)), encoding="utf-8")
            args, selected, play, _ = self.choose()
            self.assertEqual((play, args.reused_rows), (selected, []), change)
        path.write_text(json.dumps(first), encoding="utf-8")
        self.assertTrue(self.choose()[0].reused_rows, "the run as it was is taken")
        self.driver = "999.99"      # the graphics driver changed since
        self.assertEqual(self.choose()[0].reused_rows, [])
        self.driver = first["reuse_facts"]["machine"]
        # Other options of the run (the planted stutter): nothing.
        self.assertEqual(self.choose("--pace-fault")[0].reused_rows, [])

        def unreadable(*a, **k):
            return None
        self.facts = unreadable
        args, selected, play, _ = self.choose()
        self.assertEqual((play, args.reused_rows, args.reuse_facts), (selected, [], None))

    def test_only_a_plain_pass_is_kept(self):
        record = kinds.record("x", "flake", "planted")
        odd = {"unit/windows": {"records": [record]}, "unit/game": {"quarantine": {"passes": 1, "needed": 5, "ran": "fail"}},
               "rust": {"pending": True}}
        states = {"engine/d3d12": "owed", "engine/vulkan": "flake", "engine/d3d11": "known", "start/d3d12": "env", "start/vulkan": "tool"}
        self.first_run(states, odd)
        args, selected, play, _ = self.choose()
        for name in list(odd) + list(states):
            if name in selected:
                self.assertIn(name, play, name)
                self.assertNotIn(name, self.kept(args), name)

    def test_a_newer_play_that_did_not_pass_ends_the_older_pass(self):
        first, _ = self.first_run()
        run = self.t / "runs" / "first" / "result.json"
        later = json.loads(run.read_text(encoding="utf-8"))
        later.update(run="later", started=(datetime.datetime.fromisoformat(first["started"]) + datetime.timedelta(milliseconds=1)).isoformat(),
                     checks=[{"check": "unit/windows", "state": "fail", "passed": False, "detail": "1 failed", "records": []},
                             {"check": "unit/game", "state": "owed", "passed": True, "detail": "the tablet was away", "records": []}])
        (self.t / "runs" / "later").mkdir()
        (self.t / "runs" / "later" / "result.json").write_text(json.dumps(later), encoding="utf-8")
        args, _, play, _ = self.choose()
        self.assertIn("unit/windows", play)
        self.assertIn("unit/game", self.kept(args), "what was owed was not played")

    def test_what_is_read_goes_with_it(self):
        needs = {"tour/d3d12": {"build/windows", "data/RMGE01"}, "tour/vulkan": {"build/windows"}, "engine/d3d12": {"build/windows"},
                 "pictures/tour/d3d12": {"tour/d3d12"}, "pictures/tour/vulkan": {"tour/vulkan"},
                 "replays/vulkan": {"tour/vulkan", "tour/d3d12"}, "replays/d3d12": {"tour/d3d12"},
                 reuse.DECLARED: {"pictures/tour/d3d12", "pictures/tour/vulkan"}}
        every = set(needs) | {"build/windows", "data/RMGE01"}
        row = {"detail": reuse.NOTHING_DECLARED}
        passes = {n: (row, "R") for n in every if n != "tour/vulkan"}
        play, kept = reuse.split(every, needs, passes)
        # replays/vulkan reads Direct3D 12's tour too, so that tour plays, and with it what reads it.
        self.assertEqual(kept, {"engine/d3d12", reuse.DECLARED}, sorted(play))
        passes = {n: (row, "R") for n in every if n != "pictures/tour/vulkan"}
        play, kept = reuse.split(every, needs, passes)
        self.assertTrue({"pictures/tour/vulkan", "tour/vulkan", "replays/vulkan", "tour/d3d12"} <= play, sorted(play))
        passes[reuse.DECLARED] = ({"detail": "2 declared changes"}, "R")
        play, kept = reuse.split(every, needs, passes)
        self.assertTrue({reuse.DECLARED, "pictures/tour/d3d12", "tour/d3d12"} <= play, sorted(play))
        # The tablet's steps are played only with a check that needs them, and a kept tablet part plays none of them.
        tablet = {"build/windows": set(), "build/android": set(), "tablet/prepare": {"build/android", "tablet/remove"},
                  "tour/tablet": {"build/android", "tablet/prepare"}, "tablet/remove": set(), "pictures/tablet": {"tour/tablet"}}
        done = {n: (row, "R") for n in ("build/android", "tour/tablet", "pictures/tablet")}
        self.assertEqual(reuse.split(tablet, tablet, done), ({"build/windows"}, {"build/android", "tour/tablet", "pictures/tablet"}))
        del done["pictures/tablet"]
        self.assertEqual(reuse.split(tablet, tablet, done), (set(tablet), set()))
        # With every check passed before, only what every run plays is played.
        play, kept = reuse.split(every, needs, {n: (row, "R") for n in every})
        self.assertEqual(play, {"build/windows", "data/RMGE01"})

    def test_never_kept(self):
        for name in ("repo/audit", "repo/strictness", "build/windows", "data/RMGP01", "harness/self", "measure/step/pc",
                     "measure/step/tablet", "speed/anchor", "tablet/prepare", "tablet/remove", "github/after"):
            self.assertFalse(reuse.plain_pass({"check": name, "state": "pass", "passed": True, "records": []}), name)
        for name in ("unit/windows", "tour/vulkan", "pace/pc", "pace/tablet", "build/android", "description/self"):
            self.assertTrue(reuse.plain_pass({"check": name, "state": "pass", "passed": True, "records": []}), name)

    def test_only_a_landing_asks(self):
        def wanted(*words):
            return gate.reuse_wanted(gate.parser().parse_args(["--main", *words]))
        with unittest.mock.patch.dict(os.environ):
            os.environ.pop("NEBULA_SELF_TEST", None)
            self.assertEqual((wanted(), wanted("--move"), wanted("--move", "--reuse", "off"), wanted("--reuse", "on")),
                             (False, True, False, True))
            os.environ["NEBULA_SELF_TEST"] = "1"
            self.assertEqual((wanted("--move"), wanted("--reuse", "on")), (False, True))


class Facts(unittest.TestCase):
    def test_a_changed_tree_in_git(self):
        t = folder()
        repo = t / "repo"
        repo.mkdir()

        def git(*args):
            return subprocess.run([gate.GIT, "-C", str(repo), "-c", "user.email=t@t", "-c", "user.name=t", *args],
                                  capture_output=True, text=True, check=True).stdout.strip()
        git("init", "-q", "-b", "main")
        (repo / "a.cpp").write_text("int a;\n", encoding="utf-8")
        git("add", "-A")
        git("commit", "-qm", "base")
        first = git("rev-parse", "HEAD^{tree}")
        git("commit", "-qm", "the same files again", "--allow-empty")
        self.assertEqual(git("rev-parse", "HEAD^{tree}"), first, "another commit of the same files is the same tree")
        facts = {"x": 1}
        runs = t / "runs" / "r1"
        runs.mkdir(parents=True)
        import datetime
        (runs / "result.json").write_text(json.dumps({
            "run": "r1", "tree": first, "reuse_facts": facts, "dirty": False, "mode": "land", "only": None,
            "started": datetime.datetime.now().isoformat(timespec="seconds"),
            "checks": [{"check": "unit/windows", "state": "pass", "passed": True, "records": []}]}), encoding="utf-8")
        self.assertEqual(list(reuse.earlier_passes(t / "runs", first, facts)), ["unit/windows"])
        (repo / "a.cpp").write_text("int b;\n", encoding="utf-8")
        git("commit", "-qam", "one source line")
        self.assertEqual(reuse.earlier_passes(t / "runs", git("rev-parse", "HEAD^{tree}"), facts), {})

    def test_the_facts(self):
        t = folder()
        (t / "disc.rvz").write_bytes(b"d")
        said = []

        def facts(machine=lambda: {"graphics": "g"}, tablet=None):
            return reuse.facts({"mode": "land"}, t, [t / "list.tsv"], tablet, machine=machine, say=said.append)
        one = facts()
        self.assertEqual(one, facts())
        (t / "list.tsv").write_text("a row that went live\n", encoding="utf-8")
        self.assertNotEqual(one, facts())
        (t / "list.tsv").unlink()
        self.assertEqual(one, facts())
        (t / "disc.rvz").write_bytes(b"another")
        self.assertNotEqual(one, facts())
        self.assertNotEqual(facts(tablet=lambda: "build-1"), facts(tablet=lambda: "build-2"))

        def away():
            raise OSError("planted: the tablet is away")
        self.assertIsNone(facts(tablet=away))
        self.assertIsNone(facts(machine=away))
        self.assertTrue(any("no earlier pass is taken" in line for line in said), said)

        def ask(command, timeout=60):
            raise OSError("planted")
        self.assertIsNone(facts(machine=lambda: reuse.tools_of_this_pc(ask=ask)))


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--work")
    given, rest = parser.parse_known_args()
    if given.work:
        WORK = given.work
        pathlib.Path(WORK).mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0], *rest], verbosity=2)
