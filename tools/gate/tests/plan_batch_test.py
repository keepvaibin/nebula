"""plan_batch_test.py: a batch of written steps lands with one run of the gate (mend M-018, `plan.py batch`, tools/gate/landing.py).

The commands run in the temporary git tree of plan_fixture. The gate is the real queue and the real batch runner
(landing.Landing) with a fake checker: a file under faults/ on the tip fails it, anything else passes and moves origin's main to
the tip. No game, no build, no network, nothing of D:/NebulaWork/plan.

    python -X utf8 -I tools/gate/tests/plan_batch_test.py

Each of these was seen to fail with the thing it guards broken (tools/plan/plan.py, tools/gate/landing.py or
docs/plan/.gitattributes, planted for real and put back byte for byte):
  test_a_batch_of_four_with_one_bad_step_lands_the_other_three   a state commit that conflicts is not made again
  test_a_step_that_needs_the_bad_one_is_held                     the runner ignores Needs-branch (A.3 lands without A.2)
  test_a_batch_that_is_refused_queues_nothing                    the hand-off sheet not asked for
  test_what_land_refuses_is_refused_in_a_batch                   `land`'s own checks not asked of a batch
  test_a_pacing_package_lands_alone_and_up_to_six                a pacing step mixed with another package
  test_a_commit_of_a_step_its_branch_does_not_hold_is_refused    another step's commit taken as the step's own
  test_steps_stacked_on_a_landed_step_replay_only_their_own      the landed step's commits replayed again
  test_the_batch_in_the_gate_is_joined_and_holds_its_steps       a step landed, started or blocked while its batch plays
  UnionTest (both)                                               docs/plan/.gitattributes without its two lines
"""
import contextlib
import io
import os
import pathlib
import subprocess
import sys
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
from plan_fixture import TREE, Tree, plan, setup_module, teardown_module, write_steps  # noqa: E402
import landing  # noqa: E402

lv = plan.lv


def setUpModule():
    setup_module()


def tearDownModule():
    teardown_module()


class Checker:
    """The checks of one run: a file under faults/ on the tip fails it; else main moves to the tip, as the gate's move does."""

    def __init__(self, base):
        self.base, self.calls = base, []

    def run(self, tree, tip, names, groups_text, also=""):
        self.calls.append(sorted(names))
        faults = sorted((pathlib.Path(tree) / "faults").glob("*"))
        if faults:
            lines = ["KIND fail tour/d3d12 001 :: %s" % faults[0].name]
            return landing.Result("fail", lines, landing.failures_of_lines(lines))
        self.base.t.git("push", "-q", "origin", "%s:refs/heads/main" % tip, cwd=tree)
        return landing.Result("pass", [], [], moved=tip)


