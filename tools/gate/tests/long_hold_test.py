"""long_hold_test.py: the hold on the automatic long start (mend M-030), with fakes: no repository, no process is started.

python -X utf8 -I tools/gate/tests/long_hold_test.py

- gate.py long-hold --why writes long-hold.txt beside the long lock and a board line; without a reason, or held already, it
  does nothing.
- A move's start while held starts nothing, writes no start marker, and is logged in <work>/long-held.tsv; the status line says
  HELD, since when, why and how many starts were held.
- A start by hand (long-start) is not held.
- gate.py long-release removes the hold, and its board line names the held starts; the next move starts the run.
Exit 0 when every case holds.
"""
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import long_results  # noqa: E402


class Hold(unittest.TestCase):
    def setUp(self):
        self.t = pathlib.Path(tempfile.mkdtemp())
        t = self.t
        self.options = ["--who", "coordinator", "--work", str(t / "runs"), "--board", str(t / "BOARD.md"), "--status", "",
                        "--gate-lock", str(t / "gate.lock"), "--long-lock", str(t / "long.lock"),
                        "--queue-file", str(t / "queue.tsv"), "--runner-lock", str(t / "runner.lock")]
        self.args = gate.parser().parse_args(["--main"] + self.options)
        self.started = []
        for p in (mock.patch.object(gate, "long_tree_at", lambda *a, **k: None),
                  mock.patch.object(gate.machine, "start_outliving", lambda popen, cmd, **k: self.started.append(cmd))):
            p.start()
            self.addCleanup(p.stop)

    def board(self):
        path = self.t / "BOARD.md"
        return path.read_text(encoding="utf-8") if path.exists() else ""

    def hold(self, *more):
        return gate.main(["long-hold"] + self.options + list(more))

    def start(self, sha="a" * 40, **k):
        return gate.start_long(sha, self.args, tree=self.t / "long-tree", source=self.t, **k)

    def test_a_held_start_is_not_made_and_is_logged(self):
        self.assertEqual(self.hold("--why", "Android writers need the machine"), 0)
        self.assertIn("long-hold", self.board())
        self.assertIn("Android writers need the machine", self.board())
        cmd, what = self.start()
        self.assertIsNone(cmd)
        self.assertEqual(self.started, [])
        self.assertIn("held since", what)
        self.assertIn("Android writers need the machine", what)
        self.assertFalse((self.t / "runs" / "long-started.txt").exists(), "the run stays due")
        self.start("b" * 40)
        rows = (self.t / "runs" / "long-held.tsv").read_text(encoding="utf-8").splitlines()
        self.assertEqual([r.split("\t")[1] for r in rows], ["a" * 40, "b" * 40])
        line = long_results.newest_long(self.t / "runs", lock=self.t / "long.lock")
        self.assertIn("automatic start HELD since", line)
        self.assertIn("Android writers need the machine", line)
        self.assertIn("2 held", line)

    def test_release_names_the_held_start_and_the_next_move_starts_the_run(self):
        self.assertEqual(self.hold("--why", "writers"), 0)
        self.start("c" * 40)
        self.assertEqual(gate.main(["long-release"] + self.options), 0)
        self.assertIn("1 start was held, the newest of main %s" % ("c" * 9), self.board())
        self.assertNotIn("HELD", long_results.newest_long(self.t / "runs", lock=self.t / "long.lock"))
        cmd, what = self.start("d" * 40)
        self.assertIsNotNone(cmd, what)
        self.assertEqual(len(self.started), 1)

    def test_a_start_by_hand_is_not_held(self):
        self.assertEqual(self.hold("--why", "writers"), 0)
        cmd, what = self.start(why="the coordinator's own start")
        self.assertIsNotNone(cmd, what)

    def test_what_hold_and_release_refuse(self):
        self.assertEqual(self.hold(), 2)
        self.assertFalse((self.t / "long-hold.txt").exists())
        self.assertEqual(gate.main(["long-release"] + self.options), 2)
        self.assertEqual(self.hold("--why", "first"), 0)
        self.assertEqual(self.hold("--why", "second"), 2)
        self.assertIn("first", (self.t / "long-hold.txt").read_text(encoding="utf-8"))

    def test_a_hold_file_that_cannot_be_read_as_cells_holds(self):
        (self.t / "long-hold.txt").write_text("by hand\n", encoding="utf-8")
        cmd, what = self.start()
        self.assertIsNone(cmd)
        self.assertIn("held since", what)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
