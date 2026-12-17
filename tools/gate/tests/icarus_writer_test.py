"""icarus_writer_test.py: a writer's build on Icarus (tools/gate/icarus_writer.py, mend M-036), without Icarus, a build or a tablet.

    python -X utf8 -I tools/gate/tests/icarus_writer_test.py [--work FOLDER]

The second PC is a fake that records what it was asked and hands back the result the case plants; the work folder pushed from is a
temporary git repository; the lock folder and the output folder are temporary folders. The lane it yields to is the real icarus.Lane.
The steps that run on Icarus run for real, their programs replaced by a fake that writes the log the case plants.

  the_snapshot                 uncommitted and new files are in the pushed commit; the folder, its index and its branch do not change;
                               a clean folder pushes HEAD
  the_push                     to the writer's own ref of the mirror, never a ref named main, nothing to origin
  pass_and_fail                a passed run is exit 0 with the artifacts' places; a failed step is exit 1 with its line
  not_judged_says_build_here   Icarus away, busy, a step it could not run, no result: exit 2 and the line that says to build here
  the_lane_goes_first          the lane asks while a writer builds: the writer's run is stopped there, the lock goes to the lane, the
                               writer starts again after it and passes
  the_writer_waits             a lock the lane holds is waited for, never taken; after the minutes given, exit 2; a dead asker's mark
                               is removed
  a_dead_writers_run_is_ended  the lane's first script there ends a writer's run that nobody holds the lock for
  only_icarus_lock             nothing but icarus.lock is made beside the plan's locks
  a_planted_compile_error      a compiler's line is a fail and the steps after it do not run; the compiler cache alone, a time limit and
                               a log with no error line are env
  the_units                    all tests by default; a named test is looked for in both builds; a name no test has is a fail
  the_test_app                 the release key is given as ''; no app, or JVM tests that did not run or did not pass, is a fail
  a_stop_ends_the_step         the stop file ends the running program and its children, and nothing after it runs
  the_apk_is_signed_here       the app brought back is signed with this PC's debug key; where that fails the app is not called good
Exit 0 when every case holds.
"""
import argparse
import json
import os
import pathlib
import subprocess
import shutil
import tarfile
import sys
import tempfile
import threading
import time
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import icarus  # noqa: E402
import icarus_writer  # noqa: E402
import landing  # noqa: E402
import scope  # noqa: E402

GIT = landing.GIT
WORK = None


def folder():
    return pathlib.Path(tempfile.mkdtemp(dir=WORK))


def git(tree, *args):
    return subprocess.run([GIT, "-C", str(tree), *args], capture_output=True, text=True, check=True).stdout.strip()


def steps(**states):
    names = ("build/windows", "unit/windows", "unit/game", "unit/rust", "build/android")
    out = {n: {"state": "pass", "detail": "ok", "seconds": 1.0, "log": n.replace("/", "-") + ".log"} for n in names}
    for key, state in states.items():
        name = key.replace("_", "/", 1)
        out[name] = dict(out[name], state=state, detail="planted %s" % state)
    return out


class FakeIcarus:
    """The second PC as the writer's side reaches it."""

    def __init__(self, result=None, away="", busy=0, runs_for=0, silent=False):
        self.result, self.away, self.busy, self.runs_for, self.silent = result, away, busy, runs_for, silent
        self.pushed, self.started, self.stopped, self.fetched, self.left = [], [], [], [], 0
        self.during = None
        self.dropped = []

    def drop(self, run_name):
        self.dropped.append(run_name)

    def ready(self):
        if self.away:
            raise icarus.NotJudged("away: " + self.away)
        if self.busy:
            self.busy -= 1
            raise icarus.Busy("busy: a task runs there")

    def push(self, tree, commit):
        self.pushed.append(commit)

    def start(self, run_name, commit, options):
        self.started.append((run_name, commit, options))
        self.left = self.runs_for

    def ended(self, run_name, seconds):
        if self.during:
            self.during(self)
        if self.left > 0:
            self.left -= 1
            time.sleep(0.02)
            return False
        return True

    def stop(self):
        self.stopped.append(True)

    def fetch(self, run_name, out):
        self.fetched.append(run_name)
        if self.silent:
            return
        out = pathlib.Path(out)
        (out / "android" / "test-bin-arm64-v8a").mkdir(parents=True, exist_ok=True)
        (out / "bins").mkdir(parents=True, exist_ok=True)
        (out / "android" / "Nebula.apk").write_bytes(b"apk")
        result = self.result if self.result is not None else steps()
        (out / "result.json").write_text(json.dumps({"commit": self.started[-1][1], "complete": True, "steps": result}), encoding="utf-8")


