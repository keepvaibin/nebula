"""plan_ahead_land_test.py: `plan.py ahead`'s step written while a landing plays (package B16), from the landing's side: what a
landing that ends, `start`, a given-up step and a repair's landing do with it. plan_ahead_test.py holds `ahead`, `next`, `status`
and the whole loop; the two were one file, whose 42 cases (each a dozen git commands and more) ran past the gate's 900 s for one
self-test under the final level's load (12-07: 39 of 42 done at 900 s; 151 s alone).

The commands run in plan_fixture's temporary git tree with the gate replaced by plan_ahead_test's fake: no game, no build, no network,
nothing of D:/NebulaWork/plan. "N" is the item being landed, "M" the step written ahead of it.

    python -X utf8 -I tools/gate/tests/plan_ahead_land_test.py
"""
import sys
import unittest
from unittest import mock

import pathlib

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(TREE / "tools" / "plan"))
import live as lv  # noqa: E402
import plan  # noqa: E402
from plan_ahead_test import FIRST_PLAN, AheadBase, not_judged_verdict, test_arguments  # noqa: E402
from plan_fixture import git_run, ready_a1, setup_module, teardown_module  # noqa: E402
from plan_rerun_test import failed_verdict, passed_verdict  # noqa: E402


def setUpModule():
    setup_module()


def tearDownModule():
    teardown_module()


# ---- what a landing that ends does while the folder is on the step written ahead ----------------------------------------------

