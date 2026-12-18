"""fleet_test.py: tools/fleet's leases on folders of its own, with real processes: one owner at a time beside the older tools, the order,
and what a crash, a hang, a full drive, a half-written holder or a lost connection leaves behind.

    python -X utf8 -I tools/fleet/tests/fleet_test.py [TestCase.name ...]
"""
import errno
import io
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import threading
import time
import types
import unittest

HERE = pathlib.Path(__file__).resolve().parent
FLEET = HERE.parent
sys.path[:0] = [str(FLEET), str(FLEET.parent / "gate")]
import fleet  # noqa: E402
import hosts  # noqa: E402
import leases  # noqa: E402
import lockholder  # noqa: E402
import winproc  # noqa: E402

os.environ["NEBULA_SELF_TEST"] = "1"            # the same on a day when the background mode is on (background.py)
PY = [sys.executable, "-X", "utf8", "-I"]
OLD = pathlib.Path("D:/NebulaWork/v2-overhaul/orchestrator/orchestrator.py")     # the historical controller, read only
# One job of the contended machine: it owns a file nobody else may have made, and says when two had it at once.
CRITICAL = ("import os,sys,time\np=sys.argv[1]\ntry:\n f=os.open(p,os.O_CREAT|os.O_EXCL)\nexcept FileExistsError:\n print('OVERLAP');raise SystemExit(9)\n"
            "time.sleep(0.03)\nos.close(f);os.unlink(p)\nopen(p+'.count','a').write('x\\n')\n")


def wait_for(what, seconds=20.0):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        got = what()
        if got:
            return got
        time.sleep(0.02)
    raise AssertionError("it did not happen in %g s" % seconds)


class Base(unittest.TestCase):
    def setUp(self):
        self.root = pathlib.Path(tempfile.mkdtemp(prefix="fleet-test-"))
        self.addCleanup(shutil.rmtree, self.root, True)
        self.places = leases.Places(self.root / "plan", self.root / "orchestrator", self.root / "state")
        for folder in (self.root / "plan", self.root / "orchestrator" / "locks"):
            folder.mkdir(parents=True)
        self.env = dict(os.environ, NEBULA_FLEET_TEST_ROOT=str(self.root), NEBULA_SELF_TEST="1")
        self.env.pop("NEBULA_FLEET_RESOURCES", None)
        self.gpu = self.places.locks("gpu")[0]

    def command(self, *job, resources=("gpu",), agent=1, kind="check", more=()):
        return [*PY, str(FLEET / "fleet.py"), "run", "--agent", str(agent), "--resources", *resources, "--task-id", "t%s" % agent,
                "--class", kind, "--estimate", "1", *more, "--", *job]

    def go(self, *job, **options):
        return subprocess.run(self.command(*job, **options), env=self.env, capture_output=True, text=True, timeout=120)

    def start(self, *job, **options):
        p = subprocess.Popen(self.command(*job, **options), env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)

        def end():
            if p.poll() is None:
                p.kill()
            p.wait()
            p.stdout.close()
        self.addCleanup(end)
        return p

    def records(self):
        return [json.loads(p.read_text(encoding="utf-8")) for p in sorted((self.root / "state" / "attempts").glob("*/attempt.json"))]

    def request(self, resources=("gpu",), kind="check", agent=1, **options):
        options.setdefault("say", lambda text: None)
        return leases.Request(self.places, resources, agent, "t", kind, **options)

    def args(self, *job, **more):
        out = dict(agent=1, resources=["gpu"], task_id="t", kind="check", estimate=1.0, limit=30.0, stall=0.0, progress=[], wait=10.0, on=None,
                   cwd="", command=["--", *job])
        out.update(more)
        return types.SimpleNamespace(**out)

    def nothing_held(self):
        left = [str(p.relative_to(self.root)) for p in [*(self.root / "plan").iterdir(), *(self.root / "orchestrator" / "locks").iterdir()]
                if not p.name.endswith((".queue", ".recover"))]        # the file that recoveries lock stays
        left += [str(p) for p in self.root.glob("**/*.queue/*")]
        self.assertEqual(left, [])


