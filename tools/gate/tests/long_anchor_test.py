"""long_anchor_test.py: speed/anchor in the long run (the planner's order of 11-30), with fakes.

python -X utf8 -I tools/gate/tests/long_anchor_test.py

The world is gate_line_test's (a fake measure.py, kept builds in a scratch folder); the locks and the landing queue are scratch ones.
- The long run plays it first, before the tablet's pieces and every other part.
- One piece for each renderer, each under the gate lock for itself, a landing in the queue first; one check, `speed/anchor`.
- The pair of each piece is the landing's anchor pair for that renderer, started at normal priority although the long run is below it.
- The check is the worst of the three: worse, else tool, else owed, else pass; every renderer is measured whatever the others said.
- A run that did not ask for it plays none.
Exit 0 when every case holds.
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
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / "plan"))
import gate  # noqa: E402
import gate_line_test as line  # noqa: E402
import live as lv  # noqa: E402
import long_results  # noqa: E402

QUEUE_HEAD = "time\tbranch\tagent\tstate\tcommit\trun folder\tnote\talso\n"
RENDERERS = ("d3d12", "d3d12-rt", "d3d11", "vulkan")


class Nightly(unittest.TestCase):
    def play(self, plan=None, setup=None, selected=None):
        """The long run's speed/anchor in a scratch world: (the Gate, the world, the pair calls, the priority each was started with)."""
        with line.Gates(self) as w:
            queue = w.t / "landing-queue.tsv"
            queue.write_text(QUEUE_HEAD, encoding="utf-8")
            args = gate.parser().parse_args([
                "--long", "--work", str(w.work), "--live", str(w.live), "--board", "", "--status", "", "--gate-lock",
                str(w.t / "gate.lock"), "--long-lock", str(w.t / "long.lock"), "--queue-file", str(queue), "--runner-lock",
                str(w.t / "runner.lock"), "--wait", "1", "--pak", str(w.pak)])
            g = gate.Gate(args, selected=selected)
            g.bin, g.commit = w.bins, "c" * 40
            w.measure(plan or {})
            if setup:
                setup(w, queue)
            started = []
            real = subprocess.Popen

            def popen(cmd, *a, **k):
                if "pair" in cmd:
                    started.append((cmd[cmd.index("--runs") + 1], k.get("creationflags", 0), (w.t / "gate.lock").exists()))
                return real(cmd, *a, **k)
            with mock.patch.object(gate.subprocess, "Popen", popen), contextlib.redirect_stdout(io.StringIO()):
                gate.anchor_nightly(g)
                if g.results:
                    g.write()
            calls = [c["args"] for c in w.runs() if c["run"] == "pair"]
            return g, w, calls, started

    def row(self, g):
        rows = [r for r in g.results if r["check"] == "speed/anchor"]
        self.assertEqual(len(rows), 1, g.results)
        return rows[0]

    def test_one_piece_for_each_renderer_and_one_check(self):
        g, w, calls, started = self.play()
        row = self.row(g)
        self.assertEqual(row["state"], "pass", row["detail"])
        self.assertEqual([p["part"] for p in g.part_log], ["speed anchor %s" % r for r in RENDERERS])
        self.assertEqual([c[c.index("--runs") + 1] for c in calls], list(RENDERERS), "each pair plays one renderer")
        for c in calls:
            self.assertEqual((c[c.index("--name") + 1], c[c.index("--base-commit") + 1], c[c.index("--cand-commit") + 1]),
                             ("speed/anchor", "a" * 40, "c" * 40), "the candidate against the anchor")
            self.assertEqual(c[c.index("--verdict") + 1], "median", "judged by the median")
        self.assertEqual([(r, held) for r, _, held in started], [(r, True) for r in RENDERERS], "each under the gate lock")
        self.assertFalse((w.t / "gate.lock").exists(), "the lock is given back")
        for r in RENDERERS:
            self.assertIn("%s: holds against the anchor" % r, row["detail"])

    @unittest.skipUnless(os.name == "nt", "priority classes are Windows'")
    def test_the_pair_starts_at_normal_priority(self):
        g, w, calls, started = self.play()
        self.assertEqual([f for _, f, _ in started], [subprocess.NORMAL_PRIORITY_CLASS] * len(RENDERERS))
        self.assertFalse(getattr(gate.LANE, "normal_priority", False), "the flag is given back")

    def test_a_worse_renderer_makes_the_check_worse_and_the_others_are_still_measured(self):
        g, w, calls, _ = self.play({"pair": {"states": {"d3d12": "worse"}}})
        row = self.row(g)
        self.assertEqual(row["state"], "worse", row["detail"])
        self.assertIn("d3d12.cpu_work_ms", row["detail"])
        self.assertEqual(len(calls), len(RENDERERS))
        self.assertEqual((g.verdict, g.code), ("fail", 1))

    def test_worse_is_not_hidden_by_a_renderer_that_did_not_run(self):
        g, w, calls, _ = self.play({"pair": {"states": {"d3d12": "tool", "vulkan": "worse"}}})
        row = self.row(g)
        self.assertEqual(row["state"], "worse", row["detail"])
        self.assertIn("vulkan.cpu_work_ms", row["detail"])

    def test_a_renderer_that_could_not_be_judged_is_not_a_pass(self):
        g, w, calls, _ = self.play({"pair": {"states": {"d3d11": "tool"}}})
        row = self.row(g)
        self.assertEqual(row["state"], "owed", row["detail"])
        self.assertIn("d3d11: the measure could not run", row["detail"])
        self.assertEqual([(f[2], f[3]) for f in w.faults], [("TOOL", "speed/anchor")])

    def test_a_drift_over_a_third_of_a_millisecond_is_worse_inside_its_band(self):
        g, w, calls, _ = self.play({"pair": {"rise_ms": {"d3d11.cpu_work_ms": 0.35}}})
        row = self.row(g)
        self.assertEqual(row["state"], "worse", row["detail"])
        self.assertIn("d3d11.cpu_work_ms drifted +0.350 ms over the anchor, more than 0.3 ms", row["detail"])
        self.assertEqual(long_results.classify(row), "worse", "the long run's results open a repair for it")

    def test_a_drift_under_a_third_of_a_millisecond_opens_nothing(self):
        g, w, calls, _ = self.play({"pair": {"rise_ms": {"d3d11.cpu_work_ms": 0.29}}})
        self.assertEqual(self.row(g)["state"], "pass", self.row(g)["detail"])

    def test_its_repair_is_given_before_every_step_and_every_other_repair(self):
        rows = [{"id": "R-001", "state": "open", "kind": "fail", "check": "soak"},
                {"id": "R-002", "state": "open", "kind": "worse", "check": "speed/anchor"}]
        self.assertEqual(lv.repair_given_first(rows)["id"], "R-002")
        self.assertEqual([r["id"] for r in lv.repair_order(rows)], ["R-002", "R-001"])
        rows[1]["state"] = "started"
        self.assertEqual(lv.repair_given_first(rows)["id"], "R-001")
        rows = [{"id": "R-003", "state": "open", "kind": "worse", "check": "measure/step/tablet"}]
        self.assertIsNone(lv.repair_given_first(rows), "another worse repair never comes first")

    def test_its_repair_names_the_days_landings_to_bisect(self):
        moves = [{"time": "2026-11-30T%02d:00:00" % h, "commit": c * 40, "branches": ["native/G%d.1" % h]}
                 for h, c in ((3, "a"), (9, "b"), (11, "c"))]
        rows = [{"started": "2026-11-30T01:00:00", "level": "long", "only": "-", "commit": "a" * 40,
                 "checks": "speed/anchor=pass/900"}]
        found = long_results.candidates("c" * 40, "2026-11-30T12:00:00", "speed/anchor", rows, moves)
        text = long_results.bisect_text(found, lambda m: long_results.work_of(m["branches"], lambda b: ("step", b[7:])))
        self.assertEqual(text, "Bisect these landings since the last long run that passed it, oldest first: bbbbbbbbb (step G9.1); "
                               "ccccccccc (step G11.1).")
        self.assertIn("the record names none", long_results.bisect_text(([], "no earlier long run"), None))

    def test_a_load_far_over_the_anchor_is_worse_and_a_load_not_read_is_owed(self):
        g, w, calls, _ = self.play({"pair": {"loads": {"vulkan": {"value": 716, "median": 316, "rise_ms": 400}}}})
        row = self.row(g)
        self.assertEqual(row["state"], "worse", row["detail"])
        self.assertIn("vulkan.loads drifted +400 ms over the anchor", row["detail"])
        self.assertEqual(long_results.classify(row), "worse")
        g, w, calls, _ = self.play({"pair": {"loads": {"vulkan": {"value": 366, "median": 316, "rise_ms": 50}}}})
        self.assertEqual(self.row(g)["state"], "pass", self.row(g)["detail"])
        g, w, calls, _ = self.play({"pair": {"loads": {"d3d11": None}}})
        self.assertEqual(self.row(g)["state"], "owed", self.row(g)["detail"])

    def test_no_anchor_is_owed(self):
        g, w, calls, _ = self.play(setup=lambda w, q: (w.speed / "anchor.txt").unlink())
        self.assertEqual((self.row(g)["state"], calls), ("owed", []))

    def test_a_branch_in_the_queue_goes_first(self):
        waited = []

        def setup(w, queue):
            queue.write_text(QUEUE_HEAD + "2026-11-30T01:00:00\tnative/R9.9\t1\twaiting\t\t\t\t\n", encoding="utf-8")

            def sleep(seconds):
                waited.append((len(list(w.record.parent.glob(w.record.name + ".*"))), (w.t / "gate.lock").exists()))
                queue.write_text(QUEUE_HEAD, encoding="utf-8")
            patch = mock.patch.object(gate, "PART_SLEEP", sleep)
            patch.start()
            self.addCleanup(patch.stop)
        g, w, calls, _ = self.play(setup=setup)
        self.assertEqual(waited, [(0, False)], "it waited before the first pair, holding no lock")
        self.assertEqual((self.row(g)["state"], len(calls)), ("pass", len(RENDERERS)))

    def test_a_run_that_did_not_ask_for_it_plays_none(self):
        g, w, calls, _ = self.play(selected={"soak"})
        self.assertEqual((g.results, calls), ([], []))

    def test_the_long_run_plays_it_before_every_other_part(self):
        order = []

        class Track:
            def __init__(self, g):
                pass

            def start(self):
                order.append("tablet starts")

            def pc_pieces(self, block):
                pass

            def join(self):
                pass
        names = ("pc_tour_pieces", "validate_pieces", "sanitizer_pieces", "coverage_pieces", "locked_part", "anchor_nightly", "fuzz_part")
        patches = [mock.patch.object(gate, n, lambda *a, n=n: order.append(n)) for n in names]
        patches.append(mock.patch.object(gate, "TabletTrack", Track))
        for p in patches:
            p.start()
            self.addCleanup(p.stop)
        gate.long_run(object(), {})
        self.assertEqual(order[:3], ["anchor_nightly", "tablet starts", "pc_tour_pieces"], order)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