class LandFromAheadTest(AheadBase):
    def stale_ahead(self):
        """M was written on the first tip; N was mended and landed again (a second state commit that names a newer code commit), and
        `ahead` was not called since: the folder is on M, whose steps.tsv holds the older code commit. The landing of the new tip plays.
        -> (the new tip, the new code commit)"""
        self.ahead_made()
        self.t.git("checkout", "-q", "native/A.1", cwd=self.folder)
        fix = self.t.commit("A.1", "fix: the repair", {"n.txt": "n\n"})
        self.results = [failed_verdict()]
        with mock.patch.object(plan, "state_commit_after", lambda *args: None):     # the landing is cut off: its state commit stays
            self.land()
        new = self.rev("HEAD")
        fix = self.t.git("rev-parse", "--short=9", "HEAD~1", cwd=self.folder)     # the fix commit as the landing put it on the branch (E1)
        self.assertEqual(self.entry()["handed"], new, "a landing given from the step's branch is the tip the entry remembers")
        self.t.git("checkout", "-q", "native/A.2", cwd=self.folder)
        self.calls.clear()
        self.plant(new)
        return new, fix

    def test_a_cut_land_joined_from_the_ahead_branch_ends_with_the_verdict_and_leaves_the_working_tree_as_it_was(self):
        new, fix = self.stale_ahead()
        self.dirty()
        before = self.status()
        steps_before = (self.folder / "docs/plan/native/steps.tsv").read_bytes()
        self.results = [passed_verdict()]
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 0, text)
        self.assertIn("joined the landing of A.1, in the queue since", text)
        self.assertIn("LANDED A.1 as %s" % fix, text, "the code commit the handed tip names")
        self.assertEqual(self.calls[0]["kw"], {"push": False})
        self.assertEqual(self.status(), before, "git status is what it was")
        self.assertEqual((self.folder / "docs/plan/native/steps.tsv").read_bytes(), steps_before, "no file of the tree was written")
        self.assertEqual(self.on(), "native/A.2")
        self.assertNotIn("NOTE:", text, "the commits of M are not 'later commits of the branch'")
        self.assertEqual([r["step"] for r in lv.read_landings(self.t.live)], ["A.1"], "the live folder has the rest")

    def test_the_same_join_on_a_failure_changes_nothing_either(self):
        new, fix = self.stale_ahead()
        self.dirty()
        before = self.status()
        self.results = [failed_verdict()]
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 1, text)
        self.assertIn("NOT LANDED: A.1.", text)
        self.assertEqual(self.status(), before)
        self.assertEqual(self.on(), "native/A.2")
        self.assertEqual(self.rev("refs/heads/native/A.1"), self.rev(new + "^"), "the failed landing's state commit is off native/A.1; nothing else moved")

    def test_a_landing_that_passed_while_the_folder_went_to_the_ahead_branch_ends_there_and_leaves_the_tree_as_it_was(self):
        """The command that handed the landing over is not cut: `ahead` switches the folder while it waits, and it ends there."""
        ready_a1(self.t)
        self.results = [passed_verdict()]
        before = []

        def while_it_plays():
            self.nested(["ahead"], 0)
            self.m_commit()
            self.dirty()
            before.append(self.status())

        self.hooks = [while_it_plays]
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 0, text)
        self.assertEqual(self.on(), "native/A.2")
        self.assertEqual(self.status(), before[0])
        self.assertEqual(self.calls[0]["head"], "native/A.1", "it was handed over from the step's own branch")

    def test_a_landing_not_judged_is_given_again_from_the_ahead_branch_when_nothing_is_new(self):
        ready_a1(self.t)
        self.results = [not_judged_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.m_commit())]
        self.assertEqual(self.land()[0], 4)
        tip = self.rev("refs/heads/native/A.1")
        self.assertEqual(self.on(), "native/A.2")
        self.dirty()
        before = self.status()
        self.calls.clear()
        self.results = [passed_verdict()]
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 0, text)
        self.assertEqual(len(self.calls), 1, "a new landing of the same tip")
        self.assertEqual((self.calls[0]["branch"], self.calls[0]["branch_tip"], self.calls[0]["record"]["tip"], self.calls[0]["kw"]),
                         ("native/A.1", tip, tip, {}))
        self.assertEqual(self.calls[0]["head"], "native/A.2", "handed over from the ahead branch, uncommitted changes and all")
        self.assertIn("landing A.1 again from native/A.2: its tip %s is the one the last landing was given; nothing is committed and "
                      "the folder stays on native/A.2." % tip[:9], text.splitlines())
        self.assertEqual(self.rev("refs/heads/native/A.1"), tip, "nothing was committed")
        self.assertEqual(self.status(), before)

    def test_a_new_commit_on_the_step_needs_the_folder_on_the_step_and_the_refusal_names_both_branches(self):
        ready_a1(self.t)
        self.results = [not_judged_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.m_commit())]
        self.land()
        self.commit_n({}, "fix: a new commit")
        self.calls.clear()
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 1)
        self.assertIn("commit your work on native/A.2, then git checkout native/A.1", text)
        self.assertIn("native/A.1", text)
        self.assertEqual(self.calls, [], "the gate was not asked")
        self.assertEqual(self.on(), "native/A.2")

    def test_a_state_commit_that_no_landing_was_given_is_not_handed_over_from_the_ahead_branch(self):
        """The tool made its commit on the step's branch and was cut before the gate had it: the tip looks like the tool's own commit,
        but it is not the one the last landing held."""
        ready_a1(self.t)
        self.results = [not_judged_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.m_commit())]
        self.land()
        handed = self.entry()["handed"]
        self.t.git("checkout", "-q", "native/A.1", cwd=self.folder)
        plan.set_state(self.folder, "A.1", "landed", "deadbeef0", track=False)
        self.t.git("add", "docs/plan/native/steps.tsv", cwd=self.folder)
        self.t.git("commit", "-q", "-m", "Plan: step A.1 landed", cwd=self.folder)
        self.assertTrue(plan.is_state_commit(self.folder, self.rev("HEAD"), "A.1"))
        self.assertNotEqual(self.rev("HEAD"), handed)
        self.t.git("checkout", "-q", "native/A.2", cwd=self.folder)
        self.calls.clear()
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 1)
        self.assertIn("commit your work on native/A.2, then git checkout native/A.1", text)
        self.assertEqual(self.calls, [])

    def test_the_state_commit_still_to_be_made_needs_the_step_branch_too(self):
        """Not judged before the tool's own commit existed: the tip is the step's code, so the landing must make its commit there."""
        ready_a1(self.t)
        self.t.git("checkout", "-q", "-b", "native/A.2", cwd=self.folder)
        lv.write_ahead(self.t.live, 1, "A.2", "A.1", self.rev("HEAD"), self.rev("HEAD"))
        code, text = self.in_folder(["land", "A.1"])
        self.assertEqual(code, 1)
        self.assertIn("commit your work on native/A.2, then git checkout native/A.1", text)
        self.assertEqual(self.calls, [])

    def test_land_M_before_it_is_started_is_refused(self):
        tip = self.failed_landing()
        self.plant(tip)
        self.t.run(["ahead"], expect=0)
        code, text = self.t.run(["land", "A.2"])
        self.assertEqual(code, 1)
        self.assertEqual(text.strip(), "step A.2 is prepared ahead, not started: plan.py start A.2")
        self.assertEqual(self.calls, [])