class World:
    def __init__(self):
        self.t = folder()
        self.tree = self.t / "Nebula-wx"
        self.tree.mkdir()
        git(self.tree, "init", "-q", "-b", "native/X")
        git(self.tree, "config", "user.email", "t@t")
        git(self.tree, "config", "user.name", "t")
        (self.tree / ".gitignore").write_text("ignored/\n", encoding="utf-8")
        (self.tree / "a.txt").write_text("a\n", encoding="utf-8")
        git(self.tree, "add", "-A")
        git(self.tree, "commit", "-qm", "base")
        self.head = git(self.tree, "rev-parse", "HEAD")
        self.lock = self.t / "plan" / "icarus.lock"
        self.out = self.t / "out"
        self.said, self.signed = [], []

    def writer(self, remote, wait=1.0, sign=None):
        def signs(apk):
            self.signed.append(pathlib.Path(apk).name)
            return ""
        return icarus_writer.Writer(remote, lock=self.lock, say=self.said.append, wait=wait, poll=0.02, sign=sign or signs)

    def run(self, remote, **kw):
        return self.writer(remote, **kw).build(self.tree, self.out, units=[], android=True)

    def text(self):
        return "\n".join(self.said)


class TheSnapshot(unittest.TestCase):
    def test_uncommitted_and_new_files(self):
        w = World()
        self.assertEqual(icarus_writer.snapshot(w.tree), w.head)
        (w.tree / "a.txt").write_text("changed\n", encoding="utf-8")
        (w.tree / "new.txt").write_text("new\n", encoding="utf-8")
        (w.tree / "ignored").mkdir()
        (w.tree / "ignored" / "x").write_text("x\n", encoding="utf-8")
        before = (git(w.tree, "status", "--porcelain"), git(w.tree, "rev-parse", "HEAD"), git(w.tree, "stash", "list"))
        commit = icarus_writer.snapshot(w.tree)
        self.assertNotEqual(commit, w.head)
        self.assertEqual(git(w.tree, "show", "%s:a.txt" % commit), "changed")
        self.assertEqual(sorted(git(w.tree, "ls-tree", "-r", "--name-only", commit).split()), [".gitignore", "a.txt", "new.txt"])
        self.assertEqual(git(w.tree, "rev-parse", "%s^" % commit), w.head)
        self.assertEqual((git(w.tree, "status", "--porcelain"), git(w.tree, "rev-parse", "HEAD"), git(w.tree, "stash", "list")), before)

    def test_the_push(self):
        command = icarus_writer.push_command("a" * 40)
        self.assertEqual(command[-1], "%s:refs/heads/from-pc/writer" % ("a" * 40))
        self.assertEqual(command[-2], "%s:%s" % (icarus.HOST, icarus.MIRROR))
        self.assertNotIn("origin", command)
        self.assertNotEqual(icarus_writer.WRITER_REF, icarus.MIRROR_REF)


class TheVerdict(unittest.TestCase):
    def test_pass(self):
        w = World()
        remote = FakeIcarus()
        self.assertEqual(w.run(remote), 0, w.text())
        self.assertEqual(remote.pushed, [w.head])
        self.assertEqual(w.signed, ["Nebula.apk"])
        self.assertIn("VERDICT pass", w.text())
        for part in ("bins", "android/Nebula.apk", "android/test-bin-arm64-v8a"):
            self.assertIn((w.out / part).as_posix(), w.text())
        self.assertFalse(w.lock.exists())

    def test_fail(self):
        for name in ("build_windows", "unit_windows", "unit_game", "unit_rust", "build_android"):
            w = World()
            self.assertEqual(w.run(FakeIcarus(steps(**{name: "fail"}))), 1, w.text())
            self.assertIn("VERDICT fail", w.text())
            self.assertIn("planted fail", w.text())
            self.assertNotIn("VERDICT pass", w.text())

    def test_an_old_result_is_never_read(self):
        w = World()
        self.assertEqual(w.run(FakeIcarus()), 0)
        self.assertEqual(w.run(FakeIcarus(silent=True)), 2, w.text())
        self.assertFalse((w.out / "android" / "Nebula.apk").exists())

    def test_not_judged_says_build_here(self):
        for remote in (FakeIcarus(away="no route"), FakeIcarus(steps(build_android="env")), FakeIcarus(silent=True),
                       FakeIcarus(busy=10 ** 6), FakeIcarus(steps(unit_game="not-run"))):
            w = World()
            self.assertEqual(w.run(remote, wait=0.002), 2, w.text())
            self.assertIn("NOT JUDGED", w.text())
            self.assertIn("build here", w.text())
            self.assertNotIn("VERDICT pass", w.text())
            self.assertFalse(w.lock.exists())

    def test_a_task_there_is_waited_for(self):
        w = World()
        remote = FakeIcarus(busy=2)
        self.assertEqual(w.run(remote), 0, w.text())
        self.assertEqual(len(remote.started), 1)