class Exclusion(Base):
    def test_one_at_a_time_beside_the_gate_and_the_old_controller(self):
        mark = str(self.root / "critical")
        gate_worker = ("import os,subprocess,sys\nsys.path.insert(0,sys.argv[1])\nimport gate,lockholder\n"
                       "for n in range(6):\n h='main gate %d %s'%(n,lockholder.named())\n"
                       " assert gate.take_gate_lock(sys.argv[2],h,5,'','t',poll=0.05) is None\n"
                       " r=subprocess.run([sys.executable,'-c',sys.argv[3],sys.argv[4]]).returncode\n"
                       " gate.free_gate_lock(sys.argv[2],h,'','t','')\n if r: raise SystemExit(r)\n")
        own_worker = ("import subprocess,sys\nfor n in range(6):\n r=subprocess.run(sys.argv[1:]).returncode\n if r: raise SystemExit(r)\n")
        runs = [subprocess.Popen([*PY, "-c", own_worker, *self.command(*PY, "-c", CRITICAL, mark, agent=a, kind=k)], env=self.env)
                for a, k in ((1, "check"), (2, "normal"), (3, "blocker"), (4, "long"))]
        runs += [subprocess.Popen([*PY, "-c", gate_worker, str(FLEET.parent / "gate"), str(self.gpu), CRITICAL, mark], env=self.env) for _ in range(2)]
        expected = 36
        if OLD.exists():
            old = [*PY, str(OLD), "--root", str(self.root / "orchestrator"), "run-with-lock", "--gate-lock", str(self.gpu), "--agent", "9",
                   "--resources", "gpu", "--poll", "0.05", "--timeout", "100", "--", *PY, "-c", CRITICAL, mark]
            probe = subprocess.run([*PY, str(OLD), "run-with-lock", "--help"], capture_output=True, text=True).stdout
            if "--gate-lock" in probe:
                runs.append(subprocess.Popen([*PY, "-c", own_worker, *old], env=self.env))
                expected += 6
        codes = [r.wait(timeout=180) for r in runs]
        self.assertEqual(codes, [0] * len(runs))
        self.assertEqual(len(pathlib.Path(mark + ".count").read_text().splitlines()), expected)
        self.nothing_held()

    def test_a_reader_never_stops_the_owner_from_deleting(self):
        import threading
        lock, stop = self.root / "plan" / "read.lock", threading.Event()
        entry = leases.queue_folder(lock) / ("0-1-%d.txt" % os.getpid())

        def look():
            while not stop.is_set():
                leases.read(lock)
                [w.about() for w in leases.waiters(lock)]
        readers = [threading.Thread(target=look) for _ in range(4)]
        [r.start() for r in readers]
        try:
            for _ in range(400):
                entry.parent.mkdir(exist_ok=True)
                lock.mkdir()
                for path in (lock / "holder.txt", entry):
                    path.write_text("by hand")
                (lock / "holder.txt").unlink()
                entry.unlink()
                lock.rmdir()
        finally:
            stop.set()
            [r.join() for r in readers]
        entry.parent.rmdir()

    def test_the_tablet_is_one_machine_by_either_name(self):
        for lock in self.places.locks("tablet"):
            lock.mkdir()
            self.assertEqual(self.go(*PY, "-c", "1", resources=("tablet",), more=("--wait", "1")).returncode, fleet.BUSY)
            self.assertEqual([p for p in self.places.locks("tablet") if p.exists()], [lock])
            lock.rmdir()
        ours = self.request(("tablet",))
        self.assertTrue(ours.acquire(5))
        import gate
        self.assertIsNotNone(gate.take_device_lock(str(self.places.locks("tablet")[0]), "the gate"))
        self.assertTrue(all(lock.is_dir() for lock in self.places.locks("tablet")))
        self.assertEqual(ours.release(), [])

    def test_a_tool_that_takes_the_lock_itself_is_refused(self):
        for job in (["python", "tools/gate/gate.py", "--main"], ["x.py", "--gate-lock", "y"], ["x.py", "--gate-lock=y"]):
            self.assertIn("itself", self.go(*job).stderr)
        self.assertIn("without /c", self.go("cmd.exe", "C:/d", "C:/", "x.bat").stderr)
        self.assertEqual(fleet.own_lock(("gpu",), ["cmd.exe", "/d", "/c", "x.bat"]), "")
        self.env["NEBULA_FLEET_RESOURCES"] = "gpu"
        self.assertIn("already holds", self.go(*PY, "-c", "1").stderr)
        self.nothing_held()