# ---- start M, blocked N ----------------------------------------------------------------------------------------------------

class StartPreparedTest(AheadBase):
    def passed_with_m(self, replay=None):
        """N lands and passes; M was written ahead (one commit). `replay`: None main is N's tip; else {file: text}, an unrelated commit
        on main and N put on it again under other ids."""
        ready_a1(self.t)
        if replay is None:
            gate = self.pass_moving_main()
        else:
            gate = lambda: self.main_replay("native/A.1", replay)
        self.results = [passed_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.m_commit(), gate())]
        self.assertEqual(self.land()[0], 0)
        self.assertEqual(self.on(), "native/A.2")

    def test_start_M_with_uncommitted_changes_works_when_main_is_N_s_tip_and_nothing_moves(self):
        self.passed_with_m()
        m_tip = self.rev("refs/heads/native/A.2")
        self.dirty()
        before = self.status()
        code, text = self.t.run(["start", "A.2"])
        self.assertEqual(code, 0, text)
        self.assertIn("started A.2: branch native/A.2 in", text)
        self.assertIn("prepared ahead: 1 commits of A.2 are on top of main", text.splitlines())
        self.assertEqual(self.rev("refs/heads/native/A.2"), m_tip, "no rebase")
        self.assertEqual(self.status(), before)
        self.assertEqual(lv.read_state(self.t.live)["A.2"]["state"], "started")
        self.assertIsNone(self.entry(), "the entry is removed")
        self.assertTrue(plan.branch_exists(self.folder, "refs/heads/native/A.1"), "no branch is deleted")
        self.assertIn("=== YOUR COMMANDS", text)

    def test_start_M_moves_exactly_the_commits_of_M_when_main_has_N_under_other_ids(self):
        self.passed_with_m({"other.txt": "unrelated\n"})
        self.t.git("fetch", "-q", "origin", cwd=self.folder)
        self.assertFalse(self.is_ancestor("origin/main", "native/A.2"))
        n_code = self.rev("native/A.2~1")
        code, text = self.t.run(["start", "A.2"])
        self.assertEqual(code, 0, text)
        self.assertIn("prepared ahead: 1 commits of A.2 are on top of main", text.splitlines())
        self.assertTrue(self.is_ancestor("origin/main", "native/A.2"))
        self.assertEqual(self.subjects("origin/main..native/A.2"), ["A.2: its work"])
        subjects = self.subjects("native/A.2")
        self.assertEqual(subjects.count("A.1: the code"), 1, "none of N twice")
        self.assertEqual(subjects.count("Plan: step A.1 landed"), 1)
        for name, text_of in (("runtime/src/render/m.txt", "m\n"), ("other.txt", "unrelated\n"), ("runtime/src/render/a.cpp", "a\nb\nc\nd\n")):
            self.assertEqual(self.t.git("show", "native/A.2:" + name, cwd=self.folder).replace("\r", ""), text_of.strip("\n"), name)
        self.assertNotEqual(self.rev("native/A.2~1"), n_code)
        self.assertEqual(self.status(), "")
        self.assertIsNone(self.entry())

    def test_a_move_that_has_to_happen_needs_a_clean_folder_and_a_conflict_is_aborted(self):
        self.passed_with_m({"runtime/src/render/m.txt": "main wrote this first\n"})
        m_tip = self.rev("refs/heads/native/A.2")
        base = self.entry()["base"]
        self.dirty()
        code, text = self.t.run(["start", "A.2"])
        self.assertEqual(code, 1)
        self.assertIn("has uncommitted changes, and the commits of native/A.2 have to be moved onto origin/main: commit them first "
                      "(git add, git commit), then run start again.", text)
        self.t.git("stash", "-u", cwd=self.folder)
        code, text = self.t.run(["start", "A.2"])
        self.assertEqual(code, 1, text)
        self.assertIn("plan.py: the commits of native/A.2 do not apply on top of origin/main", text)
        self.assertIn("The branch is as it was. Move it by hand: git rebase --onto origin/main %s native/A.2 (resolve, git rebase "
                      "--continue), then run start again." % base, text)
        self.assertFalse(self.rebase_going())
        self.assertEqual(self.rev("refs/heads/native/A.2"), m_tip)
        self.assertEqual(self.status(), "")
        self.assertNotIn("A.2", lv.read_state(self.t.live), "not started")
        self.assertEqual(self.entry()["step"], "A.2", "the entry stays")

    def test_start_of_a_repair_that_came_first_keeps_the_ahead_branch_and_start_M_moves_it_onto_main_later(self):
        self.passed_with_m()
        m_tip = self.rev("refs/heads/native/A.2")
        lv.add_repair(self.t.live, "nightly", "fail", "tour/d3d11", renderer="d3d11", evidence="x", note="stop 25 differs")
        code, text = self.t.run(["start", "R-001"])
        self.assertEqual(code, 0, text)
        self.assertEqual(self.on(), "native/repair-001")
        self.assertEqual(self.rev("refs/heads/native/A.2"), m_tip, "the ahead branch is kept")
        self.assertEqual(self.entry()["step"], "A.2")
        self.t.commit("A.1", "R-001: the repair", {"runtime/src/render/r.txt": "r\n"})
        self.results = [passed_verdict()]
        self.hooks = [self.pass_moving_main("native/repair-001")]
        self.assertEqual(self.t.run(["land", "R-001"])[0], 0)
        code, text = self.t.run(["start", "A.2"])
        self.assertEqual(code, 0, text)
        self.assertTrue(self.is_ancestor("origin/main", "native/A.2"))
        self.assertEqual(self.subjects("origin/main..native/A.2"), ["A.2: its work"])
        self.assertIn("prepared ahead: 1 commits of A.2 are on top of main", text.splitlines())