class TheLaneGoesFirst(unittest.TestCase):
    def test_the_lane_goes_first(self):
        w = World()
        order = []
        remote = FakeIcarus(runs_for=10 ** 6)

        class LaneRemote:
            def run(self, tree, commit, tree_hash, asked, run_folder, say):
                order.append(("lane", len(remote.stopped), (w.lock / "holder.txt").read_text(encoding="utf-8")))
                remote.runs_for = 0
                return {"commit": commit, "tree": tree_hash, "complete": True,
                        "checks": {s: {"state": "pass", "detail": "ok"} for s in asked}}
        lane_said = []
        lane = icarus.Lane(LaneRemote(), root=w.t / "icarus", lock=w.lock, say=lane_said.append, sleep=lambda s: time.sleep(0.02))
        thread = threading.Thread(target=lambda: lane.precheck(w.tree, w.head, scope.Plan(["build"], False, [], {}), ["batch/X"]))
        asked = []

        def during(fake):
            if not asked:
                asked.append(True)
                thread.start()
        remote.during = during
        code = w.run(remote)
        thread.join(20)
        self.assertEqual(code, 0, w.text() + str(lane_said))
        self.assertEqual(len(order), 1, lane_said)
        self.assertEqual(order[0][1], 1, "the writer's run was stopped before the lane ran")
        self.assertIn("batch/X", order[0][2])
        self.assertEqual(len(remote.started), 2)
        self.assertNotEqual(remote.started[0][0], remote.started[1][0])
        self.assertEqual(remote.dropped, [remote.started[0][0]], "the stopped run's files are not left there")
        self.assertTrue(any("proved on Icarus" in line for line in lane_said), lane_said)
        self.assertFalse(w.lock.exists())
        self.assertFalse(icarus.wanted_path(w.lock).exists())

    def test_the_lane_does_not_wait_for_a_hand_lock(self):
        w = World()
        w.lock.mkdir(parents=True)
        (w.lock / "holder.txt").write_text("by hand\n", encoding="utf-8")
        slept = []
        lane = icarus.Lane(None, root=w.t / "icarus", lock=w.lock, say=w.said.append, sleep=slept.append)
        self.assertIsNone(lane.precheck(w.tree, w.head, scope.Plan(["build"], False, [], {}), ["b"]))
        self.assertEqual(slept, [])
        self.assertFalse(icarus.wanted_path(w.lock).exists())

    def test_the_lane_gives_up_on_a_writer_that_stays(self):
        w = World()
        held = landing.FolderLock(w.lock)
        self.assertTrue(held.try_take(icarus.WRITER_MARK + ": stays"))
        now = [0.0]
        lane = icarus.Lane(None, root=w.t / "icarus", lock=w.lock, say=w.said.append, clock=lambda: now[0],
                           sleep=lambda s: now.__setitem__(0, now[0] + 30.0))
        self.assertIsNone(lane.precheck(w.tree, w.head, scope.Plan(["build"], False, [], {}), ["b"]))
        self.assertIn("busy", w.text())
        self.assertTrue(w.lock.exists())
        self.assertFalse(icarus.wanted_path(w.lock).exists())

    def test_the_writer_waits(self):
        w = World()
        lane_lock = landing.FolderLock(w.lock)
        self.assertTrue(lane_lock.try_take("icarus lane: b abc"))
        remote = FakeIcarus()
        self.assertEqual(w.run(remote, wait=0.002), 2, w.text())
        self.assertEqual(remote.started, [])
        self.assertTrue(w.lock.exists(), "the lane's lock stays")
        threading.Timer(0.2, lane_lock.free).start()
        self.assertEqual(w.run(remote), 0, w.text())

    def test_an_askers_mark(self):
        w = World()
        mark = icarus.wanted_path(w.lock)
        mark.parent.mkdir(parents=True)
        mark.write_text("icarus lane: b pid %d\n" % os.getpid(), encoding="utf-8")
        remote = FakeIcarus()
        self.assertEqual(w.run(remote, wait=0.002), 2, w.text())
        self.assertEqual(remote.started, [], "a live asker goes first")
        ended = subprocess.Popen([sys.executable, "-c", "pass"])
        ended.wait()
        mark.write_text("icarus lane: b pid %d\n" % ended.pid, encoding="utf-8")
        self.assertEqual(w.run(remote), 0, w.text())
        self.assertFalse(mark.exists())

    def test_only_icarus_lock(self):
        w = World()
        remote = FakeIcarus(runs_for=1)
        seen = set()
        remote.during = lambda fake: seen.update(p.name for p in w.lock.parent.iterdir())
        self.assertEqual(w.run(remote), 0, w.text())
        self.assertEqual(seen, {"icarus.lock"})

    def test_a_fault_while_it_runs_stops_the_run_there(self):
        w = World()
        remote = FakeIcarus(runs_for=5)

        def broken(fake):
            raise OSError("planted")
        remote.during = broken
        self.assertEqual(w.run(remote), 2, w.text())
        self.assertEqual(len(remote.stopped), 1)
        self.assertFalse(w.lock.exists())

    def test_a_lock_that_does_not_go_at_once_is_freed(self):
        w = World()
        held = landing.FolderLock(w.lock)
        self.assertTrue(held.try_take("icarus lane: b"))
        real, refused = held.free, []

        def free():
            if len(refused) < 3:
                refused.append(True)
            else:
                real()
        held.free = free
        icarus.release(held, sleep=lambda s: None)
        self.assertEqual((len(refused), w.lock.exists()), (3, False))
        self.assertTrue(held.try_take("icarus lane: b"))
        (w.lock / "holder.txt").unlink()
        icarus.release(held, sleep=lambda s: None)
        self.assertFalse(w.lock.exists(), "a folder left without its line is removed")
        other = landing.FolderLock(w.lock)
        self.assertTrue(other.try_take("icarus writer: x"))
        icarus.release(landing.FolderLock(w.lock, pid=os.getpid() + 1), sleep=lambda s: None)
        self.assertTrue(w.lock.exists(), "another's lock stays")

    def test_a_dead_writers_run_is_ended(self):
        scripts = []

        def process(command, **kw):
            if command[0] == icarus.SSH:
                import base64
                scripts.append(base64.b64decode(command[-1].split()[-1]).decode("utf-16-le"))
            return subprocess.CompletedProcess(command, 4, "planted: stop here", "")
        with self.assertRaises(icarus.NotJudged):
            icarus.Ssh(run=process).run(folder(), "a" * 40, "b" * 40, ("harness/self",), folder() / "run", lambda line: None)
        first = scripts[0]
        self.assertIn(icarus.WRITER_STOP, first)
        self.assertIn("Stop-ScheduledTask -TaskName %s" % icarus.WRITER_TASK, first)
        self.assertEqual(icarus_writer.TASK, icarus.WRITER_TASK)
        self.assertEqual(icarus_writer.STOP_FILE, icarus.WRITER_STOP)