class Order(Base):
    def times(self, entries):
        """The order in which waiters stand, each (name, kind, asked)."""
        for name, kind, asked in entries:
            r = self.request(kind=kind, agent=name, clock=lambda asked=asked: 1000.0 + asked)
            r.enter()
        return [w.about()[1]["agent"] for w in leases.waiters(self.gpu)]

    def test_short_work_passes_long_work_and_long_work_is_never_passed_for_ever(self):
        self.assertEqual(self.times([("long", "long", 0), ("normal", "normal", 1), ("check", "check", 2), ("blocker", "blocker", 3),
                                     ("late", "blocker", 2701)]), ["blocker", "check", "normal", "long", "late"])

    def test_the_card_is_not_given_to_one_who_would_wait_for_the_quiet_machine(self):
        quiet = self.places.locks("quiet")[0]
        owner = self.start(*PY, "-c", "import time;time.sleep(60)", resources=("quiet",), agent=8)
        wait_for(quiet.exists)
        game = self.request(agent=2)
        self.assertFalse(game.acquire(0.6))
        self.assertIn("kept so while the quiet machine", game.blocked)
        self.assertFalse(self.gpu.exists())
        owner.kill()
        both = self.request(("gpu", "quiet"), agent=3)
        self.assertTrue(both.acquire(5), "the measure itself takes both")
        both.release()
        quiet.mkdir()
        (quiet / "holder.txt").write_text("a measure since 1 pid 999999")
        self.assertTrue(self.request(agent=2).acquire(5), "a dead measure is no measure")
        self.assertFalse(quiet.exists())

    def test_one_compile_at_a_time_beside_games_and_never_beside_a_measure(self):
        first = self.request(("build",), agent=1)
        self.assertTrue(first.acquire(5))
        self.assertFalse(self.request(("build",), agent=2).acquire(0.6))
        game = self.request(agent=3)
        self.assertTrue(game.acquire(5), "the card is free while another compiles")
        self.assertEqual((game.release(), first.release()), ([], []))
        self.start(*PY, "-c", "import time;time.sleep(60)", resources=("quiet",), agent=8)
        wait_for(self.places.locks("quiet")[0].exists)
        late = self.request(("build",), agent=4)
        self.assertFalse(late.acquire(0.6))
        self.assertIn("build: free, and kept so", late.blocked)

    def test_a_measure_gets_the_card_for_the_game_it_starts(self):
        """The measure holds `quiet`, another waits for the card, then the measure asks for the card for its own game."""
        quiet = self.places.locks("quiet")[0]
        go = self.root / "go"
        measure = ("import os,sys,subprocess,time,pathlib\nwhile not pathlib.Path(%r).exists(): time.sleep(.05)\nos.environ.pop('NEBULA_FLEET_RESOURCES',None)\n"
                   "sys.exit(subprocess.run(%r).returncode)" % (str(go), self.command(*PY, "-c", "print('played')", agent=9, more=("--wait", "8"))))
        owner = self.start(*PY, "-c", measure, resources=("quiet",), agent=8)
        wait_for(quiet.exists)
        waits = self.request(agent=2, estimate=1)
        other = threading.Thread(target=waits.acquire, args=(40,))
        other.start()
        wait_for(lambda: waits.blocked)
        self.assertEqual(leases.waiters(self.gpu), [], "who waits for the measure keeps nobody from the card, gate.py neither")
        go.write_text("")
        self.assertEqual((owner.wait(30), waits.granted is None or waits.granted > time.time() - 5), (0, True))
        other.join(30)
        self.assertIsNotNone(waits.granted)
        waits.release()
        self.nothing_held()

    def test_an_estimate_is_a_time(self):
        for bad in (-600, float("inf"), float("nan")):
            self.assertRaises(ValueError, self.request, estimate=bad)

    def test_the_shorter_goes_first_among_its_like(self):
        for name, estimate, asked in (("minute", 60, 0), ("ten", 10, 50), ("late", 10, 101), ("no check", 150, 1)):
            self.request(kind="check", agent=name, estimate=estimate, clock=lambda asked=asked: 1000.0 + asked).enter()
        self.assertEqual([w.about()[1]["agent"] for w in leases.waiters(self.gpu)], ["ten", "minute", "late", "no check"])
        self.assertEqual(leases.waiters(self.gpu)[-1].about()[1]["class"], "normal")

    def test_a_landing_goes_first_and_the_gate_reads_our_place(self):
        import gate
        ours = self.request(kind="blocker")
        ours.enter()
        folder = gate.queue_folder(self.gpu)
        (folder / ("0-%d-%d.txt" % (9e12, os.getpid()))).write_text("main gate x pid %d\n" % os.getpid())
        self.assertEqual([e[0] for e in gate.queue_order(self.gpu, winproc.alive)], [0, 1])
        self.assertFalse(ours.first())
        self.assertIn("main gate x", ours.blocked)

    def test_a_free_lock_is_not_taken_past_a_waiter(self):
        first = self.request(agent=1)
        first.enter()
        second = self.request(agent=2)
        self.assertFalse(second.acquire(0.6))
        first.leave()
        self.assertTrue(second.acquire(5))
        second.release()

    def test_two_requests_for_the_same_two_machines_both_end(self):
        done = []

        def many(resources):
            for _ in range(8):
                r = self.request(resources)
                self.assertTrue(r.acquire(60))
                self.assertEqual(r.release(), [])
            done.append(resources)
        threads = [threading.Thread(target=many, args=(r,)) for r in (("gpu", "tablet"), ("tablet", "gpu"), ("gpu",), ("tablet", "linux"))]
        for t in threads:
            t.start()
        for t in threads:
            t.join(90)
        self.assertEqual(len(done), 4)
        self.nothing_held()

    def test_a_request_that_waits_for_its_other_machine_does_not_keep_this_one_idle(self):
        owner = self.request(("linux",), agent=8, estimate=500)
        self.assertTrue(owner.acquire(5))
        both = self.request(("linux", "tablet"), agent=1, estimate=5)
        both.enter()
        short, long = self.request(("tablet",), agent=2, estimate=20), self.request(("tablet",), agent=3, estimate=300)
        self.assertFalse(long.acquire(0.6), "long work does not pass")
        self.assertTrue(short.acquire(5), "short work does")
        self.assertFalse(both.first() and both.take())
        short.release()
        self.assertFalse(self.request(("tablet", "linux"), agent=4, estimate=20).acquire(0.6), "one that asks for the same two keeps its place")
        self.assertEqual(owner.release(), [])
        self.assertFalse(self.request(("tablet",), agent=5, estimate=20).acquire(0.6), "its other machine is free: nobody passes")
        self.assertTrue(both.first() and both.take())
        both.leave()
        both.release()
        soon = self.request(("linux",), agent=9, estimate=10)
        self.assertTrue(soon.acquire(5))
        both = self.request(("linux", "tablet"), agent=1, estimate=5)
        both.enter()
        self.assertFalse(self.request(("tablet",), agent=6, estimate=20).acquire(0.6), "its other machine is free before the short job would end")
        both.leave()
        soon.release()
        self.nothing_held()

    def test_a_place_someone_reads_is_still_given_up(self):
        r = self.request()
        r.enter()
        f = open(r.files[0][1])
        threading.Timer(0.4, f.close).start()
        r.leave()
        self.assertEqual(leases.waiters(self.gpu), [])

    def test_no_two_requests_share_a_token(self):
        self.assertEqual(len({self.request().token for _ in range(2000)}), 2000)