class StartOtherTest(AheadBase):
    ROWS = (("A.1", "A", "", "open"), ("A.2", "A", "", "open"), ("C.1", "C", "", "open"))

    def passed_with_m(self):
        ready_a1(self.t)
        self.results = [passed_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.m_commit(), self.pass_moving_main()())]
        self.assertEqual(self.land()[0], 0)

    def test_start_of_anything_else_works_as_today_when_the_folder_is_clean_and_the_entry_stays(self):
        self.passed_with_m()
        self.dirty()
        code, text = self.t.run(["start", "C.1"])
        self.assertEqual(code, 1)
        self.assertIn("has uncommitted changes. Commit them (or throw away what you do not want), then run start again.", text)
        self.t.git("stash", "-u", cwd=self.folder)
        code, text = self.t.run(["start", "C.1"])
        self.assertEqual(code, 0, text)
        self.assertEqual(self.on(), "native/C.1")
        self.assertEqual(self.entry()["step"], "A.2")
        self.assertTrue(plan.branch_exists(self.folder, "refs/heads/native/A.2"))


class GivenUpTest(AheadBase):
    ROWS = FIRST_PLAN

    def test_blocked_N_from_the_ahead_branch_works_clean_and_is_refused_with_changes_and_start_M_does_without_N(self):
        tip = self.failed_landing()
        self.plant(tip)
        self.t.run(["ahead"], expect=0)
        self.assertEqual(self.entry()["step"], "C.1", "C.1 does not need A.1")
        self.m_commit()
        self.unplant()
        self.dirty()
        code, text = self.t.run(["blocked", "A.1", "the replay differs"])
        self.assertEqual(code, 1)
        self.assertIn("Commit your work on native/C.1 first (git add, git commit), then run blocked again.", text)
        self.assertNotIn("A.1", [k for k, v in lv.read_state(self.t.live).items() if v["state"] == "blocked"])
        self.t.git("stash", "-u", cwd=self.folder)
        code, text = self.t.run(["blocked", "A.1", "the replay differs"])
        self.assertEqual(code, 0, text)
        self.assertEqual(lv.read_state(self.t.live)["A.1"]["state"], "blocked")
        self.assertNotEqual(self.t.git("ls-remote", "--heads", "origin", "native/A.1"), "", "N's branch went to origin")
        self.assertEqual(self.entry()["step"], "C.1", "the entry stays")
        self.assertTrue(plan.branch_exists(self.folder, "refs/heads/native/C.1"))
        self.assertEqual(self.on(), "native/C.1")
        self.assertIn("NEXT: C.1", self.t.run(["next"], expect=0)[1].splitlines()[0])
        code, text = self.t.run(["start", "C.1"])
        self.assertEqual(code, 0, text)
        self.assertEqual(self.subjects("origin/main..native/C.1"), ["A.2: its work"], "M's commits only: none of N's")
        self.assertEqual(self.t.git("show", "native/C.1:runtime/src/render/a.cpp", cwd=self.folder).replace("\r", ""), "a\nb\nc")
        self.assertIn("prepared ahead: 1 commits of C.1 are on top of main", text.splitlines())

    def test_start_M_still_moves_when_main_is_in_the_branch_and_so_is_the_commit_of_a_given_up_N(self):
        """M-047, the case that must still move: M holds main and the commit it was written on, which main does not have."""
        tip = self.failed_landing()
        self.plant(tip)
        self.t.run(["ahead"], expect=0)
        self.m_commit()
        self.unplant()
        self.t.run(["blocked", "A.1", "the replay differs"], expect=0)
        base = self.entry()["base"]
        self.t.git("fetch", "-q", "origin", cwd=self.folder)
        self.assertTrue(self.is_ancestor("origin/main", "refs/heads/native/C.1"))
        self.assertTrue(self.is_ancestor(base, "refs/heads/native/C.1"))
        self.assertFalse(self.is_ancestor(base, "origin/main"))
        before = self.rev("refs/heads/native/C.1")
        self.t.run(["start", "C.1"], expect=0)
        self.assertNotEqual(self.rev("refs/heads/native/C.1"), before, "M's commits were moved")
        self.assertFalse(self.is_ancestor(base, "refs/heads/native/C.1"), "none of N is in M")
        self.assertEqual(self.subjects("origin/main..native/C.1"), ["A.2: its work"])

    def test_a_blocked_N_is_taken_up_again_once_main_holds_the_mend_and_M_follows_it(self):
        """T11-B (step S0.1.3): the commands of AGENT.md section 13, last part: start N, git rebase origin/main, land N, ahead."""
        tip = self.failed_landing()
        self.plant(tip)
        self.t.run(["ahead"], expect=0)
        self.m_commit(message="C.1: its work")
        self.unplant()
        self.t.run(["blocked", "A.1", "tool: the census refused it"], expect=0)
        clone = self.t.dir / "mend"                                   # the mend lands on main: a commit that is not the step's
        git_run("clone", "-q", str(self.t.origin), str(clone))
        (clone / "mend.txt").write_text("the mend" + chr(10), encoding="utf-8")
        git_run("add", "-A", cwd=str(clone))
        git_run("commit", "-q", "-m", "the mend", cwd=str(clone))
        git_run("push", "-q", "origin", "HEAD:main", cwd=str(clone))
        code, text = self.t.run(["start", "A.1"])
        self.assertEqual(code, 0, text)
        self.assertEqual(lv.read_state(self.t.live)["A.1"]["state"], "started")
        self.assertEqual(self.on(), "native/A.1")
        self.assertEqual(self.entry()["step"], "C.1", "the step written ahead keeps its entry")
        self.t.git("fetch", "origin", cwd=self.folder)
        self.t.git("rebase", "origin/main", cwd=self.folder)
        self.assertTrue(self.is_ancestor("origin/main", "HEAD"), "the step stands on the mend")
        new = self.rev("HEAD")
        self.assertNotEqual(new, tip)
        self.results = [passed_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.pass_moving_main()())]
        code, text = self.land()
        self.assertEqual(code, 0, text)
        self.assertTrue(self.is_ancestor(new, "native/C.1"), "M's commits were moved onto N's new tip by ahead")
        self.assertEqual(self.subjects("%s..native/C.1" % new), ["C.1: its work"])

    def test_a_kept_N_whose_branch_was_rebased_gets_M_moved_onto_its_new_tip_by_ahead(self):
        old = self.failed_landing()
        self.plant(old)
        self.t.run(["ahead"], expect=0)
        self.m_commit(message="C.1: its work")
        self.unplant()
        lv.add_repair(self.t.live, "github", "fail", "github/windows", evidence="x", note="a job is red")
        code, text = self.t.run(["start", "R-001"])
        self.assertEqual(code, 0, text)
        self.assertIn("kept A.1 on its branch native/A.1", text)
        self.assertEqual(self.entry()["step"], "C.1", "the entry stays")
        self.t.commit("A.1", "R-001: the repair", {"runtime/src/render/r.txt": "r\n"})
        self.results = [passed_verdict()]
        self.hooks = [self.pass_moving_main("native/repair-001")]
        self.assertEqual(self.t.run(["land", "R-001"])[0], 0)
        code, text = self.t.run(["start", "A.1"])
        self.assertEqual(code, 0, text)
        self.assertNotEqual(self.rev("refs/heads/native/A.1"), old, "N was put on the new main")
        self.assertFalse(self.is_ancestor(old, "native/A.1"))
        self.results = [failed_verdict()]
        self.hooks = [lambda: self.nested(["ahead"], 0)]
        self.assertEqual(self.land()[0], 1)
        new = self.rev("refs/heads/native/A.1")
        self.assertEqual(self.on(), "native/C.1")
        self.assertTrue(self.is_ancestor(new, "native/C.1"), "M stands on N's new tip")
        self.assertFalse(self.is_ancestor(old, "native/C.1"), "and not on the old one")
        self.assertEqual(self.subjects("%s..native/C.1" % new), ["C.1: its work"])
        self.assertEqual(self.subjects("native/C.1").count("A.1: the code"), 1)
        self.assertEqual(self.entry()["base"], new)