class BatchBase(unittest.TestCase):
    ROWS = (("P.1", "P", "", "open"), ("Q.1", "Q", "", "open"), ("R.1", "R", "", "open"), ("S.1", "S", "", "open"),
            ("T.1", "T", "", "open"), ("A.1", "A", "", "open"), ("A.2", "A", "", "open"), ("A.3", "A", "", "open"),
            ("B.1", "B", "", "open")) + tuple(("G10.%d" % n, "G10", "", "open") for n in range(1, 8))

    def setUp(self):
        self.t = Tree().__enter__()
        self.addCleanup(self.t.__exit__)
        cards = "".join("### %s Step %s\n\n- **Rows.** None.\n\n" % (r[0], r[0]) for r in self.ROWS)
        (plan.native(self.t.tree) / "03-X.md").write_text(cards, encoding="utf-8")
        write_steps(self.t, self.ROWS)
        self.queue = self.t.dir / "queue.tsv"
        self.checker = Checker(self)
        self.gate_args = []
        for patcher in (mock.patch.object(plan, "run_gate", self.gate), mock.patch.object(plan, "QUEUE_FILE", str(self.queue)),
                        mock.patch.object(plan, "alive", lambda pid: pid == os.getpid()), mock.patch.object(plan, "JOIN_POLL", 0),
                        mock.patch.object(plan, "WAIT_POLL", 0.01), mock.patch.object(plan, "WAIT_APPEAR", 0.3)):
            patcher.start()
            self.addCleanup(patcher.stop)
        self.writer = self.t.dir / "writer"
        self.t.git("worktree", "add", "-q", "--detach", str(self.writer), "origin/main")

    # -- the gate: the real queue and batches, the fake checks
    def gate(self, folder, args, out=None, branch=""):
        self.gate_args.append(list(args))
        branches = []
        for word in args[1:]:
            if word.startswith("--"):
                break
            branches.append(word)
        also = [args[args.index("--also") + 1]] if "--also" in args else []
        also += [landing.SECTION_CHECK] if "--section" in args else []
        lines = []
        runner = landing.Landing(landing.Queue(self.queue), self.checker, landing.Repo(plan.GIT), source=self.t.tree,
                                 tree=self.t.dir / "landing", store=plan.failures.Store(self.t.store),
                                 runner=landing.FolderLock(self.t.dir / "landing-runner.lock"), say=lines.append,
                                 sleep=lambda s: None)
        code = runner.land(branches, "1", also=",".join(also))
        return plan.read_land_output(lines, code)

    # -- writing steps with plain git, each branch on `base`
    def write(self, step_id, base="origin/main", bad=False, files=None, message=None):
        branch = "native/" + step_id
        self.t.git("checkout", "-q", "-B", branch, base, cwd=self.writer)
        name = "faults/%s" % step_id if bad else "runtime/src/render/%s.cpp" % step_id
        for path, text in (files or {name: step_id + "\n"}).items():
            (self.writer / path).parent.mkdir(parents=True, exist_ok=True)
            (self.writer / path).write_bytes(text.encode("utf-8"))        # the bytes as given: no line end is changed
        self.t.git("add", "-A", cwd=self.writer)
        self.t.git("commit", "-q", "-m", message or "%s: the code" % step_id, cwd=self.writer)
        sha = self.t.git("rev-parse", "HEAD", cwd=self.writer)
        self.t.git("checkout", "-q", "--detach", "origin/main", cwd=self.writer)
        return sha

    # -- looking at origin's main
    def main(self):
        return self.t.git("rev-parse", "main", cwd=self.t.origin)

    def main_files(self):
        return self.t.git("ls-tree", "-r", "--name-only", "main", cwd=self.t.origin).splitlines()

    def main_rows(self):
        text = self.t.git("show", "main:%s/steps.tsv" % plan.NATIVE, cwd=self.t.origin)
        return {line.split("\t")[1]: line.split("\t")[6:8] for line in text.splitlines()[1:]}

    def landed(self):
        return sorted(k for k, v in self.main_rows().items() if v[0] == "landed")

    def queued(self):
        return landing.Queue(self.queue).read()

    def batch(self, *ids, expect=None):
        return self.t.run(["batch", *ids], expect)