class Holders(Base):
    def stands(self, seconds=0.8):
        self.assertFalse(self.request().acquire(seconds))
        self.assertTrue(self.gpu.is_dir())

    def test_a_holder_is_whole_whenever_it_can_be_seen(self):
        bad, stop = [], threading.Event()

        def look():
            while not stop.is_set():
                held = leases.read(self.gpu)
                if held is not None and (not held.whole or held.pid is None or "token" not in held.info):
                    if self.gpu.exists() and leases.read(self.gpu) is not None:
                        bad.append(sorted(p.name for p in self.gpu.glob("*")))
        eyes = [threading.Thread(target=look) for _ in range(3)]
        for t in eyes:
            t.start()
        for _ in range(60):
            r = self.request()
            self.assertTrue(r.acquire(10))
            self.assertEqual(r.release(), [])
        stop.set()
        for t in eyes:
            t.join()
        self.assertEqual(bad, [])

    def test_a_holder_that_cannot_be_read_is_waited_for(self):
        self.gpu.mkdir()
        self.stands()
        (self.gpu / "holder.json").write_text('{"pid": 99')
        self.stands()
        (self.gpu / "holder.txt").write_text("a person took this")
        self.stands()

    def test_a_live_holder_of_every_form_stands(self):
        for name, text in (("holder.txt", "gate x " + lockholder.named()), ("holder.txt", "gate x pid %d" % os.getpid()),
                           ("holder.json", json.dumps({"agent": 2, "pid": os.getpid(), "acquired_at": "2199-01-01T00:00:00Z"}))):
            self.gpu.mkdir()
            (self.gpu / name).write_text(text)
            self.stands()
            shutil.rmtree(self.gpu)

    def test_a_dead_holder_of_every_form_is_recovered(self):
        dead = subprocess.Popen([*PY, "-c", "1"])
        dead.wait()
        me = lockholder.process_started(os.getpid())
        for name, text in (("holder.txt", "gate x pid %d" % dead.pid), ("holder.txt", "gate x since %d pid %d" % ((me or 9999) - 5000, os.getpid())),
                           ("holder.json", json.dumps({"agent": 2, "pid": dead.pid, "acquired_at": "2026-12-01T00:00:00Z"})),
                           ("holder.json", json.dumps({"agent": 2, "pid": os.getpid(), "acquired_at": "2026-01-01T00:00:00Z"}))):
            if os.name != "nt" and str(os.getpid()) in text:
                continue
            self.gpu.mkdir()
            (self.gpu / name).write_text(text)
            r = self.request()
            self.assertTrue(r.acquire(10), text)
            r.release()

    def test_an_access_refusal_is_a_running_process(self):
        if os.name == "nt":
            self.assertTrue(winproc.alive(4))       # System: OpenProcess is refused for an ordinary user
        self.assertFalse(winproc.alive(2 ** 22 + 2))

    def test_what_a_dead_holder_started_keeps_its_lock(self):
        child = ("import subprocess,sys\np=subprocess.Popen([sys.executable,'-c','import time;time.sleep(30)'])\nprint(p.pid,flush=True)\n")
        parent = subprocess.Popen([*PY, "-c", child], stdout=subprocess.PIPE, text=True)
        pid = int(parent.stdout.readline())
        begun = lockholder.process_started(parent.pid)
        parent.wait()
        parent.stdout.close()
        self.gpu.mkdir()
        (self.gpu / "holder.txt").write_text("gate x since %s pid %d" % (begun or 1, parent.pid))
        if os.name == "nt":
            self.stands()
        winproc.end(pid)
        wait_for(lambda: not winproc.alive(pid))
        r = self.request()
        self.assertTrue(r.acquire(10))
        r.release()

    def test_a_lock_that_changed_hands_is_not_freed(self):
        r = self.request()
        self.assertTrue(r.acquire(5))
        shutil.rmtree(self.gpu)
        self.gpu.mkdir()
        (self.gpu / "holder.txt").write_text("another pid %d" % os.getpid())
        self.assertIn("another's", r.release()[0])
        self.assertTrue(self.gpu.is_dir())

    def test_recovery_gives_back_a_lock_taken_in_between(self):
        self.gpu.mkdir()
        (self.gpu / "holder.txt").write_text("dead pid 1")
        old = leases.read(self.gpu)
        (self.gpu / "holder.txt").write_text("alive pid 2")
        self.assertFalse(leases.recover("gpu", self.gpu, old))
        self.assertEqual(leases.read(self.gpu).text, "alive pid 2")

    def test_a_reader_with_the_holder_open_does_not_stop_the_release(self):
        r = self.request()
        self.assertTrue(r.acquire(5))
        f = open(self.gpu / "holder.txt")
        threading.Timer(0.4, f.close).start()
        self.assertEqual(r.release(), [])
        self.nothing_held()