# The steps there ----------------------------------------------------------------------------------------------------------


class FakePrograms:
    """The programs a step starts: `answer(command)` gives (exit code, log text); the commands are kept."""

    def __init__(self, answer):
        self.answer, self.commands = answer, []

    def __call__(self, command, log, timeout, cwd=None, env=None):
        command = [str(c) for c in command]
        self.commands.append(command)
        code, text = self.answer(command)
        pathlib.Path(log).write_text(text, encoding="utf-8")
        return code


def good(command):
    text = " ".join(command)
    if "ctest.ps1" in text:
        return 0, gate.ctest_said(gate.tests_of("unit/%s" % ("game" if pathlib.Path(command[command.index("-Dir") + 1]).name == "game" else "windows")))
    if "cargo" in command[0]:
        return 0, "test result: ok. 4 passed; 0 failed; 0 ignored\n"
    return 0, "bins ok abc\n"


def remote_run(answer, units=(), android=True, jvm=(30, 0), apk=True, stop=None):
    t = folder()
    tree, build, out = t / "tree", t / "build", t / "run" / "out"
    (build / "bins").mkdir(parents=True)
    (build / "bins" / "Nebula.exe").write_bytes(b"x")
    results = tree / "platform" / "android" / "app" / "build" / "test-results" / "testReleaseUnitTest"

    def answered(command):
        if "build_apk.ps1" in " ".join(command):
            if apk:
                (build / "android" / "test-bin-arm64-v8a").mkdir(parents=True, exist_ok=True)
                (build / "android" / "test-bin-arm64-v8a" / "libnebula_test_extension.so").write_bytes(b"x")
                (build / "android" / "Nebula.apk").write_bytes(b"apk")
            if jvm:
                results.mkdir(parents=True, exist_ok=True)
                (results / "TEST-a.xml").write_text('<testsuite tests="%d" failures="%d" errors="0" skipped="0"/>' % jvm, encoding="utf-8")
        return answer(command)
    programs = FakePrograms(answered)
    there = icarus_writer.There(tree, "c" * 40, build, out, units=list(units), android=android, run=programs,
                                stop=stop or (t / "stop"))
    there.all()
    return json.loads((out / "result.json").read_text(encoding="utf-8")), programs.commands, out


