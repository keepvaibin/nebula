"""plan_handin_test.py: a step handed in is out of its writer's way, and a refused step never shares a batch (mend M-053;
tools/plan/plan.py `handin`, `land`, `hard`, `batch`).

The commands run in the temporary git tree of plan_fixture with plan_batch_test's gate: the real landing queue of
tools/gate/landing.py with fake checks (a file under faults/ on the tip fails the run). No game, no build, nothing of
D:/NebulaWork/plan.

    python -X utf8 -I tools/gate/tests/plan_handin_test.py

  in_work_until_it_is_handed_in         before handin nothing new is started; after it `next` and `start` give the next step, made
                                        from main
  what_handin_refuses                   a step not started, another agent's, uncommitted changes, no complete hand-off sheet: refused,
                                        and the step stays in the way
  a_step_that_needs_it_waits            the next step of its package is not started from main; `stack` writes it on the handed step
  land_takes_it_from_its_branch         `land` of a handed step: a batch of one, the writer's folder (on its next step, with
                                        uncommitted work) untouched
  hard_and_the_fixers_way_back          `hard` while the writer writes; handin of the same commit refused; a new commit in the fixer's
                                        folder is taken back and lands
  a_refused_step_never_shares_a_batch   named with others after a refusal: set aside, the ready ones land, the exit code 1
  when_none_is_ready_one_goes_alone     a refused step and one that stands on it: the refused one is queued alone
"""
import pathlib
import sys
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
from plan_batch_test import BatchBase, lv, plan  # noqa: E402
from plan_fixture import setup_module, teardown_module  # noqa: E402


def setUpModule():
    setup_module()


def tearDownModule():
    teardown_module()


class HandInBase(BatchBase):
    def begun(self, step_id="P.1", bad=False):
        """The step started in agent 1's folder with one commit."""
        self.t.run(["start", step_id], expect=0)
        name = "faults/%s" % step_id if bad else "runtime/src/render/%s.cpp" % step_id
        self.t.commit(step_id, "%s: the code" % step_id, {name: step_id + "\n"})
        return self.t.folder(step_id)

    def state(self, step_id):
        return plan.find(plan.read_steps(self.t.tree, self.t.live), step_id)

    def shape(self, folder):
        return (self.t.git("rev-parse", "--abbrev-ref", "HEAD", cwd=folder), self.t.git("status", "--porcelain", cwd=folder),
                self.t.git("rev-parse", "HEAD", cwd=folder))