class Crashes(Base):
    def test_a_killed_run_takes_its_game_with_it_and_the_next_one_goes_on(self):
        held = self.start(*PY, "-c", "import os,subprocess,sys,time\np=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'])\n"
                                     "print(os.getpid(),p.pid,flush=True)\ntime.sleep(60)")
        pids = [int(x) for x in held.stdout.readline().split()]
        held.kill()
        began = time.monotonic()
        next_one = self.go(*PY, "-c", "print('mine')")
        self.assertEqual((next_one.returncode, next_one.stdout.strip()), (0, "mine"), next_one.stderr)
        self.assertLess(time.monotonic() - began, 15)
        if os.name == "nt":
            self.assertEqual([p for p in pids if winproc.alive(p)], [])
        self.nothing_held()

    def test_a_killed_waiter_leaves_no_place(self):
        r = self.request()
        self.assertTrue(r.acquire(5))
        waiter = self.start(*PY, "-c", "1")
        wait_for(lambda: leases.waiters(self.gpu))
        waiter.kill()
        waiter.wait()
        self.assertEqual(leases.waiters(self.gpu), [])
        r.release()

    def test_the_limit_ends_the_whole_tree(self):
        r = self.go(*PY, "-c", "import subprocess,sys,time\np=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'])\n"
                               "print(p.pid,flush=True)\ntime.sleep(60)", more=("--limit", "1.5"))
        self.assertEqual(r.returncode, fleet.LIMIT)
        wait_for(lambda: not winproc.alive(int(r.stdout.split()[0])))
        a = self.records()[0]
        self.assertEqual(a["outcome"], "limit")
        self.assertTrue(a["left_running"])
        self.nothing_held()

    def test_a_stall_is_told_from_slow_work(self):
        silent = self.go(*PY, "-c", "import time;time.sleep(30)", more=("--stall", "1"))
        self.assertEqual(silent.returncode, fleet.STALL)
        talks = self.go(*PY, "-c", "import time\nfor n in range(8):\n print(n,flush=True);time.sleep(.3)", more=("--stall", "1"))
        self.assertEqual(talks.returncode, 0, talks.stderr)
        mark = self.root / "frames"
        writes = self.go(*PY, "-c", "import sys,time\nfor n in range(8):\n open(sys.argv[1],'a').write('x');time.sleep(.3)", str(mark),
                         more=("--stall", "1", "--progress", str(mark)))
        self.assertEqual(writes.returncode, 0, writes.stderr)

    def test_what_outlives_the_run_is_ended_before_the_machine_goes_on(self):
        old = fleet.SETTLE
        fleet.SETTLE = 0.3
        self.addCleanup(setattr, fleet, "SETTLE", old)
        out = io.StringIO()
        code = fleet.run(self.args(*PY, "-c", "import subprocess,sys\np=subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'])\nprint(p.pid)"),
                         self.places, out)
        self.assertEqual(code, fleet.LEFT)
        if os.name == "nt":
            self.assertFalse(winproc.alive(int(out.getvalue())))
            self.assertTrue(self.records()[0]["outlived"])

    def test_a_full_drive(self):
        real = fleet.Record.write

        def full(n):
            calls = []

            def write(record):
                calls.append(1)
                if len(calls) > n:
                    raise OSError(errno.ENOSPC, "No space left on device")
                real(record)
            return write
        for n in range(0, 7):
            fleet.Record.write = full(n)
            try:
                code = fleet.run(self.args(*PY, "-c", "raise SystemExit(5)"), self.places, io.StringIO())
            finally:
                fleet.Record.write = real
            self.assertEqual(code, fleet.NO_START if n == 0 else 5)
            self.nothing_held()

    def test_a_full_drive_while_the_lock_is_written(self):
        real = os.fsync

        def full(_):
            raise OSError(errno.ENOSPC, "No space left on device")
        r = self.request()
        os.fsync = full
        try:
            with self.assertRaises(OSError):
                r.acquire(1)
        finally:
            os.fsync = real
        self.nothing_held()

    def test_a_command_that_does_not_exist(self):
        r = self.go("no-such-program-here")
        self.assertEqual(r.returncode, fleet.NO_START)
        self.assertEqual(self.records()[0]["outcome"], "not-started")
        self.nothing_held()

    def test_every_attempt_has_a_folder_of_its_own(self):
        for _ in range(4):
            fleet.run(self.args(*PY, "-c", "1"), self.places, io.StringIO())
        self.assertEqual(len({a["attempt"] for a in self.records()}), 4)
        for a in self.records():
            s = a["spans"]
            self.assertEqual(sorted(s, key=s.get), sorted(s, key=["asked", "granted", "started", "first_output", "ended", "down", "freed"].index))


