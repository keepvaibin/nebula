"""icarus_test.py: the Icarus lane (tools/gate/icarus.py, mend M-024), without Icarus, a build, a graphics card or a tablet.

    python -X utf8 -I tools/gate/tests/icarus_test.py [--work FOLDER]

The second PC is a fake: it records what it was asked and hands back the result the case plants. The lock folder, the runs and the
proofs are temporary folders; the gate's check runs for real on a Gate object whose tree hash the case reads from this tree.

The gate (gate.py harness/self):
  a_proof_of_this_tree_is_taken       a landing's run records harness/self pass, `proved on Icarus`, and starts no script
  another_tree_is_not_taken           a proof filed under this tree's name that says another tree, or filed under another name, is not
                                      used: the scripts run here
  a_failed_or_missing_proof_runs_here the check failed once and passed alone there, was not run there, the machine could not run it,
                                      the run there did not end, the file is damaged or absent: the scripts run here
  a_filed_fail_is_the_checks_fail     a proof of this tree that says harness/self failed there fails the check: no script runs here
  a_dirty_tree_runs_here              uncommitted changes: the scripts run here
  only_a_landing_takes_it             a run that does not move main takes no proof unless --icarus-proofs names the folder
  nothing_else_is_left_out            unit/windows, unit/game and description/self run here whatever the proof says
The gate asks (gate.harness_self with the lane beside the run, mend M-033):
  a_verdict_is_taken_or_asked_for     a pass of the lane beside is the check's pass with no script here and no second run there; a plan
                                      with no step there asks for harness/self alone
  planted_fail_on_icarus              harness/self fails there: the check fails, though the scripts here would pass
  planted_other_tree                  a result or a proof of another tree or commit is no verdict: the scripts run here, and their
                                      failure fails the check
  planted_missing_verdict             away, a broken lane, env, a flake, a step not run, a run that did not end: never a pass of its own;
                                      the scripts run here and their failure fails the check
  a_busy_icarus_is_waited_for         the lock held or a task there: asked again until it is free, no script here; busy past the limit:
                                      the scripts run here
  never_beside_a_measure              measure.lock held by a process that runs: no script starts, and the check is env, not judged
The lane before the main gate (icarus.Lane.precheck, landing.Landing):
  which_steps                         a build or full plan: every step; a tools plan: harness/self; documents: nothing
  a_pass_goes_on                      every step passed: the main gate runs, the proof is filed under the tree's name
  a_fail_goes_back                    a step failed there: the batch is failed with KIND icarus/<step>, the log's folder is named, the
                                      main gate is not run, main does not move
  away_busy_broken_go_on              unreachable, busy, the lock held, a step that is env, a result that did not end, a lane that
                                      raised: the main gate runs, nothing is failed
  the_lock                            icarus.lock holds a holder.txt while the lane runs and is gone after; gate.lock is never made
  a_proof_is_not_made_twice           a tree already proved whole is not run again
  a_planted_branch_never_pushed       the lane pushes only to its own ref of the mirror
  the_default_is_off_in_a_self_test   no lane for a queue of its own or under NEBULA_SELF_TEST
  the_first_error_line                a sanitizer's report before ctest's line; no test number, seconds, process number or address
The processor-time test on Icarus (icarus_remote.py, icarus_linux.sh; mend M-037):
  the_timing_test_runs_alone          no run that holds it goes on beside another run there: the three Linux sets leave it out, and it
                                      runs from each set's build after the Windows and Linux work, before harness/self
  a_failing_timing_test_refuses       linux/timing fails with the test's line, the lane refuses it, and a branch that has the old
                                      failure twice counts the new one once
  a_set_that_did_not_pass             its build is not timed (it may be an earlier commit's): not-run, or the fail of a timed set; a
                                      machine fault of the timing run is env
  the_script                          icarus_linux.sh run with stand-in tools: `apart` leaves the test out, `timing` runs it alone from
                                      each build with that set's options, and a failure refuses
What a landing that does not take harness/self still asks (mend M-043):
  a_step_landing_does_not_wait        a step's changed files give no harness/self step there, by the real scope table; a file the
                                      self-tests read gives the scripts that read it, each a step `seen/<script>`, and no other
  planted_tool_change_takes_it        the same files with any tool file, or a file no row names, or no list of files: harness/self goes
                                      with the build, and its failure there refuses the landing
  planted_seen_script_refuses         a `seen/` script that fails there fails the batch with its KIND line
  a_part_is_no_proof                  a tree proved without harness/self leaves the check unproved: it is asked for, not taken
  every_row_names_what_is_there       each script of SELF_SEES is one of the self-tests and each pattern matches a tracked file
  the_remote_runs_the_named_script    icarus_remote.py runs just that script; one that fails twice is fail, an unknown name is env
Exit 0 when every case holds.
"""
import argparse
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import threading
import time
import types
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import icarus  # noqa: E402
import icarus_remote  # noqa: E402
import landing  # noqa: E402
import scope  # noqa: E402
sys.path.insert(0, str(HERE.parent.parent / "plan"))
import failures  # noqa: E402

GIT = gate.GIT
WORK = None


def folder():
    return pathlib.Path(tempfile.mkdtemp(dir=WORK))


def checks(**states):
    """The checks of a result: every step passes unless `states` (names with _ for /) says otherwise."""
    out = {name: {"state": "pass", "detail": "ok", "seconds": 1.0, "log": name.replace("/", "-") + ".log"} for name in icarus.ALL_STEPS}
    for key, state in states.items():
        name = key.replace("_", "/", 1)
        if state is None:
            del out[name]
        else:
            out[name] = dict(out[name], state=state, detail="planted %s" % state)
    return out


