"""owner_session_test.py: a person playing on this PC has the graphics card before every scheduled job (Revision 3, P0): no `gpu` lease,
gate lock or harness game starts inside the owner's session, a running one stands still and is never ended, and the CPU and the other
machines go on. On folders of its own, with real processes.

    python -X utf8 -I tools/fleet/tests/owner_session_test.py [TestCase.name ...]

Environment: NEBULA_OWNER_TEST_GAME, a built Nebula.exe for the renamed-program case (default C:/NebulaWork/duo1/rc-bin/Nebula.exe;
the case is skipped when there is none).
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import time
import unittest

HERE = pathlib.Path(__file__).resolve().parent
FLEET = HERE.parent
GATE = FLEET.parent / "gate"
sys.path[:0] = [str(FLEET), str(GATE)]
import gate  # noqa: E402
import interactive  # noqa: E402
import leases  # noqa: E402
import lockholder  # noqa: E402
import owner_play  # noqa: E402
import yielding  # noqa: E402

os.environ["NEBULA_SELF_TEST"] = "1"
PY = [sys.executable, "-X", "utf8", "-I"]
GAME = pathlib.Path(os.environ.get("NEBULA_OWNER_TEST_GAME", "C:/NebulaWork/duo1/rc-bin/Nebula.exe"))
# A stand-in for a scheduled card job: it adds a line to a file every 50 ms, `seconds` * 20 lines in all (counted, so that a pause does
# not use them up), and ends with 0.
TICKER = "import sys,time\np=sys.argv[1]\nfor _ in range(int(float(sys.argv[2])*20)):\n open(p,'a').write('x\\n');time.sleep(0.05)\n"
# A stand-in for the owner's game: it runs until a file appears.
PLAYER = "import os,sys,time\nwhile not os.path.exists(sys.argv[1]):\n time.sleep(0.05)\n"


def wait_for(what, seconds=20.0):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        got = what()
        if got:
            return got
        time.sleep(0.02)
    raise AssertionError("it did not happen in %g s" % seconds)


def lines(path):
    try:
        return len(pathlib.Path(path).read_text().splitlines())
    except OSError:
        return 0


class Base(unittest.TestCase):
    def setUp(self):
        self.root = pathlib.Path(tempfile.mkdtemp(prefix="owner-test-"))
        self.addCleanup(shutil.rmtree, self.root, True)
        self.plan = self.root / "plan"
        for folder in (self.plan, self.root / "orchestrator" / "locks"):
            folder.mkdir(parents=True)
        self.places = leases.Places(self.plan, self.root / "orchestrator", self.root / "state")
        self.env = dict(os.environ, NEBULA_FLEET_TEST_ROOT=str(self.root), NEBULA_SELF_TEST="1")
        interactive._kept.clear()

    def reserve(self, **facts):
        lock = interactive.reservation_path(self.plan)
        lock.mkdir()
        base = {"launcher_pid": os.getpid(), "launcher_since": lockholder.process_started(os.getpid()), "program": "Nebula.exe",
                "game_pid": 1234, "renewed": time.time()}
        base.update(facts)
        interactive.write_reservation(self.plan, base)
        return lock

    def owner(self, *command, wait="1"):
        """owner_play.py with a stand-in game that ends when `stop` appears: (process, stop file)."""
        stop = self.root / ("stop-%d" % time.time_ns())
        script = self.root / "player.py"
        script.write_text(PLAYER)
        p = subprocess.Popen([*PY, str(FLEET / "owner_play.py"), "--plan", str(self.plan), "--wait", wait, "--", *PY, str(script),
                              str(stop)], env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)
        self.addCleanup(lambda: (stop.write_text("") if not stop.exists() else None, p.wait(30)))
        wait_for(lambda: (interactive.read_reservation(self.plan) or {}).get("game_pid"))
        return p, stop

    def fleet_job(self, counter, seconds, resources=("gpu",), task="job"):
        script = self.root / "ticker.py"
        script.write_text(TICKER)
        return subprocess.Popen([*PY, str(FLEET / "fleet.py"), "run", "--agent", "2", "--resources", *resources, "--task-id", task,
                                 "--class", "normal", "--estimate", "30", "--limit", "120", "--", *PY, str(script), str(counter),
                                 str(seconds)], env=self.env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT, text=True)


class Reservation(Base):
    def test_none_holds_nothing(self):
        self.assertIsNone(interactive.reservation(self.plan))

    def test_live_renewed_reservation_holds(self):
        self.reserve()
        self.assertIn("owner's session", interactive.reservation(self.plan))

    def test_not_renewed_holds_nothing(self):
        self.reserve(renewed=time.time() - interactive.STALE - 1)
        self.assertIsNone(interactive.reservation(self.plan))

    def test_launcher_gone_holds_nothing(self):
        dead = subprocess.Popen([*PY, "-c", "pass"])
        dead.wait()
        self.reserve(launcher_pid=dead.pid, launcher_since=None)
        self.assertIsNone(interactive.reservation(self.plan))

    def test_number_given_again_holds_nothing(self):
        self.reserve(launcher_since=lockholder.process_started(os.getpid()) - 1000)
        self.assertIsNone(interactive.reservation(self.plan))

    def test_folder_being_written_holds_briefly(self):
        lock = interactive.reservation_path(self.plan)
        lock.mkdir()
        self.assertIn("being made", interactive.reservation(self.plan))
        old = time.time() - interactive.STALE - 5
        os.utime(lock, (old, old))
        self.assertIsNone(interactive.reservation(self.plan))

    def test_second_launcher_refused_and_first_untouched(self):
        self.reserve()
        before = (interactive.reservation_path(self.plan) / "holder.json").read_bytes()
        why = owner_play.Reservation(self.plan, "other.exe").take()
        self.assertIn("owner's session", why)
        self.assertEqual(before, (interactive.reservation_path(self.plan) / "holder.json").read_bytes())

    def test_stale_reservation_is_replaced(self):
        self.reserve(renewed=0)
        r = owner_play.Reservation(self.plan, "Nebula.exe")
        self.assertEqual("", r.take())
        self.assertIn("owner's session", interactive.reservation(self.plan))
        r.drop()
        self.assertFalse(interactive.reservation_path(self.plan).exists())

    def test_scan_off_in_self_test_and_on_live_plan_only(self):
        found = []
        interactive.owner_session(self.plan, games=lambda plan, exclude: found.append(plan) or [])
        self.assertEqual([], found, "a test plan folder never scans this PC's games")
        self.assertTrue(interactive.live_plan(interactive.PLAN))
        self.assertFalse(interactive.live_plan(self.plan))


class Games(Base):
    """Which running programs count as a person's game."""

    def facts(self, shown=(10, 11, 12, 13), scheduled=()):
        rows = [(10, "Nebula.exe"), (11, "renamed.exe"), (12, "notepad.exe"), (13, "NebulaVk.exe"), (14, "Nebula.exe")]
        names = {10: "nebula.exe", 11: "nebula.exe", 12: "notepad.exe", 13: "nebulavk.exe", 14: "nebula.exe"}
        holder = self.plan / "gate.lock"
        if scheduled:
            holder.mkdir()
            (holder / "holder.txt").write_text("gate run pid 500\n")
        interactive._names.clear()
        return dict(processes=rows, windows=lambda: set(shown), tree=lambda roots: set(roots) | set(scheduled),
                    game=lambda pid, name: interactive.is_game(pid, name, started=lambda p: 1, image=lambda p: "x%d" % p,
                                                                original=lambda path: names[int(path[1:])]))

    def test_visible_games_count_renamed_too(self):
        self.assertEqual([10, 11, 13], [p for p, _ in interactive.unscheduled_games(self.plan, **self.facts())])

    def test_hidden_game_does_not_count(self):
        self.assertEqual([], interactive.unscheduled_games(self.plan, **self.facts(shown=(12,))))

    def test_scheduled_games_do_not_count(self):
        self.assertEqual([11], [p for p, _ in interactive.unscheduled_games(self.plan, **self.facts(scheduled=(10, 13)))])

    def test_callers_own_game_does_not_count(self):
        self.assertEqual([13], [p for p, _ in interactive.unscheduled_games(self.plan, exclude=(10, 11), **self.facts())])

    def test_unreadable_desktop_or_processes_is_not_free(self):
        f = self.facts()
        self.assertIsNone(interactive.unscheduled_games(self.plan, **dict(f, windows=lambda: None)))

    def test_unreadable_program_judged_by_its_name(self):
        interactive._names.clear()
        self.assertTrue(interactive.is_game(5, "NebulaD11.exe", started=lambda p: 1, image=lambda p: None))
        self.assertFalse(interactive.is_game(6, "tool.exe", started=lambda p: 1, image=lambda p: None))

    def test_reused_number_read_again(self):
        interactive._names.clear()
        names = iter(["nebula.exe", "notepad.exe"])
        starts = iter([1, 2])
        args = dict(image=lambda p: "x", original=lambda path: next(names))
        self.assertTrue(interactive.is_game(7, "a.exe", started=lambda p: next(starts), **args))
        self.assertFalse(interactive.is_game(7, "a.exe", started=lambda p: next(starts), **args))

    def test_callers_own_processes_asked_only_when_games_are_looked_at(self):
        asked = []
        interactive.owner_session(self.plan, exclude=lambda: asked.append(1) or (5,), scan=False)
        self.assertEqual([], asked)
        seen = []
        interactive.owner_session(self.plan, exclude=lambda: asked.append(1) or (5,), scan=True,
                                  games=lambda plan, exclude: seen.append(exclude) or [])
        self.assertEqual([(5,)], seen)

    def test_session_names_the_game(self):
        why = interactive.owner_session(self.plan, scan=True, games=lambda plan, exclude: [(11, "renamed.exe"), (13, "NebulaVk.exe")])
        self.assertIn("renamed.exe pid 11", why)
        self.assertIn("1 more", why)

    @unittest.skipUnless(os.name == "nt" and GAME.is_file(), "no built Nebula.exe on this PC")
    def test_real_program_renamed_is_still_nebula(self):
        copy = self.root / "SomethingElse.exe"
        shutil.copyfile(GAME, copy)
        self.assertEqual("nebula.exe", interactive.original_filename(str(copy)))
        self.assertNotIn(interactive.original_filename(sys.executable), interactive.GAMES)