class TheStepsThere(unittest.TestCase):
    def test_a_pass(self):
        result, commands, out = remote_run(good)
        self.assertEqual({n: r["state"] for n, r in result["steps"].items()},
                         {n: "pass" for n in ("build/windows", "unit/windows", "unit/game", "unit/rust", "build/android")}, result)
        self.assertTrue(result["complete"])
        for part in ("bins/Nebula.exe", "android/Nebula.apk", "android/test-bin-arm64-v8a/libnebula_test_extension.so"):
            self.assertTrue((out / part).is_file(), part)

    def test_a_planted_compile_error(self):
        def answer(command):
            if "build_windows.ps1" in " ".join(command):
                return 1, "FAILED: x.obj\nC:\\a\\x.cpp(3): error C1189: #error:  planted\nbuild failed\n"
            return good(command)
        result, commands, out = remote_run(answer)
        self.assertEqual(result["steps"]["build/windows"]["state"], "fail")
        self.assertIn("error C1189", result["steps"]["build/windows"]["detail"])
        self.assertEqual({r["state"] for n, r in result["steps"].items() if n != "build/windows"}, {"not-run"})
        self.assertEqual(len(commands), 1)
        self.assertFalse((out / "bins").exists(), "an earlier build's programs are never brought back")

    def test_the_machine_is_not_the_change(self):
        for code, text in ((2, "build not judged: the compiler cache failed twice\n"), (124, "x\n"), (1, "vswhere is not there\n")):
            result, _, _ = remote_run(lambda command: (code, text))
            self.assertEqual(result["steps"]["build/windows"]["state"], "env", (code, text))

    def test_the_units(self):
        result, commands, _ = remote_run(good, android=False)
        self.assertEqual(sorted(result["steps"]), ["build/windows", "unit/game", "unit/rust", "unit/windows"])
        self.assertFalse(any("-Name" in c for c in commands))

        def answer(command):
            if "-Name" in command:
                name, where = command[command.index("-Name") + 1], command[command.index("-Dir") + 1]
                there = {"galaxy_a_tests": "msvc", "game_b_tests": "game"}
                if there.get(name) != pathlib.Path(where).name:
                    return 8, "No tests were found!!!\n"
                return 0, "100% tests passed, 0 tests failed out of 1\n"
            return good(command)
        result, _, _ = remote_run(answer, units=["galaxy_a_tests", "game_b_tests"], android=False)
        self.assertEqual({n: r["state"] for n, r in result["steps"].items()},
                         {"build/windows": "pass", "unit/galaxy_a_tests": "pass", "unit/game_b_tests": "pass"}, result)
        result, _, _ = remote_run(answer, units=["no_such_tests"], android=False)
        self.assertEqual(result["steps"]["unit/no_such_tests"]["state"], "fail")

    def test_a_failing_unit(self):
        def answer(command):
            if "ctest.ps1" in " ".join(command):
                return 8, "50% tests passed, 1 tests failed out of 2\n\t  2 - galaxy_a_tests (Failed)\n"
            return good(command)
        result, _, _ = remote_run(answer, android=False)
        self.assertEqual(result["steps"]["unit/windows"]["state"], "fail")
        self.assertIn("galaxy_a_tests", result["steps"]["unit/windows"]["detail"])

    def test_the_test_app(self):
        _, commands, _ = remote_run(good)
        apk = next(c for c in commands if "build_apk.ps1" in " ".join(c))
        self.assertEqual(apk[apk.index("-ReleaseKey") + 1], "")
        self.assertIn("-Debuggable", apk)
        self.assertIn("-Harness", apk)
        for kw in (dict(apk=False), dict(jvm=None), dict(jvm=(30, 1))):
            result, _, out = remote_run(good, **kw)
            self.assertEqual(result["steps"]["build/android"]["state"], "fail", kw)
            self.assertFalse((out / "android" / "Nebula.apk").exists(), kw)

    def test_a_stop_ends_the_step(self):
        t = folder()
        stop, mark = t / "stop", t / "child-ran-on"
        child = ("import subprocess,sys,time; subprocess.run([sys.executable,'-c',"
                 "'import time,pathlib; time.sleep(6); pathlib.Path(\"%s\").write_text(\"x\")']); time.sleep(30)" % mark.as_posix())
        threading.Timer(1.0, lambda: stop.write_text("stop", encoding="utf-8")).start()
        started = time.time()
        code = icarus_writer.run_stoppable([sys.executable, "-c", child], t / "log", 60, stop=stop)
        self.assertEqual(code, icarus_writer.STOPPED)
        self.assertLess(time.time() - started, 20)
        time.sleep(7)
        self.assertFalse(mark.exists(), "the program's child ran on")
        result, commands, _ = remote_run(good, stop=stop)
        self.assertEqual(commands, [])
        self.assertFalse(result["complete"])