class BadStepTest(BatchBase):
    def test_a_batch_of_four_with_one_bad_step_lands_the_other_three(self):
        self.t.run(["start", "P.1"], expect=0)
        folder = self.t.folder("P.1")
        codes = {"P.1": self.t.commit("P.1", "P.1: the code", {"runtime/src/render/P.1.cpp": "p\n"})}
        # agent 1 is on a later step, with work it has not committed
        self.t.git("checkout", "-q", "-b", "native/later", cwd=folder)
        (folder / "runtime" / "src" / "render" / "a.cpp").write_text("in work\n", encoding="utf-8")
        for step_id, bad in (("Q.1", True), ("R.1", False), ("S.1", False)):
            codes[step_id] = self.write(step_id, bad=bad)[:9]
        tips = {k: self.t.git("rev-parse", "native/" + k) for k in codes}
        before = (self.t.git("rev-parse", "--abbrev-ref", "HEAD", cwd=folder), self.t.git("status", "--porcelain", cwd=folder),
                  self.t.git("rev-parse", "HEAD", cwd=folder))
        code, text = self.batch("P.1", "Q.1", "R.1", "S.1")
        self.assertEqual(code, 1, text)
        self.assertIn("BATCH: 3 of 4 landed: P.1, R.1, S.1.", text)
        self.assertIn("NOT LANDED (failed) Q.1: tour/d3d12: Q.1", text)
        self.assertEqual(self.landed(), ["P.1", "R.1", "S.1"])
        rows = self.main_rows()
        self.assertEqual({k: rows[k][1] for k in ("P.1", "R.1", "S.1")}, {k: codes[k] for k in ("P.1", "R.1", "S.1")},
                         "each step with its own code commit")
        files = self.main_files()
        self.assertEqual([f for f in files if f.startswith("faults/")], [])
        for k in ("P.1", "R.1", "S.1"):
            self.assertIn("runtime/src/render/%s.cpp" % k, files)
        self.assertEqual(len(self.checker.calls[0]), 4, "one run for the four first")
        self.assertEqual(len(self.gate_args), 1, "one call of the gate")
        self.assertIn("--section", self.gate_args[0], "four steps landed one by one would have had a section's full check")
        self.assertEqual({k: self.t.git("rev-parse", "native/" + k) for k in codes}, tips, "no step's branch is written")
        self.assertEqual((self.t.git("rev-parse", "--abbrev-ref", "HEAD", cwd=folder), self.t.git("status", "--porcelain", cwd=folder),
                          self.t.git("rev-parse", "HEAD", cwd=folder)), before, "the agent's folder is not touched")
        self.assertEqual([x["step"] for x in lv.read_landings(self.t.live)], ["P.1", "R.1", "S.1"])
        self.assertEqual(lv.read_state(self.t.live), {}, "P.1 is no longer in work")
        self.assertEqual(lv.read_batch(self.t.live), [])
        self.assertTrue(plan.failures.Store(self.t.store).last_line("native/Q.1"), "the failure is counted under the step's branch")
        self.assertIn("HARD: Q.1 is blocked", self.t.run(["hard", "Q.1", "tour/d3d12"], expect=0)[1])

    def test_a_step_that_needs_the_bad_one_is_held(self):
        a1 = self.write("A.1")
        a2 = self.write("A.2", base=a1, bad=True)
        self.write("A.3", base=a2)
        self.write("B.1")
        code, text = self.batch("A.3", "B.1", "A.2", "A.1")
        self.assertEqual(code, 1, text)
        self.assertEqual(self.landed(), ["A.1", "B.1"])
        self.assertIn("NOT LANDED (failed) A.2:", text)
        self.assertIn("HELD A.3: held: it needs batch/A.2, which did not land", text)
        self.assertNotIn("runtime/src/render/A.3.cpp", self.main_files())
        self.assertFalse([c for c in self.checker.calls if "batch/A.3" in c and "batch/A.2" not in c], "A.3 is never run without A.2")


class RefusalTest(BatchBase):
    def refused(self, ids, words):
        main, queued = self.main(), self.queued()
        code, text = self.batch(*ids)
        self.assertEqual(code, 1, text)
        self.assertIn(words, text)
        self.assertEqual((self.main(), self.queued()), (main, queued), "nothing was queued")
        self.assertEqual(self.gate_args, [])
        self.assertEqual(lv.read_batch(self.t.live), [])

    def test_a_batch_that_is_refused_queues_nothing(self):
        for step_id in ("P.1", "Q.1", "R.1", "S.1", "T.1"):
            self.write(step_id)
        self.refused(["P.1", "Q.1", "R.1", "S.1", "T.1"], "5 steps are more than one batch holds (4;")
        self.refused(["P.1", "P.1"], "a step is named twice")
        self.refused(["P.1", "A.1"], "the branch native/A.1 is not there")
        a1 = self.write("A.1")
        self.write("B.1", base=a1)
        self.refused(["P.1", "B.1"], "holds commits of native/A.1, and step A.1 is neither landed nor earlier in this batch")
        self.write("A.3")
        self.refused(["A.1", "A.3"], "step A.3 needs first: A.2 (open): neither landed nor in this batch")
        self.t.git("branch", "-f", "native/A.2", "origin/main")
        self.refused(["A.1", "A.2"], "native/A.2 has no commit of its own")
        with mock.patch.object(plan, "HANDOFF_REQUIRED", True):
            self.refused(["P.1"], "step P.1 has no complete hand-off sheet")
        lv.set_state_entry(self.t.live, "Q.1", "blocked", 1, "hard: x")
        self.refused(["P.1", "Q.1"], "step Q.1 is blocked (hard: x)")
        self.t.git("checkout", "-q", "native/R.1", cwd=self.writer)
        (self.writer / "runtime" / "src" / "render" / "R.1.cpp").write_text("more\n", encoding="utf-8")
        self.refused(["P.1", "R.1"], "is on native/R.1 with uncommitted changes")
        self.t.git("checkout", "-q", "--", ".", cwd=self.writer)
        landing.Queue(self.queue).add(["native/other"], "1", lambda b: "abc")
        self.refused(["P.1"], "the landing queue is not idle (native/other)")

    def test_what_land_refuses_is_refused_in_a_batch(self):
        self.write("P.1", files={"tools/gate/x.py": "x\n"})
        self.write("Q.1")
        main = self.main()
        code, text = self.batch("P.1", "Q.1")
        self.assertEqual(code, 1, text)
        self.assertIn("P.1: plan.py: step P.1 changes files of the test tools", text)
        self.assertEqual((self.main(), self.queued(), lv.read_batch(self.t.live)), (main, [], []))

    def test_a_pacing_package_lands_alone_and_up_to_six(self):
        tip = "origin/main"
        for n in range(1, 8):
            tip = self.write("G10.%d" % n, base=tip)
        self.write("P.1")
        self.refused(["G10.1", "P.1"], "lands in a batch of its own package only, never mixed")
        self.refused(["G10.%d" % n for n in range(1, 8)], "7 steps are more than one batch holds")
        code, text = self.batch(*["G10.%d" % n for n in range(1, 7)], expect=0)
        self.assertEqual(self.landed(), ["G10.%d" % n for n in range(1, 7)], text)
        self.assertEqual(len(self.checker.calls), 1, "one run")

    def test_a_commit_of_a_step_its_branch_does_not_hold_is_refused(self):
        a1 = self.write("A.1")
        self.write("A.2", base=a1)
        self.write("A.1", files={"runtime/src/render/A.1.cpp": "rewritten\n"})
        self.refused(["A.1", "A.2"], "of step A.1, which native/A.1 as it stands does not hold")