# The gate ----------------------------------------------------------------------------------------------------------------


def run_harness(proofs, move=True, given=True, dirty=False):
    """harness/self as a landing's run has it, the scripts replaced by a fake that records that it ran. Returns (row, ran)."""
    ran = []
    real = gate.scripts

    def fake(g, paths, extra=(), workers=1, alone=()):
        def fn(log):
            if paths is gate.HARNESS_SELF:
                ran.append("scripts")
            return True, "ran here"
        return fn
    work = folder()
    args = argparse.Namespace(mode="land", only="", serial=False, work=str(work), build_root=str(work / "build"), out=None, mods="off",
                              move=move, icarus_proofs=str(proofs) if given else None)
    gate.scripts = fake
    try:
        g = gate.Gate(args)
        g.dirty = dirty
        gate.harness_first(g)
        gate.self_checks(g)
        g.join_first()
    finally:
        gate.scripts = real
    rows = {r["check"]: r for r in g.results}
    return rows["harness/self"], ran


def tree_now():
    return gate.git("rev-parse", "HEAD^{tree}")


def file_proof(proofs, name, tree, result_checks, complete=True):
    proofs.mkdir(parents=True, exist_ok=True)
    body = {"tree": tree, "commit": "c" * 40, "complete": complete, "run": "R", "checks": result_checks}
    (proofs / ("%s.json" % name)).write_text(json.dumps(body), encoding="utf-8")


class GateTakesAProof(unittest.TestCase):
    def test_a_proof_of_this_tree_is_taken(self):
        proofs = folder()
        file_proof(proofs, tree_now(), tree_now(), checks())
        row, ran = run_harness(proofs)
        self.assertEqual((row["state"], ran), ("pass", []), row)
        self.assertTrue(row["detail"].startswith("proved on Icarus: tree %s" % tree_now()[:12]), row["detail"])

    def test_another_tree_is_not_taken(self):
        for name, said in ((tree_now(), "0" * 40), ("0" * 40, "0" * 40), ("0" * 40, tree_now())):
            proofs = folder()
            file_proof(proofs, name, said, checks())
            row, ran = run_harness(proofs)
            self.assertEqual((row["detail"], ran), ("ran here", ["scripts"]), (name, said))

    def test_a_failed_or_missing_proof_runs_here(self):
        cases = [dict(result_checks=checks(harness_self=s)) for s in ("flake", "env", "not-run", None)]
        cases.append(dict(result_checks=checks(), complete=False))
        for case in cases:
            proofs = folder()
            file_proof(proofs, tree_now(), tree_now(), **case)
            self.assertEqual(run_harness(proofs)[1], ["scripts"], case)
        damaged = folder()
        (damaged / ("%s.json" % tree_now())).write_text("{", encoding="utf-8")
        self.assertEqual(run_harness(damaged)[1], ["scripts"])
        self.assertEqual(run_harness(folder())[1], ["scripts"])

    def test_a_filed_fail_is_the_checks_fail(self):
        proofs = folder()
        file_proof(proofs, tree_now(), tree_now(), checks(harness_self="fail"))
        row, ran = run_harness(proofs)
        self.assertEqual((row["state"], ran), ("fail", []), row)
        self.assertTrue(row["detail"].startswith("failed on Icarus: tree %s" % tree_now()[:12]), row["detail"])

    def test_a_dirty_tree_runs_here(self):
        proofs = folder()
        file_proof(proofs, tree_now(), tree_now(), checks())
        self.assertEqual(run_harness(proofs, dirty=True)[1], ["scripts"])

    def test_only_a_landing_takes_it(self):
        proofs = folder()
        file_proof(proofs, tree_now(), tree_now(), checks())
        was = icarus.PROOFS
        icarus.PROOFS = proofs
        env = os.environ.pop("NEBULA_SELF_TEST", None)
        try:
            self.assertEqual(run_harness(proofs, move=False, given=False)[1], ["scripts"])
            self.assertEqual(run_harness(proofs, move=True, given=False)[1], [])
            self.assertEqual(run_harness(proofs, move=False, given=True)[1], [])
            os.environ["NEBULA_SELF_TEST"] = "1"
            self.assertEqual(run_harness(proofs, move=True, given=False)[1], ["scripts"])
        finally:
            icarus.PROOFS = was
            os.environ.pop("NEBULA_SELF_TEST", None)
            if env is not None:
                os.environ["NEBULA_SELF_TEST"] = env

    def test_nothing_else_is_left_out(self):
        proofs = folder()
        file_proof(proofs, tree_now(), tree_now(), checks())
        g = types.SimpleNamespace(args=argparse.Namespace(icarus_proofs=str(proofs), move=True), dirty=False)
        for name in ("unit/windows", "unit/game", "description/self", "build/windows"):
            self.assertIsNone(icarus.proved(g.args, g.dirty, tree_now(), name), name)
        self.assertIsNotNone(icarus.proved(g.args, g.dirty, tree_now(), "harness/self"))


# The lane ----------------------------------------------------------------------------------------------------------------


class FakeRemote:
    """The second PC: `answer(commit, tree, steps)` gives the result's checks; `away`/`busy`/`breaks` plant what stops a run."""

    def __init__(self, result=None, away="", busy="", breaks=False, complete=True):
        self.result, self.away, self.busy, self.breaks, self.complete = result, away, busy, breaks, complete
        self.asked, self.during = [], None

    def run(self, repo_tree, commit, tree_hash, steps, folder_, say):
        self.asked.append((commit, tree_hash, steps))
        if self.during:
            self.during()
        if self.breaks:
            raise OSError("planted")
        if self.away:
            raise icarus.NotJudged("away: " + self.away)
        if self.busy:
            raise icarus.Busy("busy: " + self.busy)
        got = self.result if self.result is not None else checks()
        return {"commit": commit, "tree": tree_hash, "complete": self.complete, "checks": {k: v for k, v in got.items() if k in steps}}


