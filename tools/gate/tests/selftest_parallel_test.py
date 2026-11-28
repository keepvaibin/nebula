"""selftest_parallel_test.py: the gate's self-test check playing its scripts side by side (tools/gate/gate.py scripts, mend M-017),
on small scripts written here. No game, no build.

    python -X utf8 -I tools/gate/tests/selftest_parallel_test.py [--work FOLDER]

  scripts_play_side_by_side        two scripts that each wait for the other's mark both pass; one at a time neither could
  planted_failures_are_refused     among passing scripts side by side, a failing one, one that reaches the live state and one that
                                   raises are each named, and the check does not pass
  each_has_its_own_temp_folder     the temporary folder of every script that plays beside others is another, is where tempfile makes
                                   its files, and is gone after it; a script that plays alone keeps the machine's
  alone_scripts_play_by_themselves a script the check names `alone` starts after every other has ended, and no two alone ones overlap
  the_log_holds_every_output       the check's log holds each script's whole output and its exit code and seconds
  a_run_that_judges_time_...       a landing or main run that holds a pacing or speed check plays them one at a time
  the_harness_runs_this_way        harness/self asks for half the processors and every name of HARNESS_ALONE is a script of it
Exit 0 when every case holds.
"""
import inspect
import json
import os
import pathlib
import sys
import tempfile
import unittest
from types import SimpleNamespace

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402

PLAN = "D:/NebulaWork/plan"     # only listed by a planted script, which the guard refuses

# A script that writes when it began and ended and what its temporary folder is, then runs the lines given it.
BODY = """import json, os, pathlib, sys, tempfile, time
here = pathlib.Path(__file__)
began = time.time()
made = tempfile.mkdtemp()
(pathlib.Path(made) / "left").write_text("x")
%s
(here.parent / (here.stem + ".json")).write_text(json.dumps({"began": began, "ended": time.time(), "temp": tempfile.gettempdir(),
                                                            "made": made}))
print("said by " + here.stem)
sys.exit(%d)
"""

MEET = """(here.parent / (here.stem + ".mark")).write_text("x")
other = here.parent / "%s.mark"
until = time.time() + 30
while not other.exists():
    if time.time() > until:
        sys.exit(7)
    time.sleep(0.02)"""


class Cases(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.t = pathlib.Path(self.tmp.name)
        self.work = self.t / "work"
        self.work.mkdir()

    def script(self, name, lines="", code=0):
        path = self.t / (name + ".py")
        path.write_text(BODY % (lines, code), encoding="utf-8")
        return path

    def run_scripts(self, paths, **kw):
        log = self.work / "check.log"
        passed, detail = gate.scripts(SimpleNamespace(work=self.work), paths, ("--work", "{out}"), **kw)(log)[:2]
        return passed, detail, log.read_text(encoding="utf-8", errors="replace")

    def said(self, name):
        return json.loads((self.t / (name + ".json")).read_text(encoding="utf-8"))

    def test_scripts_play_side_by_side(self):
        paths = [self.script("one_test", MEET % "two_test"), self.script("two_test", MEET % "one_test")]
        passed, detail, _ = self.run_scripts(paths, workers=2)
        self.assertEqual((passed, detail), (True, "2 of 2 pass"))

    def test_planted_failures_are_refused(self):
        sneaky = "try:\n    os.listdir(%r)\nexcept RuntimeError:\n    pass" % (PLAN + "/native")
        paths = [self.script("a_test"), self.script("bad_test", code=1), self.script("c_test"), self.script("sneaky_test", sneaky),
                 self.script("raises_test", "raise ValueError('planted')"), self.script("f_test")]
        passed, detail, log = self.run_scripts(paths, workers=4)
        self.assertFalse(passed)
        self.assertTrue(detail.startswith("3 of 6 pass; not: bad_test, sneaky_test, raises_test; sneaky_test reached the live state: "
                                          "os.listdir"), detail)
        self.assertIn("planted", log)

    def test_each_has_its_own_temp_folder(self):
        names = ["a_test", "b_test", "c_test"]
        passed, detail, _ = self.run_scripts([self.script(n) for n in names + ["d_alone_test"]], workers=3, alone=("d_alone_test",))
        self.assertTrue(passed, detail)
        self.assertEqual(os.path.normcase(self.said("d_alone_test")["temp"]), os.path.normcase(tempfile.gettempdir()))
        folders = [self.said(n)["temp"] for n in names]
        self.assertEqual(len(set(folders)), 3, folders)
        for name, folder in zip(names, folders):
            self.assertNotEqual(os.path.normcase(folder), os.path.normcase(tempfile.gettempdir()), name)
            self.assertEqual(os.path.normcase(os.path.dirname(self.said(name)["made"])), os.path.normcase(folder), name)
            self.assertFalse(os.path.exists(folder), "%s's folder is removed" % name)

    def test_alone_scripts_play_by_themselves(self):
        sleep = "time.sleep(0.4)"
        names = ["a_alone_test", "b_test", "c_test", "d_alone_test"]
        passed, detail, _ = self.run_scripts([self.script(n, sleep) for n in names], workers=4, alone=("a_alone_test", "d_alone_test"))
        self.assertTrue(passed, detail)
        spans = {n: (self.said(n)["began"], self.said(n)["ended"]) for n in names}
        for mine in ("a_alone_test", "d_alone_test"):
            for other in names:
                if other != mine:
                    self.assertTrue(spans[mine][0] >= spans[other][1] or spans[other][0] >= spans[mine][1],
                                    "%s played beside %s: %s" % (mine, other, spans))

    def test_the_log_holds_every_output(self):
        names = ["a_test", "b_test", "c_test"]
        _, _, log = self.run_scripts([self.script(n, code=n == "b_test") for n in names], workers=3)
        for n in names:
            self.assertIn("said by " + n, log)
            self.assertIn("(self-test %s: exit %d in " % (n, n == "b_test"), log)

    def test_a_run_that_judges_time_plays_them_one_at_a_time(self):
        half = max(1, (os.cpu_count() or 2) // 2)
        for level, selected, want in ((gate.LAND_LEVEL, {"repo/code", "harness/self", "build/windows"}, half),
                                      (gate.LAND_LEVEL, {"harness/self", "pace/pc"}, 1),
                                      (gate.LAND_LEVEL, {"harness/self", "pace/tablet"}, 1),
                                      (gate.LAND_LEVEL, {"harness/self", "measure/step/pc"}, 1),
                                      ("main", {"harness/self", "measure/step/tablet"}, 1),
                                      ("main", {"harness/self", "speed/anchor"}, 1),
                                      ("main", {"harness/self", "tour/d3d12"}, half), ("main", None, 1), ("long", None, half),
                                      ("quick", None, half)):
            self.assertEqual(gate.self_workers(SimpleNamespace(level=level, selected=selected)), want, (level, selected))

    def test_the_harness_runs_this_way(self):
        text = inspect.getsource(gate.self_checks)
        self.assertIn("workers=self_workers(g), alone=HARNESS_ALONE", text)
        self.assertEqual(gate.self_workers(), max(1, (os.cpu_count() or 2) // 2))
        stems = {p.stem for p in gate.HARNESS_SELF}
        self.assertEqual(sorted(set(gate.HARNESS_ALONE) - stems), [], "a name that is no script of harness/self")
        self.assertEqual(len(stems), len(gate.HARNESS_SELF), "two scripts of one name would share their folder")


def main():
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("selftest_parallel_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