class Grants(Base):
    """No scheduled card lock is granted inside a session; the other machines are."""

    def request(self, resources, why):
        return leases.Request(self.places, resources, 2, "t", "normal", estimate=5, sleep=lambda s: time.sleep(0.01), say=lambda t: None,
                              owner=lambda: why[0])

    def test_gpu_not_granted_while_held_then_granted(self):
        why = ["the owner's session"]
        r = self.request(["gpu"], why)
        self.assertFalse(r.acquire(wait=0.3))
        self.assertIn("kept for the owner's session", r.blocked)
        self.assertFalse(self.places.locks("gpu")[0].exists(), "nothing was taken")
        why[0] = ""
        r = self.request(["gpu"], why)
        self.assertTrue(r.acquire(wait=5))
        r.release()

    def test_other_machines_go_on(self):
        r = self.request(["build"], ["the owner's session"])
        self.assertTrue(r.acquire(wait=5))
        r.release()

    def test_gpu_with_another_machine_takes_neither(self):
        r = self.request(["build", "gpu"], ["the owner's session"])
        self.assertFalse(r.acquire(wait=0.3))
        self.assertFalse(self.places.locks("build")[0].exists())

    def test_gate_lock_not_taken_inside_a_session(self):
        lock = self.plan / "gate.lock"
        held = gate.take_gate_lock(lock, "gate of x pid %d" % os.getpid(), 0, "", "Agent 2", owner=lambda: "the owner's session")
        self.assertIn("kept for the owner's session", held)
        self.assertFalse(lock.exists())
        self.assertIsNone(gate.take_gate_lock(lock, "gate of x pid %d" % os.getpid(), 0, "", "Agent 2", owner=lambda: ""))
        self.assertFalse(list((lock.parent / "gate.lock.queue").glob("*")) if (lock.parent / "gate.lock.queue").exists() else [])

    def test_gate_lock_default_reads_the_reservation(self):
        self.reserve()
        held = gate.take_gate_lock(self.plan / "gate.lock", "gate of x pid %d" % os.getpid(), 0, "", "Agent 2")
        self.assertIn("kept for", held)

    def test_harness_pause_holds_for_a_session(self):
        p = yielding.Pause(None, session=lambda: "the owner's session")
        self.assertEqual("the owner's session", p.held())
        self.assertIsNone(yielding.Pause(None, session=lambda: "").held())