class LocalHosts(unittest.TestCase):
    """Who logs in where is the local file's (hosts._local), never the repository's: the names stand when there is none."""

    def setUp(self):
        self.saved = {h: dict(v) for h, v in hosts.HOSTS.items() if h != "ipad"}
        self.dir = tempfile.mkdtemp()
        self.addCleanup(shutil.rmtree, self.dir, True)

    def tearDown(self):
        for h, v in self.saved.items():
            hosts.HOSTS[h].clear()
            hosts.HOSTS[h].update(v)
        hosts._found.clear()

    def write(self, value):
        path = os.path.join(self.dir, "hosts.json")
        with open(path, "w", encoding="utf-8") as f:
            f.write(value if isinstance(value, str) else json.dumps(value))
        return path

    def test_the_repository_names_no_one(self):
        for h, v in self.saved.items():
            hosts.HOSTS[h]["address"] = h
            hosts.HOSTS[h].pop("also", None)
        hosts._local(os.path.join(self.dir, "none.json"))
        self.assertEqual({h: hosts.address(h)[0] for h in ("linux", "macos", "icarus", "ipad")},
                         {"linux": "linux", "macos": "macos", "icarus": "icarus", "ipad": "macos"})

    def test_the_local_file_gives_the_address_and_the_fixed_ones(self):
        hosts._local(self.write({"macos": {"address": "a@mac.local", "also": ["10.0.0.9"]}, "icarus": {"address": "b@10.0.0.8"}}))  # release-check: allow
        self.assertEqual(hosts.HOSTS["icarus"]["address"], "b@10.0.0.8")
        self.assertIs(hosts.HOSTS["ipad"], hosts.HOSTS["macos"])
        tried = []

        def connect(at, timeout):
            tried.append(at[0])
            if at[0] != "10.0.0.9":
                raise OSError("no answer")
            return io.BytesIO()
        self.assertEqual(hosts.address("macos", connect), ("a@10.0.0.9", ("-o", "HostKeyAlias=mac.local")))
        self.assertEqual(tried, ["mac.local", "10.0.0.9"])

    def test_an_alias_with_fixed_addresses_has_no_user(self):
        hosts._local(self.write({"macos": {"address": "mac", "also": ["10.0.0.9"]}}))
        self.assertEqual(hosts.address("macos", lambda at, timeout: io.BytesIO()), ("mac", ()))

    def test_a_broken_file_is_an_error(self):
        for value in ('{"macos": ', {"elsewhere": {"address": "x@y"}}, {"linux": {"address": 7}}, {"linux": "x@y"}):
            with self.assertRaises(ValueError, msg=repr(value)):
                hosts._local(self.write(value))