class TheResultComesBack(unittest.TestCase):
    def test_one_archive_unpacked_into_the_folder(self):
        t = pathlib.Path(tempfile.mkdtemp())
        self.addCleanup(shutil.rmtree, t, True)
        there, out, scratch = t / "there", t / "out", t / "scratch"
        for d in (there / "bins" / "D3D12", out, scratch):
            d.mkdir(parents=True)
        (there / "result.json").write_text("{}", encoding="utf-8")
        (there / "bins" / "D3D12" / "a.bin").write_bytes(b"a")
        (there / "session.log").write_text("log", encoding="utf-8")
        calls = []

        class Ssh:
            host = "icarus"

            def powershell(self, script, timeout=60):
                calls.append(script)
                return 0, ""

            def call(self, command, timeout, env=None, cwd=None):
                calls.append(command[-2])
                if command[-2].endswith("out.tar"):
                    with tarfile.open(command[-1], "w") as packed:
                        packed.add(there / "result.json", "./result.json")
                        packed.add(there / "bins", "./bins")
                else:
                    shutil.copy(there / "session.log", command[-1])
                return 0, ""
        remote = icarus_writer.Remote(scratch)
        remote.ssh = Ssh()
        with mock.patch.object(icarus_writer.subprocess, "run"):
            remote.fetch("run-1", out)
        self.assertEqual((out / "bins" / "D3D12" / "a.bin").read_bytes(), b"a")
        self.assertEqual((out / "result.json").read_text(encoding="utf-8"), "{}")
        self.assertEqual((out / "session.log").read_text(encoding="utf-8"), "log")
        self.assertFalse((scratch / "out.tar").exists())
        self.assertIn("tar.exe -cf", calls[0])
        self.assertIn("out.tar", calls[-1], "the archive there is removed with the programs")
        self.assertEqual(len([c for c in calls if c.startswith("icarus:")]), 2, "two files cross the network: %s" % calls)


class TheApk(unittest.TestCase):
    def test_signed_with_this_pcs_debug_key(self):
        command = icarus_writer.sign_command("java", "apksigner.jar", "debug.keystore", "x.apk")
        self.assertEqual(command[:4], ["java", "-jar", "apksigner.jar", "sign"])
        self.assertEqual((command[command.index("--ks") + 1], command[-1]), ("debug.keystore", "x.apk"))
        self.assertNotIn("release", " ".join(command))

    def test_a_signature_that_fails(self):
        w = World()
        self.assertEqual(w.run(FakeIcarus(), sign=lambda apk: "planted: no key"), 2, w.text())
        self.assertIn("planted: no key", w.text())
        self.assertFalse((w.out / "android" / "Nebula.apk").exists())
        self.assertTrue((w.out / "android" / "Nebula-not-signed-here.apk").is_file())


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("--work")
    given, rest = parser.parse_known_args()
    if given.work:
        WORK = given.work
        pathlib.Path(WORK).mkdir(parents=True, exist_ok=True)
    unittest.main(argv=[sys.argv[0], *rest], verbosity=2)