class Live(Base):
    """Real processes: the owner's launcher against fleet.py runs."""

    def test_no_job_starts_inside_a_session(self):
        p, stop = self.owner()
        counter = self.root / "count.txt"
        job = self.fleet_job(counter, 0.5)
        time.sleep(4.0)
        self.assertEqual(0, lines(counter), "a scheduled gpu job ran inside the owner's session")
        self.assertIsNone(job.poll())
        stop.write_text("")
        self.assertEqual(0, p.wait(30))
        self.assertFalse(interactive.reservation_path(self.plan).exists(), "the reservation went with the game")
        out = job.communicate(timeout=60)[0]
        self.assertEqual(0, job.returncode, out)
        self.assertGreater(lines(counter), 0)
        self.assertIn("kept for", out)

    def test_running_job_stands_still_and_is_not_ended(self):
        counter = self.root / "count.txt"
        job = self.fleet_job(counter, 6.0)
        wait_for(lambda: lines(counter) > 5)
        p, stop = self.owner()
        time.sleep(2.5)                     # the job notices within about two seconds
        first = lines(counter)
        time.sleep(3.0)
        self.assertEqual(first, lines(counter), "the job went on inside the owner's session")
        self.assertIsNone(job.poll(), "the job was ended")
        stop.write_text("")
        self.assertEqual(0, p.wait(30))
        out = job.communicate(timeout=90)[0]
        self.assertEqual(0, job.returncode, out)
        self.assertGreater(lines(counter), first, "the job went on after the session")
        record = json.loads(sorted((self.root / "state" / "attempts").glob("*/attempt.json"))[-1].read_text())
        self.assertGreater(record["spans"].get("yielded_s", 0), 2.0)

    def test_cpu_job_runs_inside_a_session(self):
        p, stop = self.owner()
        counter = self.root / "count.txt"
        job = self.fleet_job(counter, 0.5, resources=("build",))
        out = job.communicate(timeout=60)[0]
        self.assertEqual(0, job.returncode, out)
        self.assertGreater(lines(counter), 0)
        self.assertIsNone(p.poll(), "the owner's game was ended")

    def test_owner_game_never_ended_by_a_waiting_job(self):
        p, stop = self.owner()
        counter = self.root / "count.txt"
        job = self.fleet_job(counter, 0.5)
        time.sleep(3.0)
        self.assertIsNone(p.poll())
        facts = interactive.read_reservation(self.plan)
        self.assertTrue(interactive.process_alive(facts["game_pid"]))
        time.sleep(interactive.RENEW + 1.5)
        self.assertGreater(interactive.read_reservation(self.plan)["renewed"], facts["renewed"], "the reservation is renewed while the game runs")
        stop.write_text("")
        p.wait(30)
        job.communicate(timeout=60)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]], verbosity=2)      # the gate gives every self-test --work