class PowerShell(unittest.TestCase):
    @unittest.skipUnless(os.name == "nt", "PowerShell 5.1 is here")
    def test_what_did_not_run_there_is_no_success(self):
        import base64
        for text, want in (("cmd.exe /c exit 0", 0), ("cmd.exe /c exit 7", 7), ("Write-Output fine", 0), ("no-such-program", 1), ("Set-Location Q:/none", 1),
                           ("Copy-Item Q:/none C:/none", 1), ("Set-Location Q:/none; cmd.exe /c exit 0", 1), ("exit 3", 3), ("throw 'x'", 1)):
            script = hosts.command("icarus", "t", text)[-1].split("-EncodedCommand ")[1].rstrip('"')
            self.assertIn("NEBULA_FLEET_TOKEN='t'", base64.b64decode(script).decode("utf-16-le"))
            got = subprocess.run(["powershell", "-NoProfile", "-NonInteractive", "-EncodedCommand", script], capture_output=True).returncode
            self.assertEqual(got, want, text)


class Batch(Base):
    def batch(self, cases):
        (self.root / "cases.json").write_text(json.dumps(cases))
        args = types.SimpleNamespace(agent=1, resources=["gpu"], task_id="b", cases=str(self.root / "cases.json"),
                                     results=str(self.root / "results.json"), on=None, cwd="")
        code = fleet.batch(args, self.places, io.StringIO())
        return code, {c["id"]: c for c in json.loads((self.root / "results.json").read_text())["cases"]}

    def case(self, name, code=0, inputs=()):
        return {"id": name, "command": [*PY, "-c", "raise SystemExit(%d)" % code], "estimate_s": 1, "limit_s": 20, "inputs": [str(i) for i in inputs]}

    def test_a_case_is_kept_only_when_nothing_changed_and_it_passed(self):
        one, two = self.root / "one", self.root / "two"
        one.write_text("1")
        two.write_text("2")
        cases = [self.case("a", 0, [one]), self.case("b", 3, [one]), self.case("c"), self.case("d", 0, [one, two])]
        code, rows = self.batch(cases)
        self.assertEqual((code, [rows[i]["exit"] for i in "abcd"]), (1, [0, 3, 0, 0]))
        code, rows = self.batch(cases)
        self.assertEqual([rows[i]["kept"] for i in "abcd"], [True, False, False, True])
        two.write_text("2 changed")
        rows = self.batch(cases)[1]
        self.assertEqual([rows[i]["kept"] for i in "ad"], [True, False])
        cases[0]["command"].append("x")
        self.assertFalse(self.batch(cases)[1]["a"]["kept"])
        one.unlink()
        self.assertFalse(self.batch(cases)[1]["a"]["kept"])
        self.assertEqual(self.batch([self.case("c")])[0], 0)
        self.nothing_held()

    def test_a_kept_case_is_the_same_run_in_every_part(self):
        one, two, case = self.root / "one", self.root / "two", {"id": "a", "command": ["x", "t.py"], "inputs": ["t.py"]}
        for folder in (one, two):
            folder.mkdir()
            (folder / "t.py").write_text(folder.name)
        base = dict(cwd=str(one), resources=["linux"], on=None)
        who = lambda c=case, **change: fleet.identity(c, types.SimpleNamespace(**{**base, **change}))  # noqa: E731
        first = who()
        self.assertTrue(first)
        self.assertEqual(first, who())
        (two / "t.py").write_text("one")
        for change in (dict(resources=["tablet"]), dict(on="linux"), dict(cwd=str(two))):
            self.assertNotIn(who(**change), ("", first))
        os.environ["NEBULA_FLEET_TRY"] = "1"
        self.addCleanup(os.environ.pop, "NEBULA_FLEET_TRY")
        self.assertNotIn(who(), ("", first))
        (one / "other.py").write_text("read and not named")
        self.assertEqual(who({**case, "command": ["x", "t.py", "other.py"]}), "")

    def test_the_machine_is_given_up_between_cases(self):
        order = self.root / "order"
        job = lambda name, s: [*PY, "-c", "import sys,time;open(sys.argv[1],'a').write(sys.argv[2]);time.sleep(%g)" % s, str(order), name]  # noqa: E731
        (self.root / "cases.json").write_text(json.dumps([{"id": i, "command": job(i, 1.5), "estimate_s": 2, "limit_s": 20} for i in "ABC"]))
        long = subprocess.Popen([*PY, str(FLEET / "fleet.py"), "batch", "--agent", "2", "--resources", "gpu", "--task-id", "b", "--cases",
                                 str(self.root / "cases.json"), "--results", str(self.root / "results.json")], env=self.env)
        wait_for(lambda: order.exists() and order.read_text() == "A")
        short = self.go(*job("s", 0))
        self.assertEqual((short.returncode, long.wait(60)), (0, 0))
        self.assertEqual(order.read_text(), "AsBC")