def git(tree, *args):
    return subprocess.run([GIT, "-C", str(tree), *args], capture_output=True, text=True, check=True).stdout.strip()


class World:
    def __init__(self):
        self.t = folder()
        self.tree = self.t / "tree"
        self.tree.mkdir()
        git(self.tree, "init", "-q", "-b", "main")
        git(self.tree, "config", "user.email", "t@t")
        git(self.tree, "config", "user.name", "t")
        (self.tree / "a.txt").write_text("a\n", encoding="utf-8")
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-qm", "base")
        self.tip = git(self.tree, "rev-parse", "HEAD")
        self.hash = git(self.tree, "rev-parse", "HEAD^{tree}")
        self.root = self.t / "icarus"
        self.lock = self.t / "plan" / "icarus.lock"
        self.said = []

    def lane(self, remote):
        return icarus.Lane(remote, root=self.root, lock=self.lock, say=self.said.append)

    def plan(self, *groups, full=False):
        return scope.Plan(list(groups), full, [], {})


class TheLane(unittest.TestCase):
    def test_which_steps(self):
        w = World()
        self.assertEqual(icarus.steps_for(w.plan("repo", "build", "unit")), icarus.ALL_STEPS)
        self.assertEqual(icarus.steps_for(w.plan(full=True)), icarus.ALL_STEPS)
        self.assertEqual(icarus.steps_for(w.plan("repo", "tools")), ("harness/self",))
        self.assertEqual(icarus.steps_for(w.plan("repo")), ())
        remote = FakeRemote()
        self.assertIsNone(w.lane(remote).precheck(w.tree, w.tip, w.plan("repo"), ["b"]))
        self.assertEqual(remote.asked, [])

    def test_a_pass_goes_on(self):
        w = World()
        remote = FakeRemote()
        self.assertIsNone(w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["b"]))
        self.assertEqual(remote.asked, [(w.tip, w.hash, icarus.ALL_STEPS)])
        proof = json.loads((w.root / "proofs" / ("%s.json" % w.hash)).read_text(encoding="utf-8"))
        self.assertEqual((proof["tree"], proof["complete"], proof["checks"]["linux/asan"]["state"]), (w.hash, True, "pass"))
        self.assertTrue(any("proved on Icarus" in line for line in w.said), w.said)

    def test_a_fail_goes_back(self):
        for step in icarus.ALL_STEPS:
            w = World()
            planted = checks()
            planted[step] = dict(planted[step], state="fail", detail="planted fault")
            result = w.lane(FakeRemote(planted)).precheck(w.tree, w.tip, w.plan("build"), ["b"])
            self.assertEqual(result.verdict, "fail", step)
            self.assertEqual(result.failures, [("icarus/" + step, "fail", "planted fault")])
            self.assertEqual(result.lines, ["KIND fail icarus/%s - :: planted fault" % step])
            self.assertEqual(json.loads((pathlib.Path(result.run_folder) / "verdict.json").read_text(encoding="utf-8"))["lines"], result.lines)
            self.assertTrue(any(result.run_folder in line for line in w.said), w.said)
            self.assertFalse(result.moved)

    def test_away_busy_broken_go_on(self):
        env = checks(linux_plain="env")
        cases = [FakeRemote(away="no route"), FakeRemote(busy="a task runs"), FakeRemote(breaks=True), FakeRemote(env),
                 FakeRemote(complete=False), FakeRemote(checks(harness_self="flake")), FakeRemote(checks(linux_thread=None))]
        for remote in cases:
            w = World()
            self.assertIsNone(w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["b"]), vars(remote))
            self.assertTrue(any("the main gate runs" in line for line in w.said), w.said)
            self.assertFalse(w.lock.exists())
        w = World()
        w.lock.mkdir(parents=True)
        (w.lock / "holder.txt").write_text("by hand\n", encoding="utf-8")
        remote = FakeRemote()
        self.assertIsNone(w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["b"]))
        self.assertEqual(remote.asked, [])
        self.assertTrue(w.lock.exists(), "a lock this run did not take stays")

    def test_the_lock(self):
        w = World()
        remote, seen = FakeRemote(), []
        remote.during = lambda: seen.append(((w.lock / "holder.txt").read_text(encoding="utf-8"), sorted(p.name for p in w.lock.parent.iterdir())))
        w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["batch/X"])
        self.assertIn("batch/X", seen[0][0])
        self.assertIn("pid %d" % os.getpid(), seen[0][0])
        self.assertEqual(seen[0][1], ["icarus.lock"])
        self.assertFalse(w.lock.exists())

    def test_a_proof_is_not_made_twice(self):
        w = World()
        remote = FakeRemote()
        w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["b"])
        w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["b"])
        self.assertEqual(len(remote.asked), 1)
        # A tree proved for harness/self alone is run again for a plan that needs every step.
        w, remote = World(), FakeRemote()
        w.lane(remote).precheck(w.tree, w.tip, w.plan("tools"), ["b"])
        w.lane(remote).precheck(w.tree, w.tip, w.plan("build"), ["b"])
        self.assertEqual([a[2] for a in remote.asked], [("harness/self",), icarus.ALL_STEPS])

    def test_a_planted_branch_never_pushed(self):
        command = icarus.push_command("a" * 40)
        self.assertEqual(command[-1], "%s:refs/heads/from-pc/icarus" % ("a" * 40))
        self.assertEqual(command[-2], "%s:%s" % (icarus.HOST, icarus.MIRROR))
        self.assertNotIn("origin", command)

    def test_the_default_is_off_in_a_self_test(self):
        env = {k: os.environ.pop(k, None) for k in ("NEBULA_SELF_TEST", "NEBULA_ICARUS")}
        try:
            args = argparse.Namespace(queue_file=str(landing.QUEUE), icarus=None)
            self.assertEqual(icarus.host_of(args), "icarus")
            self.assertEqual(icarus.host_of(argparse.Namespace(queue_file="x/queue.tsv", icarus=None)), "")
            os.environ["NEBULA_SELF_TEST"] = "1"
            self.assertEqual(icarus.host_of(args), "")
            del os.environ["NEBULA_SELF_TEST"]
            os.environ["NEBULA_ICARUS"] = "off"
            self.assertEqual(icarus.host_of(args), "")
        finally:
            for k, v in env.items():
                os.environ.pop(k, None)
                if v is not None:
                    os.environ[k] = v