class StackedTest(BatchBase):
    def test_steps_stacked_on_a_landed_step_replay_only_their_own(self):
        def a_cpp(*lines):
            return {"runtime/src/render/a.cpp": "".join(line + "\r\n" for line in lines)}     # the fixture's file has these ends
        a1 = self.write("A.1", files=a_cpp("a", "b", "c", "one"))
        a2 = self.write("A.2", base=a1, files=a_cpp("a", "b", "c", "two"))
        self.write("A.3", base=a2, files=a_cpp("a", "b", "c", "three"))
        lv.push_stack(self.t.live, 1, "A.2", "A.1", a1)
        # P.1 lands first and changes a line beside A.1's: what main then holds of A.1 is not the same patch as A.1's branch has
        self.write("P.1", files=a_cpp("P", "b", "c"))
        self.batch("P.1", expect=0)
        self.batch("A.1", expect=0)
        self.assertNotIn("--section", self.gate_args[-1])
        text = self.batch("A.2", "A.3", expect=0)[1]
        self.assertEqual(self.landed(), ["A.1", "A.2", "A.3", "P.1"], text)
        self.assertEqual(self.t.git("show", "main:runtime/src/render/a.cpp", cwd=self.t.origin), "P\nb\nc\nthree")
        subjects = self.t.git("log", "--format=%s", "main", cwd=self.t.origin).splitlines()
        self.assertEqual(subjects.count("A.1: the code"), 1)
        self.assertEqual(lv.read_stack(self.t.live, 1), [])
        self.assertEqual(self.batch("A.2", expect=0)[1].count("step A.2 is landed already"), 1)

    def test_a_step_land_cannot_take_from_its_folder_is_named_the_way(self):
        self.t.run(["start", "P.1"], expect=0)
        folder = self.t.folder("P.1")
        self.t.commit("P.1", "P.1: the code", {"runtime/src/render/P.1.cpp": "p\n"})
        self.t.git("checkout", "-q", "-b", "native/later", cwd=folder)
        self.assertIn("plan.py batch P.1", self.t.run(["land", "P.1"], 1)[1])
        self.batch("P.1", expect=0)
        self.assertEqual(self.landed(), ["P.1"])


