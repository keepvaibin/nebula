"""yield_test.py: a long run's game stands still while a speed measure runs (mend M-030). Real processes of this test's own
(a stand-in that writes the host's step lines); no game, scratch lock folders. The cases that suspend a process are Windows'.

python -X utf8 -I tools/gate/tests/yield_test.py

- yielding.suspended says what the system says: true only between suspend and resume; a suspended process writes nothing.
- quiet.wait_quiet: a game program that is suspended does not make the machine busy; a running one does, and so does a build
  tool, suspended or not.
- luma_test.watch_run with a pause: while the lock is held the game stands still, is not judged hung and keeps its limit; the
  pause left out of stalls_in is only the time it stood. Held past the pause's limit, the game is ended (measure_held).
- The soak gives its runs --yield-lock, and the gate gives the soak the measurement lock beside the gate lock.
Exit 0 when every case holds.
"""
import argparse
import os
import pathlib
import subprocess
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
TOOLS = HERE.parent.parent
for folder in (HERE.parent, TOOLS / "measure", TOOLS / "lumacore"):
    sys.path.insert(0, str(folder))
import gate  # noqa: E402
import luma_test  # noqa: E402
import quiet  # noqa: E402
import soak  # noqa: E402
try:
    import yielding  # noqa: E402
except ImportError:
    yielding = None

# The stand-in: a line like the host's every tenth of a second, until its seconds are up; the frame counts the lines.
GAME = """import sys, time
began = time.monotonic()
frame = 0
print("[   0.000] boot: main at 0", flush=True)
while time.monotonic() - began < float(sys.argv[1]):
    time.sleep(0.1)
    frame += 1
    print("[%8.3f] host: frame %d, file reads 0" % (time.monotonic() - began, frame), flush=True)
"""


class Base(unittest.TestCase):
    def setUp(self):
        self.assertIsNotNone(yielding, "tools/gate/yielding.py")
        self.t = pathlib.Path(tempfile.mkdtemp())
        self.lock = self.t / "measure.lock"

    def game(self, seconds):
        log = open(self.t / "run.log", "wb")
        self.addCleanup(log.close)
        process = subprocess.Popen([sys.executable, "-c", GAME, str(seconds)], stdout=log, stderr=subprocess.STDOUT)

        def end():
            if process.poll() is None:
                process.kill()
                process.wait()
        self.addCleanup(end)
        return process

    def hold(self):
        self.lock.mkdir()
        (self.lock / "holder.txt").write_text("pace.py here pid %d\n" % os.getpid(), encoding="utf-8")

    def release(self):
        (self.lock / "holder.txt").unlink()
        self.lock.rmdir()

    def lines(self):
        return (self.t / "run.log").read_text(encoding="utf-8").splitlines()

    def wait_lines(self, count):
        deadline = time.monotonic() + 20
        while len(self.lines()) < count:
            self.assertLess(time.monotonic(), deadline, "the stand-in wrote nothing")
            time.sleep(0.05)