class Planted:
    """The second PC that answers each call with the next of `answers` (the last one again): a FakeRemote."""

    def __init__(self, *answers):
        self.answers, self.asked = list(answers), []

    def run(self, repo_tree, commit, tree_hash, steps, folder_, say):
        remote = self.answers[min(len(self.asked), len(self.answers) - 1)]
        self.asked.append(steps)
        got = remote.run(repo_tree, commit, tree_hash, steps, folder_, say)
        other = getattr(remote, "other", {})
        return dict(got, **other)


def other_result(**what):
    remote = FakeRemote()
    remote.other = what
    return remote


def asked_gate(remote, groups=("tools",), here=True, root=None, clock=None, gate_lock=None):
    """harness/self as a landing has it, the lane beside it on a planted second PC; the scripts here are a fake that records it ran and
    passes or not as `here` says. Returns (row, how often the scripts ran, the remote)."""
    t = folder()
    root = root or t / "icarus"
    ran, said = [], []
    real = gate.scripts

    def fake(g, paths, extra=(), workers=1, alone=()):
        def fn(log):
            if paths is gate.HARNESS_SELF:
                ran.append("scripts")
            return here, "ran here: %s" % ("pass" if here else "planted fail")
        return fn
    args = argparse.Namespace(mode="land", only="", serial=False, work=str(t), build_root=str(t / "build"), out=None, mods="off",
                              move=True, icarus_proofs=str(root / "proofs"), gate_lock=str(gate_lock or t / "plan" / "gate.lock"))
    clock_of = {"clock": clock} if clock else {}
    beside = gate.IcarusBeside("icarus", scope.Plan(list(groups), False, [], {}), gate.git("rev-parse", "HEAD"), ["b"],
                               make=lambda host, cancel: icarus.Lane(remote, root=root, lock=t / "plan" / "icarus.lock", say=said.append,
                                                                     **clock_of))
    args.icarus_beside = beside
    gate.scripts, poll = fake, icarus.POLL_SECONDS
    icarus.POLL_SECONDS = 0.01
    try:
        g = gate.Gate(args)
        g.dirty = False
        gate.harness_first(g)
        gate.self_checks(g)
        g.join_first()
        beside.end(wait=True)
    finally:
        gate.scripts, icarus.POLL_SECONDS = real, poll
    rows = {r["check"]: r for r in g.results}
    return rows["harness/self"], len(ran), remote