class Remote(Base):
    """A job on another machine: here the machine is a function."""

    def play(self, states, code=255, kill="gone"):
        said = iter(states)
        saved = hosts.state, hosts.end, hosts.command
        hosts.state = lambda *a, **k: next(said)
        hosts.end = lambda *a, **k: kill
        hosts.command = lambda host, token, what: [*PY, "-c", "raise SystemExit(%d)" % code]
        try:
            return fleet.run(self.args("sleep 9", resources=["linux"], on="linux"), self.places, io.StringIO())
        finally:
            hosts.state, hosts.end, hosts.command = saved

    def test_a_lost_connection_asks_the_machine(self):
        self.assertEqual(self.play(["gone"]), 255)
        self.nothing_held()
        self.assertEqual(self.play(["running"]), 255)
        self.nothing_held()
        self.assertEqual(self.play([], code=3), 3)

    def test_a_job_that_may_still_run_keeps_the_machine(self):
        for states, kill in ((["unknown"], "gone"), (["running"], "unknown"), (["running"], "running")):
            self.assertEqual(self.play(states, kill=kill), fleet.LOST)
            lock = self.places.locks("linux")[0]
            held = leases.read(lock)
            held.pid, held.since = 2 ** 22 + 2, None          # its wrapper has ended
            for said, word in (("unknown", "unknown"), ("running", "running"), ("gone", "")):
                why = leases.why_not_gone("linux", held, ask=lambda h, t, said=said: said)
                self.assertEqual(bool(why), bool(word))
                self.assertIn(word, why)
            shutil.rmtree(lock)


if __name__ == "__main__":
    unittest.main(argv=[a for a in sys.argv if a != "--work" and sys.argv[sys.argv.index(a) - 1] != "--work"], verbosity=1)      # the gate names a folder
