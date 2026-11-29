"""long_measure_test.py: the long run's PC parts wait for a speed measure (mend M-030), with fakes.

python -X utf8 -I tools/gate/tests/long_measure_test.py

Real lock folders in a scratch folder; no game.
- A PC part does not start while measure.lock is held, holds no gate lock meanwhile, and starts when the lock is free.
- A measure that takes its lock between the part's look and the gate lock gets the gate lock back first.
- A measure's lock whose process has ended holds nothing.
- A lock held past --wait: the part is not run, and says so (env).
Exit 0 when every case holds.
"""
import os
import pathlib
import subprocess
import sys
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
sys.path.insert(0, str(HERE))
import gate  # noqa: E402
import long_pieces_test  # noqa: E402


class Measure(long_pieces_test.Fixture):
    def hold(self, pid=None):
        lock = self.tmp / "measure.lock"
        lock.mkdir()
        (lock / "holder.txt").write_text("pace.py somewhere pid %d\n" % (os.getpid() if pid is None else pid), encoding="utf-8")

    def release(self):
        (self.tmp / "measure.lock" / "holder.txt").unlink()
        (self.tmp / "measure.lock").rmdir()

    def part(self):
        def fn():
            self.events.append("the part runs (measure.lock held: %s)" % (self.tmp / "measure.lock").exists())
            return True
        return gate.locked_part(self.g, "tours 1/2", fn)

    def test_a_part_waits_while_a_measure_holds_its_lock(self):
        self.g.args.wait = 5
        self.hold()
        free = []
        self.on_sleep = [lambda: free.append(self.lock_free()), lambda: free.append(self.lock_free()), self.release]
        self.assertTrue(self.part())
        self.assertEqual(self.events, ["the part runs (measure.lock held: False)"])
        self.assertEqual(free, [True, True], "the part held no gate lock while it waited")
        self.assertTrue(self.lock_free())

    def test_a_measure_between_the_look_and_the_gate_lock_comes_first(self):
        real = gate.take_gate_lock
        took = []

        def take(*a, **k):
            answer = real(*a, **k)
            took.append(answer)
            if len(took) == 1:
                self.hold()
                self.on_sleep.append(self.release)
            return answer
        with mock.patch.object(gate, "take_gate_lock", take):
            self.assertTrue(self.part())
        self.assertEqual(len(took), 2, "the gate lock was given back and taken again")
        self.assertEqual(self.events, ["the part runs (measure.lock held: False)"])

    def test_a_measure_that_has_ended_holds_nothing(self):
        ended = subprocess.Popen([sys.executable, "-c", "pass"])
        ended.wait()
        self.hold(ended.pid)
        self.assertTrue(self.part())
        self.assertEqual(len(self.events), 1)

    def test_a_measure_held_past_the_wait_leaves_the_part_unrun(self):
        self.hold()
        self.assertIsNone(self.part())
        self.assertEqual(self.events, [])
        row = self.g.results[-1]
        self.assertEqual((row["check"], row["state"]), ("part/tours 1/2", "env"))
        self.assertIn("measure.lock", row["detail"])
        self.assertTrue(self.lock_free())


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], defaultTest="Measure")     # the gate gives every self-test --work