class HandInTest(HandInBase):
    def test_in_work_until_it_is_handed_in(self):
        folder = self.begun()
        code, text = self.t.run(["start", "Q.1"])
        self.assertEqual(code, 1, text)
        self.assertIn("you have P.1 in work", text)
        text = self.t.run(["handin", "P.1"], expect=0)[1]
        self.assertIn("handed in P.1", text)
        self.assertEqual(self.state("P.1")["state"], "started", "not landed: it waits to land")
        self.assertIn("handed in at", self.t.run(["status"], expect=0)[1])
        text = self.t.run(["next"], expect=0)[1]
        self.assertIn("NEXT: Q.1", text)
        self.assertIn("P.1 is handed in and with the lander", text)
        self.t.run(["start", "Q.1"], expect=0)
        self.assertEqual(self.t.git("rev-parse", "--abbrev-ref", "HEAD", cwd=folder), "native/Q.1")
        self.assertEqual(self.t.git("rev-parse", "HEAD", cwd=folder), self.t.git("rev-parse", "origin/main", cwd=folder),
                         "the next step is made from main")
        code, text = self.t.run(["start", "R.1"])
        self.assertEqual(code, 1, "one step in writing at a time: " + text)
        self.assertIn("you have Q.1 in work", text)

    def test_what_handin_refuses(self):
        def refused(words, ids=("handin", "P.1")):
            code, text = self.t.run(list(ids))
            self.assertEqual(code, 1, text)
            self.assertIn(words, text)
            self.assertEqual(lv.read_handed(self.t.live), {}, text)
        refused("handin is for a started step", ("handin", "Q.1"))
        folder = self.begun()
        refused("started by agent 1, not agent 2", ("handin", "P.1", "--agent", "2"))
        (folder / "runtime" / "src" / "render" / "P.1.cpp").write_text("not committed\n", encoding="utf-8")
        refused("uncommitted changes")
        self.t.git("checkout", "-q", "--", ".", cwd=folder)
        with mock.patch.object(plan, "HANDOFF_REQUIRED", True):
            refused("no complete hand-off sheet")
        with mock.patch.object(plan, "prechecks", lambda *a, **k: [["plan.py: a rule refuses it"]]):
            refused("what `land` checks before it queues refuses it")
        self.assertEqual(self.t.run(["start", "Q.1"])[0], 1, "still in the way")

    def test_a_step_that_needs_it_waits(self):
        self.t.landed("P.1", "Q.1", "R.1", "S.1", "T.1")       # the plan's order reaches package A
        folder = self.begun("A.1")
        self.t.run(["handin", "A.1"], expect=0)
        code, text = self.t.run(["start", "A.2"])
        self.assertEqual(code, 1, text)
        self.assertIn("needs first: A.1", text)
        text = self.t.run(["stack"], expect=0)[1]
        self.assertIn("STACKED: A.2", text)
        self.assertEqual(self.t.git("rev-parse", "HEAD", cwd=folder), self.t.git("rev-parse", "native/A.1"))

    def test_land_takes_it_from_its_branch(self):
        folder = self.begun()
        self.t.run(["handin", "P.1"], expect=0)
        self.t.run(["start", "Q.1"], expect=0)
        (folder / "runtime").mkdir(exist_ok=True)
        (folder / "runtime" / "in-writing.cpp").write_text("in work\n", encoding="utf-8")
        before = self.shape(folder)
        text = self.t.run(["land", "P.1"], expect=0)[1]
        self.assertIn("as a batch of one", text)
        self.assertEqual(self.landed(), ["P.1"])
        self.assertEqual(self.shape(folder), before, "the writer's folder is not touched")
        self.assertEqual(lv.read_handed(self.t.live), {})
        self.assertEqual(list(lv.read_state(self.t.live)), ["Q.1"])

    def test_hard_and_the_fixers_way_back(self):
        folder = self.begun(bad=True)
        self.t.run(["handin", "P.1"], expect=0)
        self.t.run(["start", "Q.1"], expect=0)
        (folder / "in-writing.txt").write_text("in work\n", encoding="utf-8")
        before = self.shape(folder)
        code, text = self.t.run(["land", "P.1"])
        self.assertEqual(code, 1, text)
        self.assertIn("NOT LANDED (failed) P.1", text)
        self.assertEqual(self.t.run(["start", "R.1"])[0], 1, "a refused step is not the writer's again: Q.1 is")
        self.t.run(["hard", "P.1", "tour/d3d12 failed"], expect=0)
        self.assertEqual(self.state("P.1")["state"], "blocked")
        self.assertEqual(self.shape(folder), before)
        fixer = self.t.dir / "fixer"
        self.t.git("worktree", "add", "-q", str(fixer), "native/P.1")
        code, text = self.t.run(["handin", "P.1"])
        self.assertEqual(code, 1, text)
        self.assertIn("the commit that was refused", text)
        self.t.git("rm", "-q", "faults/P.1", cwd=fixer)
        (fixer / "runtime" / "src" / "render").mkdir(parents=True, exist_ok=True)
        (fixer / "runtime" / "src" / "render" / "fixed.cpp").write_text("fixed\n", encoding="utf-8")
        self.t.git("add", "-A", cwd=fixer)
        self.t.git("commit", "-q", "-m", "P.1: the fix", cwd=fixer)
        self.t.run(["handin", "P.1"], expect=0)
        self.assertEqual(self.state("P.1")["state"], "started")
        self.t.run(["land", "P.1"], expect=0)
        self.assertEqual(self.landed(), ["P.1"])
        self.assertEqual(self.shape(folder), before, "the writer wrote on all along")


class RefusedAloneTest(HandInBase):
    def refuse_once(self, step_id, base="origin/main"):
        self.write(step_id, base=base, bad=True)
        code, text = self.batch(step_id)
        self.assertEqual(code, 1, text)
        self.checker.calls.clear()

    def test_a_refused_step_never_shares_a_batch(self):
        self.refuse_once("P.1")
        self.write("Q.1")
        self.write("R.1")
        code, text = self.batch("P.1", "Q.1", "R.1")
        self.assertEqual(code, 1, text)
        self.assertIn("SET ASIDE P.1: refused by the gate and not landed since", text)
        self.assertEqual(self.checker.calls, [["batch/Q.1", "batch/R.1"]], "one run, without it")
        self.assertEqual(self.landed(), ["Q.1", "R.1"])
        self.assertIn("BATCH: 2 of 2 landed", text)

    def test_when_none_is_ready_one_goes_alone(self):
        self.refuse_once("A.1")
        a1 = self.t.git("rev-parse", "native/A.1")
        self.write("A.2", base=a1)
        code, text = self.batch("A.2", "A.1")
        self.assertEqual(code, 1, text)
        self.assertIn("SET ASIDE A.2: it stands on A.1", text)
        self.assertEqual(self.checker.calls, [["batch/A.1"]])
        self.assertEqual(self.landed(), [])


def main():
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result      # harness/self gives --work: not used
    print("plan_handin_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