class TheGateAsks(unittest.TestCase):
    def test_a_verdict_is_taken_or_asked_for(self):
        for groups, steps in ((("tools",), [("harness/self",)]), (("build",), [icarus.ALL_STEPS]), (("repo",), [("harness/self",)])):
            row, ran, remote = asked_gate(Planted(FakeRemote()), groups, here=False)
            self.assertEqual((row["state"], ran, remote.asked), ("pass", 0, steps), (groups, row))
            self.assertTrue(row["detail"].startswith("proved on Icarus: tree %s" % tree_now()[:12]), row["detail"])

    def test_a_run_away_at_the_start_is_asked_again(self):
        row, ran, remote = asked_gate(Planted(FakeRemote(away="no route"), FakeRemote()), here=False)
        self.assertEqual((row["state"], ran, len(remote.asked)), ("pass", 0, 2), row)

    def test_planted_fail_on_icarus(self):
        for remote, groups in ((FakeRemote(checks(harness_self="fail")), ("tools",)),
                               (FakeRemote(checks(harness_self="fail"), complete=False), ("build",))):
            row, ran, _ = asked_gate(Planted(remote), groups, here=True)
            self.assertEqual((row["state"], row["passed"], ran), ("fail", False, 0), row)
            self.assertIn("failed on Icarus", row["detail"])
        # A fail filed for this tree stands when Icarus cannot be asked again.
        root = folder()
        file_proof(root / "proofs", tree_now(), tree_now(), checks(harness_self="fail"))
        row, ran, _ = asked_gate(Planted(FakeRemote(away="no route")), here=True, root=root)
        self.assertEqual((row["state"], ran), ("fail", 0), row)

    def test_planted_other_tree(self):
        for remote in (other_result(tree="0" * 40), other_result(commit="0" * 40)):
            row, ran, _ = asked_gate(Planted(remote), here=False)
            self.assertEqual((row["state"], ran), ("fail", 1), row)
            self.assertIn("another commit or tree", row["detail"])
        for name, said in ((tree_now(), "0" * 40), ("0" * 40, "0" * 40), ("0" * 40, tree_now())):
            root = folder()
            file_proof(root / "proofs", name, said, checks())
            row, ran, _ = asked_gate(Planted(FakeRemote(away="no route")), here=False, root=root)
            self.assertEqual((row["state"], ran), ("fail", 1), (name, said, row))

    def test_planted_missing_verdict(self):
        cases = [(FakeRemote(away="no route"), 2), (FakeRemote(breaks=True), 2), (FakeRemote(checks(harness_self="env")), 1),
                 (FakeRemote(checks(harness_self="flake")), 1), (FakeRemote(checks(harness_self="not-run")), 1),
                 (FakeRemote(complete=False), 1), (FakeRemote(checks(harness_self=None)), 2)]
        for remote, asks in cases:
            for here in (True, False):
                row, ran, planted = asked_gate(Planted(remote), here=here)
                self.assertEqual((row["state"], ran, len(planted.asked)), ("pass" if here else "fail", 1, asks), (vars(remote), row))
                self.assertIn("ran here", row["detail"])
                self.assertIn("no verdict from Icarus", row["detail"])

    def test_a_busy_icarus_is_waited_for(self):
        busy = FakeRemote(busy="a task runs")
        row, ran, remote = asked_gate(Planted(busy, busy, busy, FakeRemote()), ("build",), here=False)
        self.assertEqual((row["state"], ran, len(remote.asked)), ("pass", 0, 4), row)
        self.assertEqual(remote.asked[-1], ("harness/self",))
        now = [0.0]

        def clock():
            now[0] += 400.0
            return now[0]
        row, ran, remote = asked_gate(Planted(busy), here=False, clock=clock)
        self.assertEqual((row["state"], ran), ("fail", 1), row)
        self.assertIn("stayed busy", row["detail"])

    def test_a_task_that_runs_there_is_busy(self):
        def answer(command, **kwargs):
            return types.SimpleNamespace(returncode=0, stdout="running NebulaRun", stderr="")
        with self.assertRaises(icarus.Busy):
            icarus.Ssh(run=answer).run(".", "a" * 40, "t", ("harness/self",), folder(), print)

        def away(command, **kwargs):
            return types.SimpleNamespace(returncode=255, stdout="", stderr="ssh: connect to host icarus: timed out")
        with self.assertRaises(icarus.NotJudged) as said:
            icarus.Ssh(run=away).run(".", "a" * 40, "t", ("harness/self",), folder(), print)
        self.assertNotIsInstance(said.exception, icarus.Busy)

    def test_never_beside_a_measure(self):
        t = folder()
        lock = t / "measure.lock"
        lock.mkdir()
        (lock / "holder.txt").write_text("planted measure pid %d\n" % os.getpid(), encoding="utf-8")
        was = gate.SELF_MEASURE_WAIT_MINUTES
        gate.SELF_MEASURE_WAIT_MINUTES = 0.0
        try:
            row, ran, _ = asked_gate(Planted(FakeRemote(away="no route")), here=True, gate_lock=t / "gate.lock")
        finally:
            gate.SELF_MEASURE_WAIT_MINUTES = was
        self.assertEqual((row["state"], row["passed"], ran), ("env", False, 0), row)
        self.assertTrue(lock.exists(), "a lock this run did not take stays")


class TheFirstError(unittest.TestCase):
    """The line a failed step is named by: the same for the same fault whatever the run, a sanitizer's report before ctest's line."""

    def test_the_report_before_ctests_line(self):
        log = ("10/85 Test #10: galaxy_work_cpu_tests ..................Subprocess aborted***Exception:   0.01 sec\n"
               "=================\n"
               "==2341==ERROR: AddressSanitizer: heap-buffer-overflow on address 0x7a983c7e0020 at pc 0x57cdc9aa58b5\n")
        self.assertEqual(icarus_remote.first_error(log),
                         "ERROR: AddressSanitizer: heap-buffer-overflow on address 0x.. at pc 0x..")

    def test_a_ctest_line_without_its_numbers(self):
        for number, seconds in (("10", "0.01"), ("57", "2.50")):
            log = "%s/85 Test #%s: galaxy_x_tests ......***Failed   %s sec\n" % (number, number, seconds)
            self.assertEqual(icarus_remote.first_error(log), "galaxy_x_tests ......***Failed")

    def test_a_compiler_line(self):
        self.assertEqual(icarus_remote.first_error("ok\n/root/a.cpp:3:2: error: planted\n"), "/root/a.cpp:3:2: error: planted")


class TheLandingAsks(unittest.TestCase):
    """landing.Landing with a lane: the main gate's checker runs only after the lane let the tip pass."""

    def landing(self, remote):
        w = World()
        origin = w.t / "origin.git"
        subprocess.run([GIT, "clone", "-q", "--bare", str(w.tree), str(origin)], check=True)
        git(w.tree, "remote", "add", "origin", str(origin))
        git(w.tree, "fetch", "-q", "origin")
        git(w.tree, "checkout", "-q", "-b", "work")
        (w.tree / "native").mkdir()
        (w.tree / "native" / "x.cpp").write_text("int x;\n", encoding="utf-8")
        git(w.tree, "add", "-A")
        git(w.tree, "commit", "-qm", "step")
        calls = []

        class Checker:
            def run(self, tree, tip, names, groups_text, also=""):
                calls.append(tip)
                run = w.t / "gate-run"
                run.mkdir(exist_ok=True)
                return landing.Result("pass", [], [], run, moved=tip)
        runner = landing.Landing(landing.Queue(w.t / "queue.tsv"), Checker(), landing.Repo(GIT), source=w.tree, tree=w.t / "landing",
                                 store=landing.failures.Store(w.t / "failures.tsv"), runner=landing.FolderLock(w.t / "runner.lock"),
                                 say=w.said.append, precheck=w.lane(remote).precheck,
                                 table=scope.Table([("native/**", ("build", "unit"), 1)]))
        return w, runner, calls

    def test_a_fail_never_reaches_the_main_gate(self):
        w, runner, calls = self.landing(FakeRemote(checks(unit_windows="fail")))
        self.assertEqual(runner.land(["work"], "1"), landing.EXIT_FAIL, w.said)
        self.assertEqual(calls, [])
        self.assertIn("KIND fail icarus/unit/windows - :: planted fail", w.said)
        self.assertEqual(runner.queue.row("work")["state"], "failed")

    def test_a_pass_and_an_absence_reach_the_main_gate(self):
        for remote in (FakeRemote(), FakeRemote(away="no route")):
            w, runner, calls = self.landing(remote)
            self.assertEqual(runner.land(["work"], "1"), landing.EXIT_LANDED, w.said)
            self.assertEqual(len(calls), 1)
            self.assertEqual(remote.asked[0][1], git(w.t / "landing", "rev-parse", "%s^{tree}" % calls[0]))


