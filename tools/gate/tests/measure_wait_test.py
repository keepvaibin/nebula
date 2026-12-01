"""measure_wait_test.py: a build or a test run started by hand waits while a speed measure holds measure.lock (tools/gate/measure_wait.py,
build_windows.ps1, luma_test.py run, measure.py take_lock). Planted lock folders, fake clocks; no game, no build.

    python -X utf8 -I tools/gate/tests/measure_wait_test.py

  free_lock_does_not_wait         no lock folder: nothing said, nothing slept
  held_lock_waits_and_says        a lock held by a running process: one line, a look every 10 s, the end of the lock ends the wait
  waits_fifteen_minutes_then_goes_on   a lock that stays: one line at the start, one at the end, 90 looks, `went on`
  ended_holder_does_not_count     a holder.txt "pid N" whose process has ended: no wait (and measure.py takes the lock over)
  holder_without_pid_counts       a holder.txt with no pid: held
  callers_that_never_wait         NEBULA_NO_MEASURE_WAIT set: skipped
  ended_number_is_not_given_again  (Windows) the number of the ended process of the planted dead holders still names that process, so
                                  no script beside this one can be given it
  real_process_check              this process is alive, a process that ended is not
  measure_take_lock_writes_pid    measure.py's lock names the process; a lock of an ended holder is taken over; a live one is refused
  command_line                    measure_wait.py as a program: waits and says it; free: silent
  build_script_waits              build_windows.ps1 (stopped by a Tree that does not exist, right after the wait): says it waits, with a
                                  live holder; not with the gate's variable set, nor with an ended holder
  luma_test_run_waits             luma_test.py run by hand waits; with --device it does not
  phase_lock_is_waited_for        the measure phase's lock beside a free measurement lock: waited for, by the module and the build script
  a_self_test_names_its_lock      inside a self-test with no lock named: the machine's own locks are not looked at
  ctest_script_waits              ctest.ps1 by hand while a measure runs: says it waits and ends with 3, nothing run; not with the gate's
                                  variable set
  guarded_runner_waits            a self-test started by hand through guarded.py: exit 3 and the script not run while a measure runs; run when
                                  the holder has ended, and when the gate's variable is set
  gamedata_make_waits             gamedata.py make by hand: exit 3 while a measure runs
  rust_tests_wait                 plan.py check's Rust tests: not started when the measure outlasts the wait
  icarus_writer_waits             the writer's part on this PC: nothing of it starts while the measure outlasts its wait (NOT JUDGED)
  the_gate_holds_the_phase        gate.py holds the phase's lock while pace/pc and measure/step/pc run and in the pause between them,
                                  frees it after, takes none in a dry or failed run, and leaves a living process's lock alone
Exit 0 when every case holds.
"""
import argparse
import os
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
GATE = HERE.parent
TREE = GATE.parents[1]
sys.path.insert(0, str(GATE))
sys.path.insert(0, str(TREE / "tools" / "measure"))
import measure_wait  # noqa: E402

failed = []


def check(ok, what):
    if not ok:
        failed.append(what)


def ended_process():
    """(the number of a process that has ended, what keeps it) for the planted dead holders: while the Popen object is alive its
    handle is open, and Windows gives the number of a process with an open handle to nobody else."""
    process = subprocess.Popen([sys.executable, "-X", "utf8", "-I", "-c", "pass"])
    process.wait()
    return process.pid, process