# ---- a repair is the item in the gate's hands --------------------------------------------------------------------------------

class RepairLandingTest(AheadBase):
    def test_ahead_during_the_landing_of_a_repair_moves_the_commits_of_M_written_before_onto_the_repairs_tip(self):
        ready_a1(self.t)
        self.results = [passed_verdict()]
        self.hooks = [lambda: (self.nested(["ahead"], 0), self.m_commit(), self.pass_moving_main()())]
        self.assertEqual(self.land()[0], 0)
        self.t.git("checkout", "-q", "native/A.2", cwd=self.folder)
        lv.add_repair(self.t.live, "nightly", "fail", "tour/d3d11", renderer="d3d11", evidence="x", note="stop 25 differs")
        self.t.run(["start", "R-001"], expect=0)
        self.t.commit("A.1", "R-001: the repair", {"runtime/src/render/r.txt": "r\n"})
        seen = []

        def play():
            seen.append(self.nested(["ahead"], 0)[1])

        self.results = [failed_verdict()]
        self.hooks = [play]
        self.assertEqual(self.t.run(["land", "R-001"])[0], 1)
        r_tip = self.rev("refs/heads/native/repair-001")
        self.assertEqual(seen[0].splitlines()[:2], ["AHEAD: A.2  Second step", "on %s, the landing of R-001" % r_tip[:9]])
        self.assertTrue(self.is_ancestor(r_tip, "native/A.2"))
        self.assertEqual(self.subjects("%s..native/A.2" % r_tip), ["A.2: its work"])
        e = self.entry()
        self.assertEqual((e["step"], e["after"], e["base"]), ("A.2", "R-001", r_tip))

    def test_ahead_during_a_repair_landing_while_a_step_is_kept_says_that_step_comes_first(self):
        tip = self.failed_landing()
        lv.add_repair(self.t.live, "github", "fail", "github/windows", evidence="x", note="a job is red")
        self.t.run(["start", "R-001"], expect=0)
        self.t.commit("A.1", "R-001: the repair", {"runtime/src/render/r.txt": "r\n"})
        self.results = [failed_verdict()]
        seen = []
        self.hooks = [lambda: seen.append(self.nested(["ahead"]))]
        self.t.run(["land", "R-001"])
        code, text = seen[0]
        self.assertEqual(code, 1)
        self.assertEqual(text.strip(), "nothing can be prepared ahead: step A.1 is kept on its branch and comes first after the repair")
        self.assertFalse(plan.branch_exists(self.folder, "refs/heads/native/A.2"))

    def test_ahead_during_a_repair_landing_with_no_entry_makes_the_branch_of_the_step_that_comes_after_it(self):
        lv.add_repair(self.t.live, "nightly", "fail", "tour/d3d11", renderer="d3d11", evidence="x", note="stop 25 differs")
        self.t.run(["blocked", "A.1", "first"], expect=0)
        self.t.run(["start", "R-001"], expect=0)
        self.t.commit("A.1", "R-001: the repair", {"runtime/src/render/r.txt": "r\n"})
        self.results = [failed_verdict()]
        seen = []
        self.hooks = [lambda: seen.append(self.nested(["ahead"]))]
        self.t.run(["land", "R-001"])
        code, text = seen[0]
        r_tip = self.rev("refs/heads/native/repair-001")
        self.assertEqual(code, 0, text)
        self.assertEqual(text.splitlines()[:2], ["AHEAD: C.1  Free step", "on %s, the landing of R-001" % r_tip[:9]])
        self.assertEqual(self.rev("refs/heads/native/C.1"), r_tip)

if __name__ == "__main__":
    result = unittest.main(argv=test_arguments(sys.argv), exit=False, verbosity=1).result
    print("plan_ahead_land_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