@unittest.skipUnless(os.name == "nt", "processes are suspended on Windows only")
class Suspended(Base):
    def test_the_system_says_whether_a_process_is_suspended(self):
        process = self.game(30)
        self.wait_lines(3)
        self.assertFalse(yielding.suspended(process.pid))
        self.assertTrue(yielding.suspend(process.pid))
        try:
            self.assertTrue(yielding.suspended(process.pid))
            time.sleep(0.2)
            before = len(self.lines())
            time.sleep(0.6)
            self.assertEqual(len(self.lines()), before, "a suspended process writes nothing")
        finally:
            yielding.resume(process.pid)
        self.assertFalse(yielding.suspended(process.pid))
        self.wait_lines(before + 3)

    def quiet_with(self, process, name):
        procs = [{"pid": process.pid, "ppid": 1, "name": name, "cmd": name}]
        return quiet.wait_quiet(lister=lambda: procs, own_pid=-5, minutes=0, say=lambda text: None)

    def test_a_suspended_game_does_not_make_the_machine_busy(self):
        process = self.game(30)
        self.wait_lines(2)
        ok, why = self.quiet_with(process, "Nebula.exe")
        self.assertFalse(ok, "a running game makes the machine busy")
        self.assertIn("Nebula.exe", why)
        yielding.suspend(process.pid)
        try:
            self.assertEqual(self.quiet_with(process, "Nebula.exe"), (True, ""))
            self.assertFalse(self.quiet_with(process, "ninja.exe")[0], "a build tool counts, suspended or not")
        finally:
            yielding.resume(process.pid)
        self.assertFalse(self.quiet_with(process, "Nebula.exe")[0])

    def watch(self, process, **pause):
        said = []
        stand = yielding.Pause(self.lock, every=0.1, say=said.append, **pause)
        return luma_test.watch_run(process, self.t, "python.exe", 4.0, hang_after=1.5, dump=lambda *a: [], pause=stand), stand

    def test_the_game_stands_still_while_the_lock_is_held_and_is_judged_without_that_time(self):
        process = self.game(3.0)
        self.wait_lines(5)
        during = []

        def measure():
            self.hold()
            time.sleep(1.0)
            during.append((len(self.lines()), yielding.suspended(process.pid)))
            time.sleep(2.0)
            during.append((len(self.lines()), yielding.suspended(process.pid)))
            self.release()
        thread = threading.Thread(target=measure)
        thread.start()
        (code, _, _, steps), stand = self.watch(process)
        thread.join()
        self.assertEqual(during[0][0], during[1][0], "it wrote nothing while the lock was held")
        self.assertTrue(during[0][1] and during[1][1])
        self.assertEqual((code, steps["hung"], steps["limit_hit"], steps["measure_held"]), (0, None, False, False), steps)
        self.assertGreater(stand.total, 2.0)
        self.assertEqual(len(steps["stood"]), 1)
        self.assertEqual(luma_test.stalls_in(self.lines(), after=1.5, stood=steps["stood"]), [])
        # The clock of the stand-in goes on while it is suspended (as the host's does): without what it stood, a pause shows.
        self.assertEqual(len(luma_test.stalls_in(self.lines(), after=1.5)), 1)

    def test_a_pause_leaves_out_only_the_time_it_stood(self):
        lines = ["[   1.000] host: frame 60, x", "[ 200.000] host: frame 61, x", "[ 400.000] host: frame 62, x"]
        self.assertEqual(luma_test.stalls_in(lines, after=120, stood=[(1.0, 150.0)]), [(199, 61), (200, 61)][1:])
        self.assertEqual(luma_test.stalls_in(lines, after=10, stood=[(1.0, 50.0)]), [(149, 60), (200, 61)])
        self.assertEqual(len(luma_test.stalls_in(lines, after=120, stood=[(100.0, 190.0)])), 2, "a pause elsewhere excuses nothing")

    def test_a_lock_held_past_the_limit_ends_the_game_and_never_resumes_it_beside_the_measure(self):
        process = self.game(30)
        self.wait_lines(3)
        self.hold()
        (code, _, _, steps), _ = self.watch(process, limit=1.0)
        self.assertIsNone(code)
        self.assertTrue(steps["measure_held"])
        self.assertIsNotNone(process.poll())

    def test_a_run_is_not_started_while_the_lock_is_held(self):
        self.hold()
        stand = yielding.Pause(self.lock, limit=0.5, every=0.1, say=lambda text: None)
        self.assertFalse(stand.wait_free())
        threading.Timer(0.4, self.release).start()
        self.assertTrue(yielding.Pause(self.lock, every=0.1, say=lambda text: None).wait_free())
        self.assertFalse(self.lock.exists())


class Given(Base):
    def test_the_soak_gives_its_runs_the_lock(self):
        commands = []

        def run(command, **k):
            commands.append([str(c) for c in command])
            return argparse.Namespace(returncode=1)
        with mock.patch.object(soak.subprocess, "run", run):
            soak.main(["run", "--bin", str(self.t), "--pak", "p", "--work", str(self.t / "w"), "--minutes", "3",
                       "--renderers", "d3d12", "--yield-lock", str(self.lock)])
        self.assertEqual(commands[0][commands[0].index("--yield-lock") + 1], str(self.lock))

    def test_the_gate_gives_the_soak_the_measurement_lock_beside_its_lock(self):
        commands = []
        g = argparse.Namespace(work=self.t, bin=self.t, pak="p", args=argparse.Namespace(
            soak_minutes=1, build_root=str(self.t), pak="p", gate_lock=str(self.t / "gate.lock")))
        with mock.patch.object(gate.subprocess, "Popen", lambda command, **k: commands.append([str(c) for c in command])):
            gate.start_soak(g)
        self.assertEqual(commands[0][commands[0].index("--yield-lock") + 1], str(self.lock))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