def still_named(pid):
    """Windows: whether the number still names a process object (a number that names one is given to no other process)."""
    import ctypes
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = ctypes.c_void_p
    k32.OpenProcess.argtypes = [ctypes.c_uint32, ctypes.c_int, ctypes.c_uint32]
    k32.CloseHandle.argtypes = [ctypes.c_void_p]
    handle = k32.OpenProcess(0x1000, 0, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if handle:
        k32.CloseHandle(handle)
    return bool(handle)


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    counter = [0]

    def plant(text, name=None):
        counter[0] += 1
        lock = work / (name or "lock%d" % counter[0]) / "measure.lock"
        lock.mkdir(parents=True)
        if text is not None:
            (lock / "holder.txt").write_text(text, encoding="utf-8")
        return lock

    class Clock:
        def __init__(self):
            self.now, self.sleeps = 0.0, []

        def time(self):
            return self.now

        def sleep(self, seconds):
            self.sleeps.append(seconds)
            self.now += seconds

    def waiting(lock, alive=lambda pid: True, minutes=15.0, free_after=None, environ=None):
        clock, said = Clock(), []

        def sleep(seconds):
            clock.sleep(seconds)
            if free_after is not None and len(clock.sleeps) >= free_after:
                import shutil
                shutil.rmtree(lock, ignore_errors=True)
        result = measure_wait.wait(lock, minutes, said.append, sleep, clock.time, 10.0, environ or {}, alive)
        return result, clock, said

    # The one ended process of every planted dead holder below.
    ended, keeps_the_number = ended_process()

    # ended_number_is_not_given_again: harness/self plays scripts side by side (mend M-017), and they draw numbers from the table the
    # planted holder's number is from. A number given again makes the planted dead holder a live one (M-026: the build script's check
    # waited on a number that measure.py had just called ended).
    if os.name == "nt":
        check(still_named(ended), "the ended process's number is kept: a script beside this one can be given it, and the planted "
              "dead holder then lives (%d)" % ended)

    # free_lock_does_not_wait
    result, clock, said = waiting(work / "nothing" / "measure.lock")
    check(result == "free" and said == [] and clock.sleeps == [], "no lock: %s %s %s" % (result, said, clock.sleeps))

    # held_lock_waits_and_says
    lock = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid 4242\n")
    result, clock, said = waiting(lock, free_after=3)
    check(result == "waited" and len(said) == 1 and "pid 4242" in said[0] and "speed measure" in said[0] and "15 minutes" in said[0]
          and clock.sleeps == [10.0, 10.0, 10.0], "a held lock: waits, one line, a look every 10 s: %s %s %s" % (result, said, clock.sleeps))

    # waits_fifteen_minutes_then_goes_on
    lock = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid 4242\n")
    result, clock, said = waiting(lock)
    check(result == "went on" and len(said) == 2 and "going on" in said[1] and len(clock.sleeps) == 90 and
          abs(clock.now - 900.0) < 1e-9, "a lock that stays: goes on within 15 minutes: %s %s %d" % (
              result, said, len(clock.sleeps)))
    lock = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid 4242\n")
    result, clock, said = waiting(lock, minutes=0.0)
    check(result == "went on" and clock.sleeps == [], "no minutes: goes on at once")

    # ended_holder_does_not_count
    lock = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid 4242\n")
    result, clock, said = waiting(lock, alive=lambda pid: False)
    check(result == "free" and said == [], "a holder whose process ended: no wait: %s %s" % (result, said))
    lock = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid 4242\n")
    asked = []
    result, clock, said = waiting(lock, alive=lambda pid: asked.append(pid) or False)
    check(asked == [4242], "the process asked about is the one in holder.txt: %s" % asked)

    # holder_without_pid_counts
    for text in ("someone 2026-11-21 00:00:00\n", None, ""):
        lock = plant(text)
        result, clock, said = waiting(lock, alive=lambda pid: False, free_after=1)
        check(result == "waited" and len(said) == 1, "a holder with no pid (%r) counts as held: %s" % (text, result))

    # callers_that_never_wait
    lock = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid 4242\n")
    result, clock, said = waiting(lock, environ={"NEBULA_NO_MEASURE_WAIT": "1"})
    check(result == "skipped" and said == [] and clock.sleeps == [], "the gate's variable: never waits: %s" % result)

    # real_process_check
    check(measure_wait.process_alive(os.getpid()) and not measure_wait.process_alive(ended),
          "this process is alive, one that ended is not (%d)" % ended)

    # measure_take_lock_writes_pid
    import measure
    lock = work / "take" / "measure.lock"
    lock.parent.mkdir(parents=True, exist_ok=True)
    measure.take_lock(lock, "measure.py abc D:/w")
    text = (lock / "holder.txt").read_text(encoding="utf-8")
    check(text.rstrip().endswith("pid %d" % os.getpid()) and text.startswith("measure.py abc D:/w "), "the lock names the process: %r" % text)
    try:
        measure.take_lock(lock, "again")
        check(False, "a lock held by a live process is refused")
    except SystemExit as error:
        check("is held" in str(error) and "pid %d" % os.getpid() in str(error), "refused, the holder said: %s" % error)
    (lock / "holder.txt").write_text("measure.py old D:/w 2026-11-21 00:00:00 pid %d\n" % ended, encoding="utf-8")
    measure.take_lock(lock, "new holder")
    check("new holder" in (lock / "holder.txt").read_text(encoding="utf-8"), "a lock whose holder ended is taken over")

    # command_line
    # What a person starting these by hand has: no gate variable, and not inside a self-test (the gate runs this test inside one).
    env = {k: v for k, v in os.environ.items() if k not in ("NEBULA_NO_MEASURE_WAIT", "NEBULA_SELF_TEST", "NEBULA_SELF_TEST_LOG")}
    live = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid %d\n" % os.getpid())
    dead = plant("measure.py abc D:/w 2026-11-21 08:00:00 pid %d\n" % ended)
    program = [sys.executable, "-X", "utf8", "-I", str(GATE / "measure_wait.py")]
    out = subprocess.run(program + ["--lock", str(live), "--minutes", "0.05", "--every", "0.1"], capture_output=True, text=True, env=env)
    check(out.returncode == 0 and "waiting while a speed measure runs" in out.stdout and "going on" in out.stdout,
          "the program waits and goes on: %r %r" % (out.stdout, out.stderr))
    out = subprocess.run(program + ["--lock", str(dead), "--minutes", "0.05"], capture_output=True, text=True, env=env)
    check(out.returncode == 0 and out.stdout == "", "an ended holder: silent: %r" % out.stdout)

    # build_script_waits: build_windows.ps1 stops at the Tree that is not there, right after the wait.
    script = str(GATE / "build_windows.ps1")
    shell = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", script, "-Tree",
             str(work / "no-such-tree"), "-Root", str(work / "root"), "-Bin", str(work / "bin"), "-MeasureWaitMinutes", "0.05"]
    out = subprocess.run(shell + ["-MeasureLock", str(live)], capture_output=True, text=True, env=env)
    check("waiting while a speed measure runs" in out.stdout and "pid %d" % os.getpid() in out.stdout and out.returncode != 0,
          "build_windows.ps1 by hand, measure running: says it waits: %r %r" % (out.stdout, out.stderr[:200]))
    out = subprocess.run(shell + ["-MeasureLock", str(dead)], capture_output=True, text=True, env=env)
    check("waiting" not in out.stdout and out.returncode != 0, "an ended holder: no wait: %r" % out.stdout)
    out = subprocess.run(shell + ["-MeasureLock", str(live)], capture_output=True, text=True, env=dict(env, NEBULA_NO_MEASURE_WAIT="1"))
    check("waiting" not in out.stdout and out.returncode != 0, "started by the gate: no wait: %r" % out.stdout)

    # luma_test_run_waits: stops at once after the wait (no such test folder).
    luma = [sys.executable, "-X", "utf8", "-I", str(TREE / "tools" / "lumacore" / "luma_test.py"), "run", str(work / "no-such-test"),
            "--bin", str(work / "bin"), "--work", str(work / "luma-work"), "--lock", str(work / "luma.lock")]
    wait_env = dict(env, NEBULA_MEASURE_LOCK=str(live), NEBULA_MEASURE_WAIT_MINUTES="0.05")
    out = subprocess.run(luma, capture_output=True, text=True, env=wait_env, timeout=120)
    check("waiting while a speed measure runs" in out.stdout, "luma_test.py run by hand: waits: %r %r" % (out.stdout[:200], out.stderr[-200:]))
    out = subprocess.run(luma + ["--device", "SERIAL"], capture_output=True, text=True, env=wait_env, timeout=120)
    check("waiting while" not in out.stdout, "a run on the tablet does not wait: %r" % out.stdout[:200])
    out = subprocess.run(luma, capture_output=True, text=True, env=dict(wait_env, NEBULA_NO_MEASURE_WAIT="1"), timeout=120)
    check("waiting while" not in out.stdout, "started by the gate or the measure: does not wait")
    out = subprocess.run(luma, capture_output=True, text=True, env=dict(wait_env, NEBULA_SELF_TEST="1"), timeout=120)
    check("waiting while" not in out.stdout, "inside a self-test: does not look at the lock")

    # phase_lock_is_waited_for
    held_phase = plant("gate measure phase abc pid %d\n" % os.getpid(), "phase")
    held_phase.rename(held_phase.with_name(measure_wait.PHASE))
    result, clock, said = waiting(held_phase, minutes=0.0)
    check(result == "went on" and len(said) == 2 and "gate measure phase" in said[0], "the phase's lock is waited for: %s %s" % (result, said))
    out = subprocess.run(shell + ["-MeasureLock", str(held_phase)], capture_output=True, text=True, env=env)
    check("waiting while a speed measure runs" in out.stdout and out.returncode == 3,
          "build_windows.ps1, a measure phase: waits, exit 3: %r %s" % (out.stdout, out.returncode))

    # a_self_test_names_its_lock
    asked = []
    result = measure_wait.wait(None, 0.0, lambda text: None, environ={"NEBULA_SELF_TEST": "1"}, alive=lambda pid: asked.append(pid) or True)
    check(result == "skipped" and asked == [], "a self-test that names no lock reads none: %s %s" % (result, asked))
    result = measure_wait.wait(None, 0.0, lambda text: None, environ={"NEBULA_SELF_TEST": "1", "NEBULA_MEASURE_LOCK": str(live)})
    check(result == "went on", "a lock the environment names is looked at in a self-test: %s" % result)

    # ctest_script_waits
    ctest = ["powershell.exe", "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", str(GATE / "ctest.ps1"), "-Dir",
             str(work / "no-such-build"), "-MeasureLock", str(live), "-MeasureWaitMinutes", "0.05"]
    out = subprocess.run(ctest, capture_output=True, text=True, env=env, timeout=300)
    check("waiting while a speed measure runs" in out.stdout and out.returncode == 3 and "tests passed" not in out.stdout,
          "ctest.ps1 by hand, measure running: waits, exit 3, nothing run: %r %s" % (out.stdout[:300], out.returncode))
    out = subprocess.run(ctest, capture_output=True, text=True, env=dict(env, NEBULA_NO_MEASURE_WAIT="1"), timeout=300)
    check("waiting while" not in out.stdout and out.returncode != 3, "ctest.ps1 started by the gate: no wait: %r" % out.stdout[:300])

    # guarded_runner_waits
    mark = work / "guarded-ran.txt"
    script = work / "planted_test.py"
    script.write_text("import pathlib\npathlib.Path(%r).write_text('ran')\n" % str(mark), encoding="utf-8")
    mark.unlink(missing_ok=True)
    guarded = [sys.executable, "-X", "utf8", "-I", str(HERE / "guarded.py"), str(script)]
    by_hand = {k: v for k, v in env.items() if k != "NEBULA_MEASURE_WAITED"}
    held_env = dict(by_hand, NEBULA_MEASURE_LOCK=str(live), NEBULA_MEASURE_WAIT_MINUTES="0.05")
    out = subprocess.run(guarded, capture_output=True, text=True, env=held_env, timeout=120)
    check(out.returncode == 3 and not mark.exists() and "waiting while a speed measure runs" in out.stdout,
          "guarded.py by hand, measure running: exit 3, not run: %s %r" % (out.returncode, out.stdout))
    out = subprocess.run(guarded, capture_output=True, text=True, env=dict(held_env, NEBULA_NO_MEASURE_WAIT="1"), timeout=120)
    check(out.returncode == 0 and mark.exists() and "waiting" not in out.stdout, "guarded.py in the gate: runs at once: %r" % out.stdout)
    mark.unlink(missing_ok=True)
    out = subprocess.run(guarded, capture_output=True, text=True, env=dict(held_env, NEBULA_MEASURE_LOCK=str(dead)), timeout=120)
    check(out.returncode == 0 and mark.exists(), "guarded.py, an ended holder: runs: %s %r" % (out.returncode, out.stderr[-300:]))

    # gamedata_make_waits (a disc that is named; it stops before anything is cooked)
    out = subprocess.run([sys.executable, "-X", "utf8", "-I", str(GATE / "gamedata.py"), "make", "RMGE01", "--root", str(work / "data"),
                          "--importer", str(work / "no-importer.exe")], capture_output=True, text=True,
                         env=dict(env, NEBULA_MEASURE_LOCK=str(live), NEBULA_MEASURE_WAIT_MINUTES="0.05"), timeout=120)
    check(out.returncode == 3 and "nothing is made" in out.stderr, "gamedata.py make waits: %s %r %r" % (
        out.returncode, out.stdout, out.stderr[-300:]))

    # rust_tests_wait
    sys.path.insert(0, str(TREE / "tools" / "plan"))
    import units
    started = []
    saved = units.RUN, units.QUIET, units.shutil.which
    try:
        units.RUN = lambda argv, cwd=None, env=None: started.append(argv) or (0, "test result: ok. 3 passed; 0 failed")
        units.shutil.which = lambda name: name
        units.QUIET = lambda: False
        outcome = units.rust(work, work / "units")
        check(not outcome.ok and started == [] and "speed measure" in outcome.lines[0], "the Rust tests wait: %s %s" % (outcome.lines, started))
        units.QUIET = lambda: True
        outcome = units.rust(work, work / "units")
        check(outcome.ok and len(started) == 1, "quiet: the Rust tests run: %s" % outcome.lines)
    finally:
        units.RUN, units.QUIET, units.shutil.which = saved

    # icarus_writer_waits
    import icarus_writer
    cut = []
    saved = icarus_writer.snapshot
    try:
        icarus_writer.snapshot = lambda tree: cut.append(tree) or "0" * 40
        said = []
        writer = icarus_writer.Writer(None, lock=work / "icarus.lock", say=said.append, measure=lambda: "went on")
        code = writer.build(work, work / "writer-out", [], False)
        check(code == 2 and cut == [] and any("speed measure" in l and "NOT JUDGED" in l for l in said),
              "the writer starts nothing here while a measure runs: %s %s %s" % (code, cut, said))
    finally:
        icarus_writer.snapshot = saved

    # the_gate_holds_the_phase
    import types
    import gate
    locks = work / "gate-locks"
    locks.mkdir(exist_ok=True)
    phase_lock = locks / measure_wait.PHASE
    seen = []

    def run_object(**more):
        args = types.SimpleNamespace(gate_lock=str(locks / "gate.lock"), also="")
        g = types.SimpleNamespace(dry=False, level="main", args=args, commit="abc", results=[], local=types.SimpleNamespace(),
                                  wanted=lambda name, needs=(): True)
        for key, value in more.items():
            setattr(g, key, value)
        return g

    def note(name):
        return lambda g: seen.append((name, measure_wait.measuring(locks / "measure.lock") is not None))
    saved = gate.pace_pc, gate.also_parts, gate.measure_pc
    try:
        gate.pace_pc, gate.also_parts, gate.measure_pc = note("pace"), note("also"), note("pair")
        gate.pc_measures(run_object())
        check(seen == [("pace", True), ("also", True), ("pair", True)] and not phase_lock.exists(),
              "the phase's lock is held over both measures and freed: %s %s" % (seen, phase_lock.exists()))
        seen.clear()
        g = run_object()
        g.args.also = "soak"
        gate.pc_measures(g)
        check(seen == [("pace", True), ("also", False), ("pair", True)] and not phase_lock.exists(),
              "with a part asked for, each measure alone: %s" % seen)
        for what, g in (("dry", run_object(dry=True)), ("failed", run_object(results=[{"passed": False}]))):
            seen.clear()
            gate.pc_measures(g)
            check(all(not held for _, held in seen) and not phase_lock.exists(), "a %s run takes no phase lock: %s" % (what, seen))
        phase_lock.mkdir()
        (phase_lock / "holder.txt").write_text("another pid %d\n" % os.getpid(), encoding="utf-8")
        gate.pc_measures(run_object())
        check(phase_lock.is_dir() and "another" in (phase_lock / "holder.txt").read_text(encoding="utf-8"),
              "a living process's lock is left alone")
        (phase_lock / "holder.txt").write_text("gone pid %d\n" % ended, encoding="utf-8")
        gate.pc_measures(run_object())
        check(not phase_lock.exists(), "an ended holder's lock is taken over and freed")
    finally:
        gate.pace_pc, gate.also_parts, gate.measure_pc = saved

    print("\n".join(failed) if failed else "measure wait: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
