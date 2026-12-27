"""harness_android_test.py: the Android runner's parts that need no device (luma_test_android.py).

python -X utf8 -I tools/lumacore/tests/harness_android_test.py [--work <folder>]

- Android's exit record arrives after the process is gone: the runner asks again until it is there (the old runner
  read it once, tens of milliseconds too early, and took a clean exit for an unknown end); a record that never comes
  is "not found", after EXIT_RECORD_SECONDS;
- Android writes the record first with reason 0 (UNKNOWN) and its real reason a little later (seen on a tablet: a
  clean exit read 0.11 s after the process went said UNKNOWN, and EXIT_SELF status 0 afterwards): the runner asks
  again until the reason is known, and a reason still unknown after the wait is an end with no code;
- the record's reasons map to codes: an exit's status, a signal's 128 + n, a crash's 134;
- Android 8 to 10 (API 26 to 29) keep no exit record: there the end is the system's log, the same codes (am_crash 134,
  Zygote's "exited cleanly (n)" n, "exited due to signal (n)" 128 + n, am_kill or killinfo 137), and no line for the
  process within LOG_RECORD_SECONDS is status 0; another pid's lines are not the process's; exit-info is never asked;
- an am start -W that never answers (Android 8's, for a process that ends before its first frame) is a start made, and
  the start check's verdict is the process's end, read for the pid the log of events names starting when the process
  came and went while am start was waited for;
- the package is the test app's and nothing else;
- the device lock is made at once or not at all, and names its holder;
- the platform names follow the device's ABI;
- the start check (the push workflow's, on an emulator) starts the test app with its own extras and no game data, and
  its verdict is the game process's exit record: 0 passes, a status or a crash is that code, a process that never
  ends is stopped at the limit, one that never starts is reported;
- pidof can name two game processes (one still ending, a crash's deep stack being dumped, beside a newer one): the
  runner follows its own while it is there, else the newest; and a process in place of the run's is restartGame's only
  when the old one ended by restartGame's SIGKILL, any other end is the run's (M-031: the runner took "28565 28785" for
  one pid and never found the record);
- the run's folder read back from the device replaces the run folder's saves and settings whole: a file the game
  removed there (the crash record a start takes, M-031) is gone from the folder a continued test starts from;
- a device that leaves adb during a test is luma_test.DeviceLost (verdict `device-lost`, the suite's other tests not
  run), not the test's own failure; a failure while the device still answers stays the test's; remove on a device
  that does not answer fails instead of saying the test app is not installed (seen 11-17: the tablet left adb mid-tour,
  the runner fell over and remove said "not installed").
- a test that names its window plays in a surface of that size (window.txt, "W H"); one that names none (the tablet's
  tour) has no window.txt and plays at the screen's size.
- a run given an earlier start's pipeline library says so in its result ("warm"), and so does one that continues it;
- run --warm on a device keeps the pipeline library of a start that had none that was good, and replaces no good one.
Exit 0 when every case holds.
"""
import importlib.util
import inspect
import io
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
spec = importlib.util.spec_from_file_location("luma_test_android", HERE.parent / "luma_test_android.py")
android = importlib.util.module_from_spec(spec)
spec.loader.exec_module(android)
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

RECORD = ("ApplicationExitInfo #0:\n"
          "  timestamp=2026-11-17 10:00:00.000 pid=4321 realUid=10345 packageUid=10345 definingUid=10345 user=0\n"
          "    process=dev.nebula.galaxy.test:game reason=%d (X) subreason=0 (UNKNOWN) status=%d importance=100\n")


class FakeDevice(android.Device):
    """Answers dumpsys with no record for the first `late` asks, then with `record`."""
    api = 36

    def __init__(self, record, late):
        super().__init__("fake")
        self.record, self.late, self.asked = record, late, 0

    def shell(self, command, timeout=600):
        assert command == "dumpsys activity exit-info " + android.PACKAGE, command
        self.asked += 1
        return 0, ("ApplicationExitInfo for nothing yet\n" if self.asked <= self.late else self.record)


class ScriptedDevice(android.Device):
    """Answers dumpsys with each of `answers` in turn, then the last one for good."""
    api = 36

    def __init__(self, answers):
        super().__init__("fake")
        self.answers, self.asked = answers, 0

    def shell(self, command, timeout=600):
        self.asked += 1
        return 0, self.answers[min(self.asked, len(self.answers)) - 1]