class UnionTest(BatchBase):
    """docs/plan/.gitattributes: the append-only tables, the repository's own files, merge by union."""
    DECISIONS = "docs/plan/native/decisions.tsv"
    LOG = "docs/plan/strictness-log.tsv"

    def setUp(self):
        super().setUp()
        for name in ("docs/plan/.gitattributes", self.DECISIONS, self.LOG):
            (self.t.tree / name).write_bytes((TREE / name).read_bytes().replace(b"\r\n", b"\n"))
        self.t.push_plan_files("the tables")

    def appends(self, step_id, base="origin/main"):
        """A step's branch with one line more at the end of each of the two tables."""
        before = {n: self.t.git("show", "origin/main:" + n) + "\n" for n in (self.DECISIONS, self.LOG)}
        return self.write(step_id, base=base, files={
            self.DECISIONS: before[self.DECISIONS] + "2026-11-28\t%s\tdecided by %s\ta reason\t-\n" % (step_id, step_id),
            self.LOG: before[self.LOG] + "2026-11-28\ttools/x.py\tby %s\twhy\tdoc\t%s\t-\n" % (step_id, step_id)})

    def both_kept(self, folder, ref):
        for name, mark in ((self.DECISIONS, "decided by %s"), (self.LOG, "by %s")):
            text = self.t.git("show", "%s:%s" % (ref, name), cwd=folder)
            before = (TREE / name).read_text(encoding="utf-8").splitlines()
            self.assertEqual(text.splitlines()[:len(before)], before, "no line of before is changed")
            self.assertEqual(len(text.splitlines()), len(before) + 2, name)
            for step_id in ("P.1", "Q.1"):
                self.assertIn(mark % step_id, text)

    def test_two_branches_that_append_rebase_onto_each_other(self):
        self.appends("P.1")
        self.appends("Q.1")
        for upper, under in (("Q.1", "P.1"), ("P.1", "Q.1")):
            self.t.git("checkout", "-q", "-B", "rebased", "native/" + upper, cwd=self.writer)
            self.t.git("rebase", "-q", "native/" + under, cwd=self.writer)       # raises on a conflict
            self.both_kept(self.writer, "HEAD")
        # the tables' own readings of the union: the plan tool's decisions and the strictness log's columns
        self.assertEqual({r["what"] for r in plan.read_decisions(self.writer)} >= {"decided by P.1", "decided by Q.1"}, True)
        log = (self.writer / self.LOG).read_text(encoding="utf-8").splitlines()
        self.assertEqual(log[0].split("\t"), list(plan.strictness.LOG_COLUMNS))
        self.assertEqual({len(line.split("\t")) for line in log[1:]}, {len(plan.strictness.LOG_COLUMNS)})

    def test_the_gates_replay_keeps_both_and_an_unmarked_table_still_conflicts(self):
        self.appends("P.1")
        self.appends("Q.1")
        code, text = self.batch("P.1", "Q.1", expect=0)
        self.assertEqual(len(self.checker.calls), 1, text)
        self.t.git("fetch", "-q", "origin")
        self.both_kept(self.t.tree, "origin/main")
        ledger = "".join(line + "\r\n" for line in self.t.git("show", "origin/main:" + plan.LEDGER).splitlines())
        for step_id in ("R.1", "S.1"):
            self.write(step_id, files={plan.LEDGER: ledger + "P-9\t1\tE0\topen\t\t%s\t\r\n" % step_id})
        prepared = landing.prepare(landing.Repo(plan.GIT), self.t.dir / "landing", ["native/R.1", "native/S.1"])
        self.assertEqual((prepared.order, list(prepared.conflicts)), (["native/R.1"], ["native/S.1"]))


class JoinTest(BatchBase):
    def test_the_batch_in_the_gate_is_joined_and_holds_its_steps(self):
        self.write("P.1")
        self.write("Q.1")

        def cut(folder, args, out=None, branch=""):
            landing.Queue(self.queue).add(["batch/P.1", "batch/Q.1"], "1", lambda b: "abc")
            raise KeyboardInterrupt
        with mock.patch.object(plan, "run_gate", cut), mock.patch.object(lv, "drop_batch", lambda live: None):
            with contextlib.redirect_stdout(io.StringIO()), self.assertRaises(KeyboardInterrupt):
                self.batch("P.1", "Q.1")
        self.assertEqual([r["step"] for r in lv.read_batch(self.t.live)], ["P.1", "Q.1"])
        for args in (["land", "P.1"], ["start", "P.1"], ["blocked", "P.1", "x"]):
            self.assertIn("step P.1: a batch is in the gate's hands", self.t.run(args, 1)[1])
        code, text = self.t.run(["wait", "Q.1", "--minutes", "0"])
        self.assertEqual(code, 3, text)
        self.write("R.1")
        self.assertIn("One batch at a time", self.batch("R.1", expect=1)[1])
        text = self.batch("P.1", "Q.1", expect=0)[1]
        self.assertIn("joined the batch of P.1, Q.1", text)
        self.assertEqual(self.landed(), ["P.1", "Q.1"])
        self.assertEqual(lv.read_batch(self.t.live), [])
        self.assertEqual(self.t.run(["wait", "Q.1", "--minutes", "0"]), (0, "LANDED: Q.1\n"))


if __name__ == "__main__":
    # the gate runs each self-test through guarded.py with options of its own (--work): they are not unittest's
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("plan_batch_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