# A step's landing as the last ones were (G6.3, G7.4): the importer, the game, the store's version and the plan's tables.
A_STEP = ("crates/nebula-import/src/cook/sound.rs", "docs/engine/CONSOLE-FREE.md", "docs/plan/ledger.tsv",
          "docs/plan/native/decisions.tsv", "native/tests/CMakeLists.txt", "native/tests/sound_lookup_tests.cpp",
          "runtime/include/galaxy/store_programs.txt", "runtime/include/galaxy/store_version.inc")
NO_SELF = tuple(s for s in icarus.ALL_STEPS if s != icarus.SELF_STEP)


def real_plan(*paths):
    return scope.plan_for(list(paths), scope.read_table())


class WhatTheSelfTestsSee(unittest.TestCase):
    def test_a_step_landing_does_not_wait(self):
        plan = real_plan(*A_STEP)
        self.assertIn("build", plan.groups)
        self.assertNotIn("tools", plan.groups)
        steps = icarus.steps_for(plan)
        self.assertNotIn(icarus.SELF_STEP, steps)
        self.assertEqual(steps, NO_SELF + tuple("seen/" + n for n in (
            "clock_domains_test", "gate_data_test", "harness_kind_test", "harness_store_test", "harness_wait_test", "plan_refs_test")))
        # A game source file: the events page's self-test reads the game's sources, so it runs, and nothing else of the set.
        steps = icarus.steps_for(real_plan(*A_STEP, "native/petari/src/Game/Sound/SoundBank.cpp"))
        self.assertIn("seen/events_page_test", steps)
        self.assertNotIn(icarus.SELF_STEP, steps)
        self.assertLessEqual(set(steps) - set(NO_SELF), {"seen/%s" % p.stem for p in gate.HARNESS_SELF})
        for path, script in (("native/CMakeLists.txt", "pgo_test"), ("native/include/nebula_mod_api.h", "events_page_test"),
                             ("platform/android/app/src/main/AndroidManifest.xml", "mod_support_package_test"),
                             ("native/host/host_main.cpp", "replays_software_test"), ("runtime/src/ui/launcher.cpp", "rules_doc_test"),
                             ("tests/pace/gate.json", "pace_test")):
            self.assertIn("seen/" + script, icarus.steps_for(real_plan(*A_STEP, path)), path)
        # Documents alone stay without a run there.
        self.assertEqual(icarus.steps_for(real_plan("docs/plan/ledger.tsv")), ())

    def test_planted_tool_change_takes_it(self):
        for extra in ("tools/gate/gate.py", "tools/plan/plan.py", "tools/gate/strictness.tsv", "tools/lumacore/luma_test.py",
                      "tools/gate/tests/icarus_test.py", "a-file-no-row-names.bin"):
            plan = real_plan(*A_STEP, extra)
            self.assertEqual(icarus.steps_for(plan), icarus.ALL_STEPS, extra)
            w = World()
            result = w.lane(FakeRemote(checks(harness_self="fail"))).precheck(w.tree, w.tip, plan, ["b"])
            self.assertEqual((result.verdict, result.lines), ("fail", ["KIND fail icarus/harness/self - :: planted fail"]), extra)
        self.assertEqual(icarus.steps_for(real_plan("tools/gate/gate.py")), (icarus.SELF_STEP,))
        self.assertEqual(icarus.steps_for(scope.Plan(["repo", "build"], False, [], {})), icarus.ALL_STEPS)

    def test_planted_seen_script_refuses(self):
        w = World()
        plan = real_plan("native/petari/src/Game/Sound/SoundBank.cpp")
        name = "seen/events_page_test"
        planted = checks()
        planted.update({s: {"state": "pass", "detail": "ok", "seconds": 1.0} for s in icarus.steps_for(plan) if s.startswith("seen/")})
        planted[name] = {"state": "fail", "detail": "the page is not the tool's output", "seconds": 1.0}
        remote = FakeRemote(planted)
        result = w.lane(remote).precheck(w.tree, w.tip, plan, ["b"])
        self.assertIn(name, remote.asked[0][2])
        self.assertEqual(result.failures, [("icarus/" + name, "fail", "the page is not the tool's output")])
        self.assertEqual(result.lines, ["KIND fail icarus/%s - :: the page is not the tool's output" % name])

    def test_a_part_is_no_proof(self):
        w = World()
        remote = FakeRemote()
        lane = w.lane(remote)
        self.assertIsNone(lane.precheck(w.tree, w.tip, real_plan(*A_STEP), ["b"]))
        proof = icarus.load_proof(w.root / "proofs", w.hash)
        self.assertNotIn(icarus.SELF_STEP, proof["checks"])
        self.assertIsNone(lane.verdict_of(w.hash))
        args = argparse.Namespace(move=True, icarus_proofs=str(w.root / "proofs"))
        self.assertIsNone(icarus.proved(args, False, w.hash, "harness/self"))
        # A repair that asks for the check by name gets it run there by itself.
        self.assertEqual(lane.self_verdict(w.tree, w.tip, w.hash, ["b"], sleep=lambda s: None)[0], icarus.PASS)
        self.assertEqual(remote.asked[-1][2], (icarus.SELF_STEP,))

    def test_every_row_names_what_is_there(self):
        scripts = {p.stem for p in gate.HARNESS_SELF}
        tracked = git(gate.TREE, "ls-files").splitlines()
        self.assertTrue(icarus.SELF_SEES)
        for pattern, names in icarus.SELF_SEES:
            self.assertTrue(any(scope.path_matches(path, pattern) for path in tracked), "%s matches no file" % pattern)
            self.assertTrue(names, pattern)
            self.assertEqual([n for n in names if n not in scripts], [], pattern)

    def test_the_remote_runs_the_named_script(self):
        w = World()
        run = icarus_remote.Run(argparse.Namespace(tree=str(w.tree), commit=w.tip, out=str(w.t / "out"), steps="seen/events_page_test"), w.hash)
        asked = []

        def scripts(log, paths, work, workers):
            asked.append([p.stem for p in paths])
            return False, "0 of 1 pass; not: events_page_test", False
        run.scripts = scripts
        state, detail = run.seen("seen/events_page_test", w.t / "out" / "log")
        self.assertEqual((state, asked), ("fail", [["events_page_test"], ["events_page_test"]]), detail)
        self.assertEqual(run.seen("seen/no_such_test", w.t / "out" / "log")[0], "env")
        self.assertEqual(len(asked), 2)