class StartDevice(android.Device):
    """A device for the start check: the game process is there for `alive` looks, then gone with `record`; or never
    there (alive None: it never started) or there for good (alive -1)."""
    api = 36

    def __init__(self, alive, record, installed=True):
        super().__init__("fake")
        self.alive, self.record, self.is_installed = alive, record, installed
        self.commands, self.looks, self.now = [], 0, 0.0

    def installed(self):
        return self.is_installed

    def adb(self, *args, timeout=600, stdin=None):
        self.commands.append(" ".join(args))

        class Done:
            returncode, stdout, stderr = 0, b"", b""
        return Done()

    def shell(self, command, timeout=600):
        self.commands.append(command)
        if command.startswith("pidof "):
            self.looks += 1
            there = self.alive == -1 or (self.alive is not None and self.looks <= self.alive)
            return (0, "4321\n") if there else (1, "")
        if command.startswith("dumpsys activity exit-info"):
            return 0, self.record
        if command.startswith("am start"):
            return 0, "Status: ok\nActivity: %s\n" % android.ACTIVITY
        return 0, ""

    def clock(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class StuckLogDevice(StartDevice):
    """A start device whose log service stops answering once the game's process is gone (main's Check 47507046580)."""

    def adb(self, *args, timeout=600, stdin=None):
        if args[:1] == ("logcat",) and self.looks > (self.alive or 0):
            self.commands.append(" ".join(args))
            self.waits = getattr(self, "waits", []) + [timeout]
            raise subprocess.TimeoutExpired(["adb"] + list(args), timeout)
        return super().adb(*args, timeout=timeout, stdin=stdin)


class RestartDevice(StartDevice):
    """A start device whose Android restarts under the game (main's Check 47583228552): the game process is there for
    `alive` looks, then every app is gone with no exit record, the system server's start count goes from 1 to 2, and the
    drop box keeps the watchdog's entry. Its log of events has lmkd's kill."""

    def shell(self, command, timeout=600):
        gone = self.looks >= (self.alive or 0)
        if command.startswith("getprop sys.system_server.start_count"):
            self.commands.append(command)
            return 0, "2\n" if gone else "1\n"
        if command.startswith("grep -E '^(MemAvailable|SwapFree):'"):
            self.commands.append(command)
            return 0, "MemAvailable:      61440 kB\nSwapFree:          0 kB\n"
        if command == "service check dropbox":
            self.commands.append(command)
            return 0, "Service dropbox: found\n"
        if command == "dumpsys dropbox":
            self.commands.append(command)
            return 0, ("Drop box contents: 3 entries\n2026-12-06 00:15:58 data_app_crash (text, 10 bytes)\n    x\n"
                       "2026-12-06 00:16:02 system_server_watchdog (text, 900 bytes)\n    Subject: Blocked in handler\n")
        if command == "dumpsys dropbox --print system_server_watchdog":
            self.commands.append(command)
            return 0, "Process: system_server\nSubject: Blocked in handler on main thread (main)\n"
        if command.startswith("dumpsys activity exit-info"):
            self.commands.append(command)
            return 0, ""
        return super().shell(command, timeout)

    def adb(self, *args, timeout=600, stdin=None):
        if args[:3] == ("logcat", "-d", "-b"):
            self.commands.append(" ".join(args))

            class Events:
                returncode, stderr = 0, b""
                stdout = b"I/killinfo( 300): [4321,10123,900,201,61440,0,0]\nI/am_wtf  ( 500): [0,1,system,x]\n"
            return Events()
        return super().adb(*args, timeout=timeout, stdin=stdin)


class PidsDevice(android.Device):
    """pidof names `pids`; dumpsys holds `record` for the old process."""
    api = 36

    def __init__(self, pids, record=""):
        super().__init__("fake")
        self.pids, self.record = pids, record

    def shell(self, command, timeout=600):
        if command.startswith("pidof "):
            return (0, self.pids + "\n") if self.pids else (1, "")
        return 0, self.record


class LogRecordDevice(android.Device):
    """An Android 8 device (API 26): no exit-info; its log of events holds `events`, Zygote's log `reaped`."""
    api = 26

    def __init__(self, events="", reaped=""):
        super().__init__("fake")
        self.events, self.reaped, self.commands, self.now = events, reaped, [], 0.0

    def adb(self, *args, timeout=600, stdin=None):
        self.commands.append(" ".join(args))
        text = {("logcat", "-d", "-b", "events"): self.events, ("logcat", "-d", "-s", "Zygote"): self.reaped}.get(args, "")

        class Answer:
            returncode, stderr, stdout = 0, b"", text.encode("utf-8")
        return Answer()

    def shell(self, command, timeout=600):
        self.commands.append(command)
        return 0, ""

    def clock(self):
        return self.now

    def sleep(self, seconds):
        self.now += seconds


class OldStartDevice(StartDevice):
    """The start check on Android 8 without Vulkan (seen on the API 26 emulator, 12-05): am start -W never answers,
    the game process is there for `alive` looks, then Zygote logs its exit status 3."""
    api = 26

    def shell(self, command, timeout=600):
        if command.startswith("am start"):
            self.commands.append(command)
            self.am_waited = timeout
            raise subprocess.TimeoutExpired(["adb", "shell", command], timeout)
        return super().shell(command, timeout)

    def adb(self, *args, timeout=600, stdin=None):
        if args in (("logcat", "-d", "-b", "events"), ("logcat", "-d", "-s", "Zygote")):
            self.commands.append(" ".join(args))
            text = (b"I am_proc_start: [0,4000,10077,dev.nebula.galaxy.test:game,activity,x]\n"
                    b"I am_proc_start: [0,4321,10077,dev.nebula.galaxy.test:game,activity,x]\n"
                    b"I am_proc_died: [0,4321,dev.nebula.galaxy.test:game,0,2]\n" if args[2] == "-b" else
                    b"12-05 21:46:55.807  1533  1533 I Zygote  : Process 4321 exited cleanly (3)\n")

            class Answer:
                returncode, stderr, stdout = 0, b"", text
            return Answer()
        return super().adb(*args, timeout=timeout, stdin=stdin)


class GoneDevice(android.Device):
    """A device that answers adb or not, as told."""

    def __init__(self, there):
        super().__init__("fake")
        self.there = there

    def answers(self):
        return self.there

    def installed(self):
        return False


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    d = FakeDevice(RECORD % (1, 0), late=3)
    found, code = d.exit_record("4321")
    check(found and code == 0 and d.asked == 4, "a late record is waited for: %s %s after %d asks" % (found, code, d.asked))
    for reason, status, want in ((1, 3, 3), (2, 9, 137), (4, 0, 134), (5, 0, 134), (10, 0, None)):
        found, code = FakeDevice(RECORD % (reason, status), late=0).exit_record("4321")
        check(found and code == want, "reason %d status %d gives %s: %s" % (reason, status, want, code))
    two = PidsDevice("4321 4400")
    check(two.pid("4321") == "4321", "two game processes: the one followed is kept (%r)" % two.pid("4321"))
    check(two.pid() == "4400" and two.pid("4000") == "4400", "two game processes, none followed: the newest (%r)" % two.pid())
    check(PidsDevice("").pid("4321") == "", "no game process: none")
    for reason, status, want in ((5, 11, 134), (2, 11, 139), (1, 0, 0), (2, 9, None)):
        old = PidsDevice("4400", RECORD % (reason, status))
        got = android.end_before_replaced(old, "4321", clock=lambda: 0.0, sleep=lambda s: None)
        check(got == want, "another process in place, the old one's reason %d status %d: %s (%s)" % (reason, status, want, got))
    settling = ScriptedDevice([RECORD % (0, 0)] * 3 + [RECORD % (1, 0)])
    found, code = settling.exit_record("4321")
    check(found and code == 0 and settling.asked == 4,
          "an UNKNOWN reason is asked again until it is known: %s %s after %d asks" % (found, code, settling.asked))
    android.EXIT_RECORD_SECONDS = 0.3
    never = ScriptedDevice([RECORD % (0, 0)])
    found, code = never.exit_record("4321")
    check(found and code is None and never.asked > 1, "a reason never known: found, no code (%s %s)" % (found, code))
    android.EXIT_RECORD_SECONDS = 5.0
    other = FakeDevice((RECORD % (1, 0)).replace("pid=4321", "pid=999"), late=0)
    android.EXIT_RECORD_SECONDS = 0.3
    began = time.time()
    found, code = other.exit_record("4321")
    check(not found and code is None and time.time() - began >= 0.3, "no record for the pid: not found, after the wait")

    crash = "12-05 21:00:00.000  1690  2637 I am_crash: [0,4321,dev.nebula.galaxy.test:game,948485700,x,y,z,1]"
    killed = "12-05 21:00:00.000  1690  2637 I am_kill : [0,4321,dev.nebula.galaxy.test:game,0,stop dev.nebula.galaxy.test]"
    lmkd = "12-05 21:00:00.000   300   300 I killinfo: [4321,10077,900,201,61440,0,0]"
    clean3 = "12-05 21:00:00.000  1533  1533 I Zygote  : Process 4321 exited cleanly (3)"
    signal11 = "12-05 21:00:00.000  1533  1533 I Zygote  : Process 4321 exited due to signal (11)"
    for events, reaped, want, what in (("", clean3, 3, "an exit with status 3"), (crash, signal11, 134, "a native crash"),
                                       (crash, "", 134, "a Java crash (SIGKILL: no Zygote line)"),
                                       ("", signal11, 139, "a signal with no crash"), (killed, "", 137, "am_kill"),
                                       (lmkd, "", 137, "lmkd's kill"), ("", "", 0, "no line"),
                                       (crash.replace(",4321,", ",43210,"), clean3.replace(" 4321 ", " 43210 "), 0,
                                        "another pid's lines")):
        old = LogRecordDevice(events, reaped)
        found, code = old.exit_record("4321", clock=old.clock, sleep=old.sleep)
        check(found and code == want and not any("exit-info" in c for c in old.commands),
              "API 26, %s: the log gives %s (%s %s, %s)" % (what, want, found, code, old.exit_seen.strip()))
        if want == 0:
            check(old.now >= android.LOG_RECORD_SECONDS, "API 26, %s: status 0 only after %.1f s of no line (%.1f)"
                  % (what, android.LOG_RECORD_SECONDS, old.now))
        else:
            check(old.now == 0.0 and "API 26" in old.exit_seen, "API 26, %s: read at once and named (%s)" % (what, old.exit_seen))
    check(android.Device("fake").api is None and LogRecordDevice().api_level() == 26, "the API level is the device's")

    check(android.PACKAGE == "dev.nebula.galaxy.test" and android.GAME_PROCESS == "dev.nebula.galaxy.test:game"
          and android.ACTIVITY.startswith("dev.nebula.galaxy.test/"), "only the test app is named")

    lock = work / "device.lock"
    if lock.exists():
        android.release_lock(lock)
    check(android.device_lock(lock, "first") is None, "a free lock is taken")
    held = android.device_lock(lock, "second")
    check(held is not None and held.startswith("first "), "a held lock names its holder: %s" % held)
    android.release_lock(lock)
    check(not lock.exists() and android.device_lock(lock, "third") is None, "a released lock is free again")
    android.release_lock(lock)

    d = StartDevice(alive=3, record=RECORD % (1, 0))
    code, seen = android.start_check(d, 300, 120, clock=d.clock, sleep=d.sleep)
    started = [c for c in d.commands if c.startswith("am start")]
    check(code == 0 and "pid=4321" in seen, "a clean start check passes: %s %s" % (code, seen))
    check(len(started) == 1 and "--es nebula.harness %s" % android.START_CHECK in started[0]
          and "--ei nebula.start_check 300" in started[0] and "nebula.seconds" not in started[0],
          "the start check starts the test app with its own extras: %s" % started)
    check(any(c.startswith("run-as %s " % android.PACKAGE) and "files/harness/%s" % android.START_CHECK in c
              for c in d.commands), "the start check gets a run folder of its own in the test app's files")
    check(not any("dev.nebula.galaxy " in c + " " or "dev.nebula.galaxy/" in c for c in d.commands),
          "the start check never names the player's game")
    for reason, status, want in ((1, 3, 3), (1, 4, 4), (5, 0, 134)):
        code, _ = android.start_check(StartDevice(alive=2, record=RECORD % (reason, status)), 300, 120,
                                      clock=lambda: 0.0, sleep=lambda s: None)
        check(code == want, "a start check that ends with reason %d status %d gives %s: %s" % (reason, status, want, code))
    killed = StartDevice(alive=2, record=RECORD % (2, 9))
    code, seen = android.start_check(killed, 300, 120, clock=killed.clock, sleep=killed.sleep)
    check(code == 137 and "the activity's life and the process's end" in seen
          and any(c.startswith("logcat -d -b events") for c in killed.commands)
          and any(c == "logcat -b events -c" for c in killed.commands),
          "a start check ended by a signal: the red names the system's events since am start: %s" % seen)
    log_seconds = getattr(android, "LOG_SECONDS", 60)  # (getattr: the old code, without it, fails the check, not the run)
    stuck = StuckLogDevice(alive=2, record=RECORD % (2, 9))
    try:
        code, seen = android.start_check(stuck, 300, 120, clock=stuck.clock, sleep=stuck.sleep)
        stuck_said = (code, seen)
    except subprocess.TimeoutExpired as error:
        stuck_said = (None, "raised: %s" % error)
    check(stuck_said[0] == 137 and "did not answer in %d s" % log_seconds in stuck_said[1]
          and getattr(stuck, "waits", []) == [log_seconds],
          "a log that stops answering after a kill: the check still gives its code and names the log, waited for %d s: %s"
          % (log_seconds, stuck_said))
    restarted = RestartDevice(alive=30, record="")
    code, seen = android.start_check(restarted, 300, 300, clock=restarted.clock, sleep=restarted.sleep)
    check(code is None and "system server started again" in seen and "start count 1 at the start, 2 after" in seen,
          "a game gone with no exit record because Android restarted: the red says the system restarted: %s" % seen)
    check("system_server_watchdog" in seen and "Blocked in handler on main thread" in seen and "data_app_crash" not in seen,
          "and prints the drop box's system entries: %s" % seen)
    check("MemAvailable 60 MB" in seen and seen.count("MemAvailable") >= 2,
          "and the free memory read during the check: %s" % seen)
    check("killinfo" in seen and "am_wtf" not in seen, "and lmkd's kills among the system's events: %s" % seen)
    clean = StartDevice(alive=2, record=RECORD % (1, 0))
    code, seen = android.start_check(clean, 300, 120, clock=clean.clock, sleep=clean.sleep)
    check(code == 0 and "the activity's life" not in seen, "a clean start check reads no events: %s" % seen)
    with tempfile.TemporaryDirectory() as tmp:
        before, after = pathlib.Path(tmp) / "before", pathlib.Path(tmp) / "after"
        (before / "appdata" / "mod-data" / "dot.ids").mkdir(parents=True)
        (before / "appdata" / "mod-data" / "dot.ids" / "kept.bin").write_bytes(b"x")
        (before / "appdata" / "Exchange").mkdir()
        (after / "appdata").mkdir(parents=True)
        android.carry_device_data(luma_test, before, after)
        check((after / "appdata" / "mod-data" / "dot.ids" / "kept.bin").read_bytes() == b"x"
              and (after / "appdata" / "Exchange").is_dir(),
              "a continued device run starts with the mods' data and Exchange where the test app keeps them (appdata/)")
    body = inspect.getsource(android.run_on_device)
    check("lt.place_mods(test, settings, previous, frozen)" in body, "a device run's mods get the ports their options ask for")
    check("carry_device_data(lt, previous, run_folder)" in body and "lt.carry_data(" not in body,
          "a device run carries from the device's layout, not a computer's (appdata/Nebula)")
    with tempfile.TemporaryDirectory() as tmp:
        run, warm = pathlib.Path(tmp) / "run", pathlib.Path(tmp) / "warm"
        made = run / "appdata" / "shadercache" / "RMGE01"
        made.mkdir(parents=True)
        (made / "vk_pipelines.bin").write_bytes(b"one")
        cold = "[pipelines] the driver's cache is new or was refused: the start's set is prepared before play\n[pipelines] 6570 prepared by 6 workers\n"
        kept = warm / "shadercache" / "RMGE01" / "vk_pipelines.bin"
        check(not android.keep_warm(run, warm, cold.splitlines()[0]) and not warm.exists(), "a start that never prepared its set leaves nothing")
        check(android.keep_warm(run, warm, cold) and kept.read_bytes() == b"one", "a cold start's pipeline library is kept")
        (made / "vk_pipelines.bin").write_bytes(b"two")
        for why in ("the driver's cache holds the start's set: loaded behind the game", "the cache is other settings': the start's set is prepared"):
            check(not android.keep_warm(run, warm, "[pipelines] %s\n 6570 prepared by 6 workers" % why) and kept.read_bytes() == b"one",
                  "a good library, or a run of other settings, does not replace the kept one: %s" % why)
        check(android.keep_warm(run, warm, "[pipelines] the cache is another build's programs': x\n 6570 prepared by 6 workers")
              and kept.read_bytes() == b"two" and [p.name for p in pathlib.Path(tmp).iterdir() if "part" in p.name] == [],
              "another build's is replaced, whole")
        before = pathlib.Path(tmp) / "before"
        before.mkdir()
        said = []
        for text in (None, "{", '{"warm": false}', '{"warm": true}'):
            if text is not None:
                (before / "result.json").write_text(text, encoding="utf-8")
            said.append(luma_test.started_warm(False, before))
        check(said == [False, False, False, True] and luma_test.started_warm(True, None) and not luma_test.started_warm(False, None),
              "a warm start is told in the result, and by the runs that continue it: %s" % said)
    check('"warm": lt.started_warm(given, previous)' in body, "and a device run's record says it")
    source = (HERE.parents[2] / "runtime" / "src" / "render" / "core" / "pipelines.cpp").read_text(encoding="utf-8")
    check(all(why in source for why in android.STALE_WARM), "the reasons it knows are the renderer's own words")
    granted = StartDevice(alive=2, record=RECORD % (1, 0))
    android.grant_permissions(granted)
    asked = [c for c in granted.commands if c.startswith("pm grant ")]
    check(asked == ["pm grant %s %s" % (android.PACKAGE, p) for p in android.RUNTIME_PERMISSIONS]
          and {"android.permission.RECORD_AUDIO", "android.permission.CAMERA"} <= set(android.RUNTIME_PERMISSIONS),
          "the test app's microphone and camera are granted, as adb install -g would: %s" % asked)
    body = inspect.getsource(android.run_on_device)
    check(0 <= body.find("grant_permissions(device)") < body.find("device.start_activity("),
          "a device run grants them before its start, so no system question covers the game screen")
    hung = StartDevice(alive=-1, record="")
    code, seen = android.start_check(hung, 300, 120, clock=hung.clock, sleep=hung.sleep)
    hung_seen = seen
    check(code is None and "did not end" in seen and ("am force-stop " + android.PACKAGE) in hung.commands[-1],
          "a start check past its limit is stopped and fails: %s %s" % (code, seen))
    never = StartDevice(alive=None, record="")
    code, seen = android.start_check(never, 300, 120, clock=never.clock, sleep=never.sleep)
    check(code is None and "never" in seen, "a game process that never starts fails: %s %s" % (code, seen))
    check("the test app's processes: none" in seen and any(c.startswith("ps -A") for c in never.commands)
          and any(c.startswith("logcat -d") and "ActivityManager" in c for c in never.commands),
          "a game process that never starts: the red names the app's processes and the log of its start: %s" % seen)
    check(any(c.startswith("ps -A") for c in hung.commands) and "the log since am start" in hung_seen,
          "a start check past its limit: the red names the device's state: %s" % hung_seen)
    code, seen = android.start_check(StartDevice(alive=3, record="", installed=False), 300, 120,
                                     clock=lambda: 0.0, sleep=lambda s: None)
    check(code is None and "not installed" in seen, "no test app: no start: %s" % seen)
    eight = OldStartDevice(alive=2, record="")
    code, seen = android.start_check(eight, 120, 120, clock=eight.clock, sleep=eight.sleep)
    check(code == 3 and "exited cleanly (3)" in seen and getattr(eight, "am_waited", None) == android.AM_START_SECONDS
          and not any("exit-info" in c for c in eight.commands),
          "Android 8, no Vulkan: am start -W never answers, the check reads Zygote's exit 3: %s %s" % (code, seen))
    gone = OldStartDevice(alive=0, record="")
    code, seen = android.start_check(gone, 120, 120, clock=gone.clock, sleep=gone.sleep)
    check(code == 3 and "pid 4321 " in seen,
          "Android 8: a process that came and went while am start was waited for is found by its start: %s %s" % (code, seen))

    def failing(*a):
        raise RuntimeError("run-as dev.nebula.galaxy.test gave no folder")
    real = android.run_on_device
    android.run_on_device = failing
    try:
        android.run_one(luma_test, GoneDevice(False), {}, None, work, None)
        check(False, "a device gone mid-test raises DeviceLost")
    except Exception as error:  # noqa: BLE001
        check(type(error).__name__ == "DeviceLost" and isinstance(error, getattr(luma_test, "DeviceLost", ())),
              "a device gone mid-test is DeviceLost: %r" % error)
    try:
        android.run_one(luma_test, GoneDevice(True), {}, None, work, None)
        check(False, "a failure on a device still there is raised")
    except Exception as error:  # noqa: BLE001
        check(type(error) is RuntimeError, "a failure on a device still there stays the test's: %r" % error)
    android.run_on_device = real
    real_device = android.Device
    android.Device = lambda serial: GoneDevice(False)

    class Args:
        device = "fake"
    check(android.remove(Args()) == 1, "remove on a device that does not answer fails")
    android.Device = real_device

    run = work / "take-back"
    if run.exists():
        shutil.rmtree(run)
    (run / "settings" / "mods").mkdir(parents=True)
    (run / "settings" / "mods" / ".crash").write_bytes(b"nebula crash 1\nphase play\ncode 1\n")
    (run / "saves").mkdir()
    (run / "saves" / "old.bin").write_bytes(b"old")
    (run / "appdata" / "mod-data" / "dot.ids" / "dot").mkdir(parents=True)  # carried in; FORGET removed it on the device
    (run / "appdata" / "mod-data" / "dot.ids" / "dot" / "number.txt").write_bytes(b"7")
    back = work / "take-back.tar"
    with tarfile.open(back, "w") as tar:
        for path, data in (("run-1/settings/config.ini", b"vsync=0\n"), ("run-1/saves/new.bin", b"new"),
                           ("run-1/run.log", b"log"), ("run-1/appdata/logs/game.log", b"game"), ("../escape.txt", b"no")):
            info = tarfile.TarInfo(path)
            info.size = len(data)
            info.mtime = 1796552017
            tar.addfile(info, io.BytesIO(data))
        info = tarfile.TarInfo("run-1/settings/mods")
        info.type = tarfile.DIRTYPE
        tar.addfile(info)
    android.take_back(back, run, "run-1")
    check(not (run / "settings" / "mods" / ".crash").exists() and (run / "settings" / "mods").is_dir(),
          "a crash record the game took on the device is gone from the run folder")
    check((run / "settings" / "config.ini").read_bytes() == b"vsync=0\n" and (run / "saves" / "new.bin").is_file()
          and not (run / "saves" / "old.bin").exists() and (run / "run.log").is_file(),
          "the device's saves and settings replace the run folder's")
    check(not (run / "appdata" / "mod-data" / "dot.ids").exists() and (run / "appdata" / "logs" / "game.log").is_file(),
          "a mod's data folder the game removed on the device (FORGET) is gone from the run folder")
    check(not (work / "escape.txt").exists(), "a member outside the run's name is not taken")
    check(int((run / "settings" / "config.ini").stat().st_mtime) == 1796552017,
          "a file read back keeps the device's time (the game's mod cook names each file by its time)")

    # The copy itself: one that stands still is ended after COPY_SECONDS and made once more (12-27, a stalled transfer).
    class Copies:
        def __init__(self, *answers):
            self.answers, self.limits = list(answers), []

        def adb(self, *args, timeout=600, stdin=None):
            self.limits.append(timeout)
            answer = self.answers.pop(0)
            if answer is None:
                raise subprocess.TimeoutExpired(args, timeout)
            return subprocess.CompletedProcess(args, answer[0], stdout=answer[1], stderr=b"")

    stalled = Copies(None, (0, b"tar"))
    check(android.read_back(luma_test, stalled, "tar") == b"tar" and stalled.limits == [android.COPY_SECONDS] * 2 and android.COPY_SECONDS <= 180,
          "a copy that stands still is made once more: %r" % stalled.limits)
    once = Copies((0, b"tar"))
    check(android.read_back(luma_test, once, "tar") == b"tar" and len(once.limits) == 1, "a good copy is made once")
    for answers in ((None, None), ((1, b""), (0, b""))):
        try:
            android.read_back(luma_test, Copies(*answers), "tar")
            check(False, "a folder that never comes back is refused")
        except luma_test.SetupFailed:
            pass
    first = work / "folder-first"
    first.mkdir(exist_ok=True)
    (first / android.DEVICE_FOLDER).write_text("1170-choose-first-114116\n", encoding="utf-8")
    import datetime as _dt
    at = _dt.datetime(2026, 12, 7, 11, 41, 43)
    check(android.device_folder_name({"name": "1171-choose-again"}, first, at) == "1170-choose-first-114116",
          "a continued test plays in the device folder of the test it continues from")
    check(android.device_folder_name({"name": "1171-choose-again"}, None, at) == "1171-choose-again-114143",
          "a first test plays in a folder of its own name and time")
    (first / android.DEVICE_FOLDER).write_text("../x\n", encoding="utf-8")
    check(android.device_folder_name({"name": "1171 b"}, first, at) == "1171_b-114143", "a kept name with a path in it is not used")
    body = inspect.getsource(android.run_on_device)
    check("device_folder_name(test, previous)" in body and body.find("take_back(") < body.find("DEVICE_FOLDER"),
          "a device run names its folder from the test it continues and keeps that name after its read-back")

    check(android.host_for("arm64-v8a")["code"] == "code/android-arm64/mod.so", "arm64 code path")
    check(android.host_for("x86_64")["platform"] == "android-x64", "x86_64 platform")
    try:
        android.host_for("armeabi-v7a")
        check(False, "an ABI the app is not built for is refused")
    except SystemExit:
        pass

    win = work / "window-run"
    win.mkdir(exist_ok=True)
    android.write_window({"window": [1280, 720], "window_named": True}, win)
    check((win / "window.txt").read_text(encoding="utf-8") == "1280 720\n", "a named window is the run's window.txt")
    android.write_window({"window": [1280, 720], "window_named": False}, win)
    check(not (win / "window.txt").exists(), "a test that names no window (the tablet's tour) has no window.txt")
    java = (HERE.parents[2] / "tools" / "test_driver" / "android" / "java" / "dev" / "nebula" / "galaxy" / "Harness.java").read_text(encoding="utf-8")
    check('"window.txt"' in java and "static int[] window(Activity activity)" in java,
          "the test app's Harness reads window.txt")

    # env.txt (12-18): Harness.java takes GALAXY_TEST_ names from it and stops the game at its start on any other; the
    # background mode's GALAXY_AUDIO_WAV_DUMP_ONLY=1 written there stopped every tablet run from 12-16 (tabaft 0 of 15).
    rule = re.search(r'matches\("([^"]+)"\)', java)
    check(rule is not None and all(re.fullmatch(rule.group(1), name) for name in luma_test.TEST_HOOKS),
          "every hook a device run writes to env.txt is a name the test app takes")
    check("GALAXY_AUDIO_WAV_DUMP_ONLY=1" not in inspect.getsource(android.run_on_device)
          and '{"GALAXY_AUDIO_WAV_DUMP_ONLY", "1"}' in java,
          "the device's silence is the test app's own setting, not an env.txt line")
    # A Java crash whose process stays listed ends the run as a crash, not at its limit (tabaft: 180 s each).
    crashed = ("--------- beginning of crash\nFATAL EXCEPTION: SDLThread\nProcess: dev.nebula.galaxy.test:game, PID: 20250\n"
               "java.lang.IllegalStateException: harness run: env.txt takes GALAXY_TEST_ names only: X=1\n"
               "\tat dev.nebula.galaxy.Harness.arguments(Harness.java:82)\n")

    class CrashLogDevice(android.Device):
        def __init__(self, text):
            super().__init__("fake")
            self.text, self.asked = text, []

        def adb(self, *args, timeout=600, stdin=None):
            self.asked.append(args)
            text = self.text

            class Done:
                returncode, stdout, stderr = 0, text.encode("utf-8"), b""
            return Done()

    device = CrashLogDevice(crashed)
    found = device.crash_log("20250")
    check(found.startswith("FATAL EXCEPTION: SDLThread") and "Harness.java:82" in found and "beginning of crash" not in found,
          "the crash log's Java crash is read from its FATAL EXCEPTION line")
    check(device.asked and "crash" in device.asked[0] and "--pid=20250" in device.asked[0],
          "the crash log is read from the crash buffer for the game's process only")
    check(CrashLogDevice("--------- beginning of crash\nFatal signal 6 (SIGABRT)\n").crash_log("1") == ""
          and android.java_crash("") == "", "a crash log with no Java crash is none")
    other = crashed.replace("dev.nebula.galaxy.test:game", "com.example.other")
    check(android.java_crash(other) == "" and android.java_crash(other + crashed).startswith("FATAL EXCEPTION: SDLThread\nProcess: dev.nebula.galaxy.test:game"),
          "another process's crash is not the game's; the game's is found after it")
    unseen = CrashLogDevice(crashed)
    check(unseen.crash_log().startswith("FATAL EXCEPTION") and not any(a.startswith("--pid") for a in unseen.asked[0]),
          "with no game pid seen the whole crash log is read")
    body = inspect.getsource(android.run_on_device)
    check("device.crash_log(now_pid)" in body and body.count("ended, gone = 134, True") == 2 and "device.crash_log()" in body
          and '"java-crash.txt"' in body and '"logcat", "-b", "crash", "-c"' in body,
          "a run whose game crashed in Java ends there as a crash, seen or not by pidof, its stack kept")

    # The picture of a phone whose panel lies on its side is the run's own upright copy; a picture taken upright stays its own.
    with tempfile.TemporaryDirectory(prefix="harness-android-") as folder:
        pictures = pathlib.Path(folder) / "pictures"
        pictures.mkdir()
        for name, w, h, value in (("side.ppm", 2, 3, 10), ("side.ppm.display.ppm", 3, 2, 20), ("up.ppm", 3, 2, 30),
                                  ("up.ppm.display.ppm", 3, 2, 40), ("tall.ppm", 2, 3, 50), ("tall.ppm.display.ppm", 2, 3, 60)):
            (pictures / name).write_bytes(b"P6 %d %d 255\n" % (w, h) + bytes([value]) * (w * h * 3))
        luma_test.finish_pictures(pathlib.Path(folder))
        kept = {name: luma_test.read_png(pictures / (name + ".png")) for name in ("side", "up", "tall")}
        check({name: (w, h, rgb[0]) for name, (w, h, rgb) in kept.items()} == {"side": (3, 2, 20), "up": (3, 2, 30), "tall": (2, 3, 50)}
              and not list(pictures.glob("*.ppm")), "a phone's picture stands upright")

    print("\n".join(failed) if failed else "harness android: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