class TheTimingTest(unittest.TestCase):
    """The processor-time test (galaxy_work_cpu_tests, mend M-037): the remote run of icarus_remote.py with stand-in programs."""

    def remote(self, answers=None):
        """icarus_remote.main on a repository of its own, every step asked; each program is a stand-in that notes which ran beside
        it. `answers(what)` gives (exit code, log text) for one run, None for a pass. Returns (result, runs)."""
        w = World()
        runs, active, lock = [], [], threading.Lock()

        def run(command, log, timeout=None, **kwargs):
            said = [str(c) for c in command]
            if said[0] == "wsl.exe":
                what = said[-1].split("tools/gate/icarus_linux.sh ")[1]
            else:
                what = "windows " + pathlib.Path(said[said.index("-File") + 1]).stem
            with lock:
                row = {"what": what, "beside": set(active)}
                for other in runs:
                    if other["what"] in active:
                        other["beside"].add(what)
                active.append(what)
                runs.append(row)
            time.sleep(0.15)
            code, text = (answers(what) if answers else None) or (0, "100% tests passed, 0 tests failed out of 1\n" if what != "windows ctest" else gate.ctest_said(gate.tests_of(
                "unit/game" if pathlib.Path(said[said.index("-Dir") + 1]).name == "game" else "unit/windows")))
            pathlib.Path(log).write_text(text, encoding="utf-8")
            with lock:
                active.remove(what)
            return code

        def self_tests(this, log):
            runs.append({"what": "self", "beside": set(active)})
            return "pass", "1 of 1 pass"
        real, real_self, env = gate.run, icarus_remote.Run.self_tests, dict(os.environ)
        gate.run, icarus_remote.Run.self_tests = run, self_tests
        out = w.t / "out"
        try:
            icarus_remote.main(["--tree", str(w.tree), "--commit", w.tip, "--steps", ",".join(icarus.ALL_STEPS), "--out", str(out)])
        finally:
            gate.run, icarus_remote.Run.self_tests = real, real_self
            os.environ.clear()
            os.environ.update(env)
        return json.loads((out / "result.json").read_text(encoding="utf-8")), runs

    def test_the_timing_test_runs_alone(self):
        result, runs = self.remote()
        # The script's runs that play the processor-time test: a whole set, or the timing run.
        with_it = [r for r in runs if r["what"].startswith("timing ") or r["what"] in ("plain", "asan", "thread")]
        self.assertTrue(with_it, runs)
        for r in with_it:
            self.assertEqual(r["beside"], set(), runs)
        order = [r["what"] for r in runs]
        self.assertEqual(sorted(x for x in order if x.endswith(" apart")), ["asan apart", "plain apart", "thread apart"], order)
        self.assertEqual(order[-2:], ["timing plain asan thread", "self"], order)
        self.assertEqual((result["complete"], result["checks"]["linux/timing"]["state"]), (True, "pass"), result)

    def test_a_failing_timing_test_refuses(self):
        log = ("STEP timing-ctest\n1/1 Test #10: galaxy_work_cpu_tests ..................***Failed    0.50 sec\n"
               "FAILED plain-timing-ctest\n")
        result, _ = self.remote(lambda what: (1, log) if what.startswith("timing ") else None)
        row = result["checks"]["linux/timing"]
        self.assertEqual((row["state"], row["detail"]),
                         ("fail", "plain-timing-ctest: galaxy_work_cpu_tests ..................***Failed"))
        self.assertEqual(result["checks"]["linux/plain"]["state"], "pass")
        w = World()
        planted = dict(checks(), **{"linux/timing": row})
        said = w.lane(FakeRemote(planted)).precheck(w.tree, w.tip, w.plan("build"), ["b"])
        self.assertEqual((said.verdict, said.lines), ("fail", ["KIND fail icarus/linux/timing - :: " + row["detail"]]))
        store = failures.Store(w.t / "failures.tsv")
        old = ("icarus/linux/plain", "FAIL", "plain-unit-ctest: galaxy_work_cpu_tests ..................***Failed")
        for _ in range(2):
            store.record("native/X", [old])
        outcome = store.record("native/X", [("icarus/linux/timing", "FAIL", row["detail"])])
        self.assertEqual((outcome.count, outcome.stop), (1, False))

    def test_a_set_that_did_not_pass(self):
        broken = (1, "/root/a.cpp:3:2: error: planted\nFAILED asan-unit-build\n")
        result, runs = self.remote(lambda what: broken if what.startswith("asan") else None)
        self.assertIn("timing plain thread", [r["what"] for r in runs])
        self.assertEqual(result["checks"]["linux/timing"]["state"], "not-run", result)
        failed = (1, "x ***Failed\nFAILED thread-timing-ctest\n")
        result, _ = self.remote(lambda what: broken if what.startswith("asan") else failed if what.startswith("timing ") else None)
        self.assertEqual(result["checks"]["linux/timing"]["state"], "fail", result)
        result, runs = self.remote(lambda what: broken if what.endswith(" apart") else None)
        self.assertEqual([r["what"] for r in runs if r["what"].startswith("timing ")], [])
        self.assertEqual(result["checks"]["linux/timing"]["state"], "not-run", result)
        result, _ = self.remote(lambda what: (2, "the toolchain is not there\n") if what.startswith("timing ") else None)
        self.assertEqual(result["checks"]["linux/timing"]["state"], "env", result)

    def script(self, *args, fail=""):
        """tools/gate/icarus_linux.sh with its fixed folders replaced by temporary ones and stand-ins for cmake and ctest.
        `fail`: ctest exits 8 where its arguments hold this. Returns (exit code, output, the programs' calls)."""
        t = folder()
        tools = t / "tools"
        (tools / "llvm" / "bin").mkdir(parents=True)
        calls = t / "calls.txt"
        stand_ins = {"cmake": "", "ninja": "", "llvm/bin/clang": "",
                     "ctest": 'case " $* " in *"$FAIL_ON"*) exit 8 ;; esac\n'}
        for name, body in stand_ins.items():
            text = '#!/bin/sh\necho "%s asan=${ASAN_OPTIONS:+set} $*" >> "%s"\n%s' % (name, calls.as_posix(), body)
            (tools / name).write_text(text, encoding="utf-8", newline="\n")
            (tools / name).chmod(0o755)
        (t / "clone" / "tools" / "gate").mkdir(parents=True)
        text = (HERE.parent / "icarus_linux.sh").read_text(encoding="utf-8")
        here = "\"$(cd '%s' && pwd)\"" % tools.as_posix()
        for start, line in (("export NEBULA_LLVM=", "export NEBULA_LLVM=%s/llvm" % here),
                            ("export PATH=", "export PATH=%s:/usr/bin:/bin" % here),
                            ("work=/root/build", "work='%s'" % (t / "build").as_posix())):
            text, n = re.subn("(?m)^%s.*$" % re.escape(start), lambda m: line, text)
            self.assertEqual(n, 1, start)
        copy = t / "clone" / "tools" / "gate" / "icarus_linux.sh"
        copy.write_text(text, encoding="utf-8", newline="\n")
        bash = str(pathlib.Path(GIT).parent.parent / "bin" / "bash.exe") if os.name == "nt" else "bash"
        env = {k: v for k, v in os.environ.items() if k not in ("ASAN_OPTIONS", "BASH_ENV")}
        r = subprocess.run([bash, copy.as_posix(), *args], capture_output=True, text=True,
                           env=dict(env, FAIL_ON=fail or "no such text"))
        said = calls.read_text(encoding="utf-8").splitlines() if calls.is_file() else []
        return r.returncode, r.stdout + r.stderr, said

    def test_the_script(self):
        # The two tests that judge a thread's processor time; the pattern names them and no other test.
        only = "^galaxy_(perf_hint|work_cpu)_tests$"
        registered = re.findall(r"galaxy_test\((\S+) ", (HERE.parents[2] / "cmake" / "unit_tests.cmake").read_text(encoding="utf-8"))
        self.assertEqual(sorted(n for n in registered if re.search(only, n)), ["galaxy_perf_hint_tests", "galaxy_work_cpu_tests"])
        code, out, calls = self.script("plain")
        self.assertEqual((code, [c for c in calls if only in c]), (0, []), out)
        for set_name in ("plain", "asan", "thread"):
            code, out, calls = self.script(set_name, "apart")
            ctests = [c for c in calls if c.startswith("ctest ")]
            self.assertEqual((code, len(ctests)), (0, 2), out)
            self.assertIn("%s-unit" % set_name, ctests[0])
            self.assertIn("-E %s" % only, ctests[0])
            self.assertNotIn(only, ctests[1])
        code, out, calls = self.script("timing", "plain", "asan", "thread")
        self.assertEqual((code, [c.split()[0] for c in calls]), (0, ["ctest"] * 3), out)
        for call, set_name, sanitized in zip(calls, ("plain", "asan", "thread"), ("", "set", "set")):
            self.assertIn("%s-unit" % set_name, call)
            for part in ("-R %s " % only, "--no-tests=error ", "asan=%s " % sanitized):
                self.assertIn(part, call + " ")
        code, out, calls = self.script("timing", "plain", "asan", "thread", fail="asan-unit")
        self.assertEqual((code, len(calls)), (1, 2), out)
        self.assertIn("FAILED asan-timing-ctest", out)
        for wrong in (("timing",), ("timing", "plain", "other"), ("plain", "other"), ("other",)):
            self.assertEqual(self.script(*wrong)[0], 2, wrong)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--work")
    given, rest = parser.parse_known_args()
    if given.work:
        WORK = given.work
        pathlib.Path(WORK).mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0], *rest], verbosity=2)
