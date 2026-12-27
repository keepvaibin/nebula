"""luma_test_android.py: the proof harness on an Android device, over adb.

    python -X utf8 -I tools/lumacore/luma_test_android.py prepare --device SERIAL --apk <test apk> --pak <game.pak>
    python -X utf8 -I tools/lumacore/luma_test_android.py push-data --device SERIAL --pak <game.pak>
    python -X utf8 -I tools/lumacore/luma_test_android.py remove  --device SERIAL [--data]
    python -X utf8 -I tools/lumacore/luma_test_android.py start-check --device SERIAL [--apk <test apk>] [--frames N]
    python -X utf8 -I tools/lumacore/luma_test.py run <suite.json | test> --device SERIAL --bin <test-bin-ABI> ...

Only the test app is ever touched: dev.nebula.galaxy.test, a debuggable build with its own id (platform/android/app/
build.gradle.kts), installed beside the player's game and never in its place. Nothing here can name another package.

prepare installs the test app (platform/android/build_apk.ps1 -Debuggable -Harness ...: Nebula.apk) and puts a
game.pak into its private storage (files/game/game.pak), where the game screen reads it; the pak holds no platform's
data, so the importer's on any computer serves. remove uninstalls the test app, its data with it. push-data puts the
game.pak again into a test app that is already installed (the gate does it when the store version of the data on the
tablet is not its tree's).

The game data is kept on the tablet between runs (B14 part 2): /data/local/tmp/nebula-test/game-<key>.pak with
game-<key>.pak.info beside it (the size and a hash), the key being the one the gate gives the data (gamedata.py's
registry: RMGE01-37-...). It crosses the cable once for each version of the data: prepare and push-data fill
files/game/game.pak by a copy on the tablet. One kept copy at a time: another key removes the old one first. A kept
file whose size is not the recorded one, or with no info file, is pushed again (adb push, then the hash made on the
tablet, sha256sum or md5sum, and compared with the PC's; unequal: pushed once more, then exit 3, kind tool). With less
free room than the kept copy, the app's copy and 1 GB the data goes the old way for that run (pushed to a temporary
file, copied in, the temporary file removed; nothing kept). A run never fails for room. The test app is still removed
after each use; only the cable's part goes. `remove --data` removes the kept copy and nothing else (do it when a
run of work is over); only /data/local/tmp/nebula-test/ and the package dev.nebula.galaxy.test are ever touched.

A run (luma_test.py --device) is luma_test.py's on this platform: the runner reads each test, lays out the run's
folder, writes the plan and judges the files that come back; this module only moves the folder and starts the game:
  1. the run's folder, with the device's paths in its plan and the test's hooks in env.txt (the test build's
     Harness.java sets them), is packed, pushed and unpacked into files/harness/<name>;
  2. the game screen starts with the intent extras nebula.harness and nebula.seconds, and is waited for: its process
     gone, or the limit (then stopped). While it runs, the game's step lines are read from the device's log every
     PROGRESS_POLL_SECONDS (luma_test.Progress): a process that took no step for luma_test.HANG_SECONDS is stopped as hung
     (verdict hung, kind fail); a limit that passes in a pause waits for steps or for the hang; one that passes with the
     game stepping is judged by the game's speed (not-reached, kind fail, at 80% of full speed or more; else too-slow, kind
     env, which the gate runs again alone). With LUMA_TEST_FRAMETIMELINE=1 (tools/gate/pace.py's device runs) the platform's
     records of the frames are taken from the harness's frame 0 to the end (tools/gate/frametimeline.py Capture): Perfetto's
     FrameTimeline trace and SurfaceFlinger's --latency history (read by a loop on the tablet itself) into the run's folder,
     a capture that fails no verdict;
  3. how the process ended comes from Android's own record (ApplicationExitInfo), which Android writes a little after
     the process is gone: it is waited for until the record is there, at most EXIT_RECORD_SECONDS; a record that never
     comes is the verdict no-exit-record (kind tool), never a verdict on the game. Android 8 to 10 (API 26 to 29) keep no
     ApplicationExitInfo: there the record is the system's log (Device.log_exit_record);
  4. the folder comes back over the local one, the app's log of the run is run.log, the device copy is removed.
start-check is the push workflow's start check (host_main.cpp run_start_check) on a device or an emulator: the test
app starts with the intent extra nebula.start_check (its Harness.java gives the game a run folder of its own and no
game data); the settings, the window and the Vulkan renderer start and N cleared pictures are shown. Its exit status
(0: pass; 3: no renderer; 4: no picture shown; 5: a frame held 10 seconds) is read from Android's exit record, as a
run's is. --apk installs the test app first: adb installs by the APK's own id, so the id is read from the APK and any but
dev.nebula.galaxy.test is refused before adb is asked.

The bin folder is build_apk.ps1's test-bin-<ABI>: libsmg_game.so, libsmg_game_plain.so, libnebula_test_extension.so,
luma-test.so, luma_types.json, luma_functions.json, luma_numbers.json (the names test mods are built against). A test's "disc" runs only when the device's game is of that disc.
"""
import argparse
import datetime
import math
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import time

PACKAGE = "dev.nebula.galaxy.test"
ACTIVITY = PACKAGE + "/dev.nebula.galaxy.GameActivity"
GAME_PROCESS = PACKAGE + ":game"  # AndroidManifest.xml: GameActivity android:process=":game"
ABIS = {"arm64-v8a": "android-arm64", "x86_64": "android-x64"}
# The game's own log tags in logcat (platform/sdl: __android_log_print) and the system's for a crash.
LOG_TAGS = ("Nebula", "NebulaGame", "libc", "DEBUG", "AndroidRuntime")
# The longest the runner waits for Android's exit record after the process is gone. The record is waited for, not for a
# time: it usually comes within tens of milliseconds, and a busy device can take far longer. A record that is not there
# after this long is no verdict on the game: the run's kind is tool ("the tablet gave no exit record").
EXIT_RECORD_SECONDS = 60.0
# How often the runner reads the game's step lines from the device's log while the game runs (an adb call each).
PROGRESS_POLL_SECONDS = 2.0
# The kept game data (B14 part 2): where, how much room must be left over, what a hash tool is called, the exit code of a hash that
# stays unequal (the gate's kind tool).
KEPT_DIR = "/data/local/tmp/nebula-test"
KEPT_SPARE_BYTES = 1 << 30
HASH_TOOLS = (("sha256", "sha256sum", 64), ("md5", "md5sum", 32))
EXIT_TOOL = 3
DATA_REGISTRY = os.environ.get("LUMA_TEST_DATA_REGISTRY", "D:/NebulaWork/build/game-data/registry.tsv")
# The start check's run folder (files/harness/<it>) and how long the game process may take to appear after am start.
START_CHECK = "start-check"
START_SECONDS = 60.0
# How long am start -W is waited for. It answers once the activity has shown its first frame; on Android 8 it never
# answers when the process ends before one (the start check's exit 3 on a device without Vulkan): past this the start is
# taken as made, and the process watch that follows gives the verdict.
AM_START_SECONDS = 20.0
# The first API level with ApplicationExitInfo (Android 11). Below it the end is read from the system's log, and an end
# that left no line there within LOG_RECORD_SECONDS of the process going is an exit with status 0 (log_exit_record).
EXIT_INFO_API = 30
LOG_RECORD_SECONDS = 3.0


class Device:
    api = None  # the device's API level (ro.build.version.sdk), read once by api_level

    def __init__(self, serial):
        sdk = os.environ.get("ANDROID_HOME") or os.path.join(os.environ.get("LOCALAPPDATA", ""), "Android", "Sdk")
        self.adb_path = os.path.join(sdk, "platform-tools", "adb")
        self.serial = serial
        self.exit_seen = ""  # what the last exit_record read, for the run's folder
        self.env = dict(os.environ, MSYS_NO_PATHCONV="1")

    def adb(self, *args, timeout=600, stdin=None):
        return subprocess.run([self.adb_path, "-s", self.serial] + list(args), capture_output=True, env=self.env,
                              timeout=timeout, stdin=stdin)

    def shell(self, command, timeout=600):
        r = self.adb("shell", command, timeout=timeout)
        return r.returncode, r.stdout.decode("utf-8", "replace")

    def shell_input(self, command, text, timeout=600):
        """A shell command with `text` on its standard input (Perfetto's config, frametimeline.py Capture)."""
        r = subprocess.run([self.adb_path, "-s", self.serial, "shell", command], input=text.encode("utf-8"), capture_output=True,
                           env=self.env, timeout=timeout)
        return r.returncode, r.stdout.decode("utf-8", "replace")

    def log_find(self, pid, text):
        """Whether the game process `pid` wrote a line holding `text` to the device's log, under any of the game's tags."""
        r = self.adb("logcat", "-d", "-v", "raw", "--pid=%s" % pid, "-e", re.escape(text), "-s", *LOG_TAGS, timeout=60)
        return r.returncode == 0 and text in r.stdout.decode("utf-8", "replace")

    def run_as(self, command, timeout=600):
        return self.shell("run-as %s sh -c '%s'" % (PACKAGE, command.replace("'", "'\\''")), timeout=timeout)

    def answers(self):
        return self.adb("get-state").stdout.strip() == b"device"

    def installed(self):
        code, out = self.shell("pm list packages %s" % PACKAGE)
        return ("package:%s" % PACKAGE) in out.split()

    def files(self):
        """The test app's files folder (Context.getFilesDir), as run-as sees it."""
        code, out = self.run_as("pwd")
        folder = out.strip().splitlines()[-1] if out.strip() else ""
        if code != 0 or not folder.startswith("/"):
            raise RuntimeError("run-as %s gave no folder (is the test app installed, and debuggable?): %s"
                               % (PACKAGE, out.strip()[:200]))
        return folder + "/files"

    def abi(self):
        return self.shell("getprop ro.product.cpu.abi")[1].strip()

    def api_level(self):
        """The device's API level, read once; 0 when it could not be read (then taken as one with ApplicationExitInfo)."""
        if self.api is None:
            code, out = self.shell("getprop ro.build.version.sdk")
            self.api = int(out.strip()) if code == 0 and out.strip().isdigit() else 0
        return self.api

    def start_activity(self, extras):
        """am start -W of the test app's game screen with `extras`: (code, answer). An am that has not answered in
        AM_START_SECONDS (Android 8's, for a process that ended before its first frame) is a start made: (0, ""), and
        the caller looks for the process with first_pid."""
        try:
            return self.shell("am start -W -n %s %s" % (ACTIVITY, extras), timeout=AM_START_SECONDS)
        except subprocess.TimeoutExpired:
            return 0, ""

    def first_pid(self):
        """After an am start that did not answer: the game process, or, when it is gone already (it started and ended
        while am start was waited for), the one the system's log of events last names starting (am_proc_start); ""
        when neither."""
        now = self.pid()
        if now:
            return now
        r = self.adb("logcat", "-d", "-b", "events", timeout=60)
        text = r.stdout.decode("utf-8", "replace") if r.returncode == 0 else ""
        started = re.findall(r"\bam_proc_start\b[^\[]*\[\d+,(\d+),\d+,%s," % re.escape(GAME_PROCESS), text)
        return started[-1] if started else ""

    def free_bytes(self, path="/data"):
        """Free room of the partition `path` is in (df), or None when df said nothing readable."""
        code, out = self.shell("df -k %s" % path)
        for line in reversed(out.strip().splitlines()):
            cells = line.split()
            if len(cells) >= 4 and cells[3].isdigit():
                return int(cells[3]) * 1024
        return None

    def size_of(self, path):
        """Size of a file on the device (the shell's view), or None when there is none."""
        code, out = self.shell("stat -c %%s %s 2>/dev/null" % path)
        text = out.strip()
        return int(text) if code == 0 and text.isdigit() else None

    def read_text(self, path):
        code, out = self.shell("cat %s 2>/dev/null" % path)
        return out if code == 0 else None

    def write_text(self, path, text):
        """A small text file (no quote in it) written on the device."""
        escaped = text.replace("\\", "\\\\").replace("\n", "\\n")     # printf reads the backslash escapes of its format
        code, out = self.shell("printf '" + escaped + "' > " + path)
        return code == 0

    def list_names(self, folder):
        code, out = self.shell("ls %s 2>/dev/null" % folder)
        return out.split() if code == 0 else []

    def remove_files(self, *paths):
        self.shell("rm -f " + " ".join(paths))

    def make_folder(self, folder):
        code, out = self.shell("mkdir -p %s && chmod 755 %s" % (folder, folder))
        return code == 0

    def move_file(self, source, target):
        code, out = self.shell("mv %s %s && chmod 644 %s" % (source, target, target))
        return code == 0

    def push_file(self, local, remote):
        """adb push: (ok, what adb said)."""
        r = self.adb("push", str(local), remote, timeout=3600)
        return r.returncode == 0, r.stderr.decode("utf-8", "replace").strip()[:200]

    def hash_of(self, path):
        """(algorithm, hex digest) of a file on the device, made by the first of HASH_TOOLS it has; (None, None) when it has none."""
        for algorithm, tool, width in HASH_TOOLS:
            code, out = self.shell("%s %s 2>/dev/null" % (tool, path), timeout=3600)
            words = out.split()
            if code == 0 and words and len(words[0]) == width and re.fullmatch(r"[0-9a-f]+", words[0]):
                return algorithm, words[0]
        return None, None

    def copy_into_app(self, source):
        """The file `source` (on the device, readable by the app) copied to the app's files/game/game.pak, on the device: (ok, what it said).
        First as the app itself (run-as cp); where that is refused, one shell line that reads the file and pipes it into the app."""
        code, out = self.run_as("mkdir -p files/game && cp %s files/game/game.pak.part && mv files/game/game.pak.part files/game/game.pak"
                                % source, timeout=3600)
        if code == 0:
            return True, ""
        first = out.strip()[:200]
        code, out = self.shell("cat %s | run-as %s sh -c 'mkdir -p files/game && cat > files/game/game.pak.part && "
                               "mv files/game/game.pak.part files/game/game.pak'" % (source, PACKAGE), timeout=3600)
        return code == 0, ("cp: %s; pipe: %s" % (first, out.strip()[:200])) if code != 0 else ""

    def app_pak_size(self):
        code, out = self.run_as("stat -c %s files/game/game.pak")
        text = out.strip()
        return int(text) if code == 0 and text.isdigit() else None

    def pak_header(self):
        """The first 64 bytes of the test app's game.pak (empty when it has none)."""
        r = self.adb("exec-out", "run-as %s sh -c 'head -c 64 files/game/game.pak 2>/dev/null'" % PACKAGE)
        return r.stdout if r.returncode == 0 else b""

    def pid(self, following=""):
        """The game process's pid, "" when there is none. pidof can name two: one still ending (a crash whose deep stack
        is being dumped, or the one restartGame replaces) beside a newer one. The one the run follows is kept while it is
        there, else the newest."""
        code, out = self.shell("pidof " + GAME_PROCESS)
        found = [word for word in out.split() if word.isdigit()] if code == 0 else []
        if not found:
            return ""
        return following if following in found else max(found, key=int)

    def log_tail(self, pid):
        """The last lines the game process `pid` wrote to the device's log under its tag, the host's step lines among them
        (luma_test.PROGRESS_LINE): what the runner sees of the game's progress while it runs. The game's stdout reaches
        logcat as tag Nebula (host_window_sdl.cpp); --pid keeps a process that took the place of another apart."""
        r = self.adb("logcat", "-d", "-v", "raw", "--pid=%s" % pid, "-t", "200", "-s", "Nebula")
        return r.stdout.decode("utf-8", "replace").replace("\r\n", "\n") if r.returncode == 0 else ""

    def crash_log(self, pid=""):
        """The game process's Java crash from the device's crash log ("FATAL EXCEPTION" and its stack, tag AndroidRuntime),
        "" when it has none: of process `pid`, or with no pid of whichever game process crashed (the runner clears the log
        before each start, so it is the run's). A process that crashed in Java can stay listed by pidof while Android
        shows its crash, and one that crashed at once may never be seen by pidof at all: it took no step, so neither the
        hang rule nor its end ends the run, and only this says it crashed."""
        r = self.adb("logcat", "-d", "-b", "crash", "-v", "raw", *(["--pid=%s" % pid] if pid else []), "-t", "60")
        text = r.stdout.decode("utf-8", "replace").replace("\r\n", "\n") if r.returncode == 0 else ""
        return java_crash(text)

    def exit_record(self, pid, clock=time.time, sleep=time.sleep):
        """Android's record of the game process's end (dumpsys activity exit-info): its exit status when it ended
        itself (reason 1, EXIT_SELF), 128 + the signal when a signal ended it (reason 2), 134 for a crash (reasons 4
        and 5, CRASH and CRASH_NATIVE: the abort the crash reporter raises); None when something else ended it.
        Android writes the record after the process is gone (tens of milliseconds later, more on a busy device), and
        first with reason 0 (UNKNOWN), its real reason and status following: until the record is there with a known
        reason this asks again, for up to EXIT_RECORD_SECONDS (read on `clock`, waited with `sleep`). Returns (found,
        code): found False is a record that never came, which is the tool's fault and no verdict on the game.
        Below EXIT_INFO_API the record is the system's log (log_exit_record)."""
        if 0 < self.api_level() < EXIT_INFO_API:
            return self.log_exit_record(pid, clock, sleep)
        began = clock()
        deadline = began + EXIT_RECORD_SECONDS
        pause = 0.1
        while True:
            code, out = self.shell("dumpsys activity exit-info " + PACKAGE)
            lines = out.splitlines() if code == 0 else []
            settling = False
            for i, line in enumerate(lines):
                if (" pid=%s " % pid) not in line + " " or i + 1 >= len(lines):
                    continue
                # What was read, for the run's folder (exit-info.txt).
                self.exit_seen = "pid %s: found after %.2f s\n%s\n%s\n" % (pid, clock() - began, line.strip(),
                                                                         lines[i + 1].strip())
                m = re.search(r"process=(\S+) reason=(\d+) .*status=(-?\d+)", lines[i + 1])
                if not m or m.group(1) != GAME_PROCESS:
                    return True, None
                reason, status = int(m.group(2)), int(m.group(3))
                if reason == 0 and clock() < deadline:
                    settling = True  # written, its reason not yet: asked again
                    break
                return True, {1: status, 2: 128 + status, 4: 134, 5: 134}.get(reason)
            if settling:
                sleep(0.1)
                continue
            if clock() >= deadline:
                self.exit_seen = "pid %s: no record after %.2f s; the last answer:\n%s" % (pid, clock() - began, out)
                return False, None
            # Asked again a little less often the longer it takes: adb calls do not hurry a record that is slow.
            sleep(pause)
            pause = min(1.0, pause * 1.5)

    def log_exit_record(self, pid, clock=time.time, sleep=time.sleep):
        """The end of process `pid` on Android 8 to 10, which keep no ApplicationExitInfo, from the system's log, as
        exit_record's codes: a crash, Java or native (the activity manager's am_crash), 134; an exit with a status other
        than 0 (Zygote, which reaps every app process: "Process <pid> exited cleanly (<status>)"), that status; a signal
        other than SIGKILL (Zygote: "exited due to signal (<n>)"), 128 + n; a kill (am_kill, or lmkd's killinfo), 137.
        Zygote writes no line for status 0 or for SIGKILL, and the process is reaped before pidof stops naming it: none of
        these lines within LOG_RECORD_SECONDS is an exit with status 0. Always found."""
        began = clock()
        crash = re.compile(r"\bam_crash\b[^\[]*\[\d+,%s," % pid)
        kill = re.compile(r"(\bam_kill\b[^\[]*\[\d+,%s,|\bkillinfo\b[^\[]*\[%s,)" % (pid, pid))
        zygote = re.compile(r"Process %s (exited cleanly|exited due to signal) \((\d+)\)" % pid)
        while True:
            events = self.adb("logcat", "-d", "-b", "events", timeout=60).stdout.decode("utf-8", "replace").splitlines()
            reaped = self.adb("logcat", "-d", "-s", "Zygote", timeout=60).stdout.decode("utf-8", "replace").splitlines()
            line = next((e for e in events if crash.search(e)), None)
            code = 134 if line else None
            if code is None:
                line = next((z for z in reaped if zygote.search(z)), None)
                if line:
                    m = zygote.search(line)
                    code = int(m.group(2)) + (128 if m.group(1) == "exited due to signal" else 0)
            if code is None:
                line = next((e for e in events if kill.search(e)), None)
                code = 137 if line else None
            if code is not None or clock() >= began + LOG_RECORD_SECONDS:
                said = line.strip() if line else "no crash, kill or Zygote line in %.1f s: status 0" % (clock() - began)
                self.exit_seen = "pid %s (API %d, the system's log): %s\n" % (pid, self.api_level(), said)
                return True, 0 if code is None else code
            sleep(0.5)


def end_before_replaced(device, old_pid, clock=time.time, sleep=time.sleep):
    """Another game process has taken the place of the run's `old_pid`: restartGame's new one (restartGame ends the old
    one with SIGKILL, 137, after starting it), or one Android started while the run's was still ending after a crash.
    The old one's record says which: the code it ended with when that was not restartGame's (the run's end), else None
    (the new process is the run's)."""
    found, code = device.exit_record(old_pid, clock, sleep)
    return code if found and code is not None and code != 137 else None


# What a start check that ended without the game's end shows: the system's lines about starting the app and the
# app's own, from the log since the check's am start.
START_LOG_TAGS = ("ActivityManager", "ActivityTaskManager", "Zygote", "linker", "nativeloader") + LOG_TAGS
START_LOG_LINES = 150
# The system's record of the activity's life and the process's end (logcat's events buffer), for a start check whose
# process ended other than by its own exit: am_* and wm_* lines naming the test app, and every kill and process death.
LIFE_EVENT_KILLS = ("am_kill", "am_proc_died", "am_low_memory", "am_anr", "am_crash", "killinfo")  # killinfo: lmkd's kill
LIFE_LINES = 80
# A start check's read of the device's log: a log service that stops answering (the emulator's, once, after the game's
# process was killed) is named after this long, not waited for, so the check's verdict and what it saw still print.
LOG_SECONDS = 60
COPY_SECONDS = 120  # the run's folder read back: some 16 MB of it, a second or two
LOG_STUCK = "the device's log did not answer"


# A start check whose game process went with no exit record (main's Check 47583228552: the process gone, exit-info empty
# for 60 s, the log not answering): whether Android itself started again under the game, which ends every app and takes
# the exit records with it. The system server counts its starts (SystemServer: sys.system_server.start_count); once the
# device answers again (at most SYSTEM_BACK_SECONDS), a count above the one read at the check's start is a restart, and
# the drop box keeps why across it (a watchdog's or a crash's entry).
SYSTEM_STARTS = "sys.system_server.start_count"
SYSTEM_BACK_SECONDS = 180
SYSTEM_DROPBOX_TAGS = ("system_server_watchdog", "system_server_crash", "system_server_native_crash", "system_server_anr",
                       "system_server_lowmem", "SYSTEM_TOMBSTONE", "SYSTEM_RESTART")
SYSTEM_DROPBOX_LINES = 60
# The device's free memory, read every MEMORY_EVERY seconds while the check runs; the last MEMORY_KEPT readings print on a
# red, so a red during memory pressure says so.
MEMORY_EVERY = 5.0
MEMORY_KEPT = 12


def quiet_shell(device, command, timeout=30):
    """A shell command that may meet a device that stopped answering: (code, text), (None, "") at its time-out."""
    try:
        return device.shell(command, timeout=timeout)
    except subprocess.TimeoutExpired:
        return None, ""


def system_starts(device):
    """The system server's start count, None when the device does not say."""
    code, out = quiet_shell(device, "getprop " + SYSTEM_STARTS)
    text = out.strip()
    return int(text) if code == 0 and text.isdigit() else None


def free_memory(device):
    """MemAvailable and SwapFree from /proc/meminfo, in MB, as one short line ("" when the device does not say)."""
    code, out = quiet_shell(device, "grep -E '^(MemAvailable|SwapFree):' /proc/meminfo")
    found = dict((m.group(1), int(m.group(2)) // 1024) for m in re.finditer(r"(MemAvailable|SwapFree):\s+(\d+) kB", out or ""))
    return " ".join("%s %d MB" % (k, v) for k, v in sorted(found.items())) if code == 0 else ""


def system_view(device, before, clock=time.time, sleep=time.sleep):
    """What happened to Android when the game went with no exit record: waits (at most SYSTEM_BACK_SECONDS) until the device
    answers with its system server's start count and a drop box, then says whether the system server started again since
    the check began (`before`, its count then) and prints the drop box's system entries."""
    began = clock()
    now, box = None, False
    while True:
        now = system_starts(device)
        if now is not None:
            code, out = quiet_shell(device, "service check dropbox")
            box = code == 0 and ": found" in out
            if box:
                break
        if clock() >= began + SYSTEM_BACK_SECONDS:
            break
        sleep(2.0)
    if now is None:
        said = "the device gave no system server start count for %d s after the game's end" % SYSTEM_BACK_SECONDS
    elif before is not None and now > before:
        said = ("Android's system server started again during the check (its start count %d at the start, %d after): the "
                "system restarted under the game, which ends every app and its exit record" % (before, now))
    else:
        said = "Android's system server did not start again (its start count %s at the start, %d after)" % (before, now)
    if not box:
        return said + "\nthe drop box did not answer"
    code, listing = quiet_shell(device, "dumpsys dropbox", timeout=60)
    entries = [line.strip() for line in (listing or "").splitlines()
               if re.match(r"\d{4}-\d\d-\d\d \d\d:\d\d:\d\d (\S+) \(", line) and line.split()[2] in SYSTEM_DROPBOX_TAGS]
    said += "\nthe drop box's system entries (%d): %s" % (len(entries), "; ".join(entries[-10:]) or "none")
    for tag in sorted(set(line.split()[2] for line in entries)):
        code, out = quiet_shell(device, "dumpsys dropbox --print " + tag, timeout=60)
        lines = (out or "").strip().splitlines()
        said += "\n%s (the first %d of %d lines):\n%s" % (tag, min(len(lines), SYSTEM_DROPBOX_LINES), len(lines),
                                                         "\n".join(lines[:SYSTEM_DROPBOX_LINES]))
    return said


def memory_seen(readings):
    """The free memory read during the check, for a red."""
    return "the device's free memory during the check (every %g s, the last %d): %s" % (
        MEMORY_EVERY, len(readings), "; ".join("%.0f s %s" % r for r in readings) or "none read")


def read_log(device, *args):
    """logcat with `args` (a read or a clear): its text, or a line saying it did not answer in LOG_SECONDS."""
    try:
        return device.adb("logcat", *args, timeout=LOG_SECONDS).stdout.decode("utf-8", "replace")
    except subprocess.TimeoutExpired:
        return "%s in %d s (logcat %s)\n" % (LOG_STUCK, LOG_SECONDS, " ".join(args))


def device_state(device):
    """The device at a start check's time-out: the test app's processes, the activity on top, and the log's lines about
    the start, so a red names whether Android started the process at all and why not."""
    code, ps = device.shell("ps -A -o PID,PPID,S,NAME")
    mine = [line for line in ps.splitlines()[1:] if PACKAGE in line]
    code, top = device.shell("dumpsys activity activities")
    resumed = [line.strip() for line in top.splitlines() if "ResumedActivity" in line][:4]
    log = read_log(device, "-d", "-v", "brief", "-s", *START_LOG_TAGS)
    lines = log.strip().splitlines()[-START_LOG_LINES:]
    return ("the test app's processes: %s\nthe activity on top: %s\nthe log since am start (%d lines, the last %d):\n%s"
            % ("; ".join(" ".join(line.split()) for line in mine) or "none",
               "; ".join(resumed) or "none", len(log.strip().splitlines()), len(lines), "\n".join(lines)))


def life_events(device):
    """What the system did to the test app since the start check's am start (logcat -b events): which activity was
    paused, stopped, finished or made again, and who ended the process (a kill names its reason), so a start check ended
    by a signal says whether the system or the game ended it."""
    log = read_log(device, "-d", "-b", "events", "-v", "brief")
    lines = [line for line in log.strip().splitlines()
             if PACKAGE in line or any(kill in line for kill in LIFE_EVENT_KILLS) or line.startswith(LOG_STUCK)]
    return ("the activity's life and the process's end (logcat events, %d lines, the last %d):\n%s"
            % (len(lines), min(len(lines), LIFE_LINES), "\n".join(lines[-LIFE_LINES:]) or "none"))


def java_crash(text):
    """The game process's crash a crash log holds, from its "FATAL EXCEPTION" line to the next one or the end; "" when it
    holds none (another process's crash is not the game's)."""
    for part in re.split(r"(?=FATAL EXCEPTION)", text):
        if part.startswith("FATAL EXCEPTION") and ("Process: %s," % GAME_PROCESS) in part:
            return part.strip()
    return ""


def start_check(device, frames, limit, clock=time.time, sleep=time.sleep):
    """The start check on the device (start-check above): (code, what was seen). code is the game process's exit code
    from Android's record (0 passes), None when no end was read: the test app missing, a start refused, a process that
    never appeared, one still running at the limit (stopped), or an end Android gave no code for."""
    if not device.installed():
        return None, "the test app %s is not installed" % PACKAGE
    folder = "files/harness/" + START_CHECK
    code, out = device.run_as("rm -rf %s && mkdir -p %s/settings %s/appdata" % (folder, folder, folder))
    if code != 0:
        return None, "the start check's folder could not be made: %s" % out.strip()[:200]
    device.shell("am force-stop " + PACKAGE)
    read_log(device, "-c")
    read_log(device, "-b", "events", "-c")
    starts = system_starts(device)
    began = clock()
    code, out = device.start_activity("--es nebula.harness %s --ei nebula.start_check %d" % (START_CHECK, frames))
    if code != 0 or "Error" in out:
        return None, "am start: %s" % out.strip()[:300]
    game_pid = device.first_pid() if not out else ""
    memory, memory_at = [], began
    while clock() < began + limit:
        if clock() >= memory_at:
            memory = (memory + [(clock() - began, free_memory(device) or "not read")])[-MEMORY_KEPT:]
            memory_at += MEMORY_EVERY
        now_pid = device.pid(game_pid)
        if now_pid:
            game_pid = now_pid
        elif game_pid:
            found, ended = device.exit_record(game_pid, clock, sleep)
            if not found and device.pid(game_pid) == game_pid:
                continue  # pidof's answer lost, not the process
            if not found:
                return None, "\n".join((device.exit_seen, system_view(device, starts, clock, sleep), memory_seen(memory),
                                         life_events(device)))
            if ended is not None and ended > 128:
                return ended, "\n".join((device.exit_seen, memory_seen(memory), life_events(device)))
            return ended, device.exit_seen if ended == 0 else device.exit_seen + "\n" + memory_seen(memory)
        elif clock() > began + START_SECONDS:
            return None, "the game process %s never appeared in %d seconds\n%s\n%s" % (
                GAME_PROCESS, START_SECONDS, device_state(device), memory_seen(memory))
        sleep(0.25)
    seen = device_state(device)
    device.shell("am force-stop " + PACKAGE)
    return None, "the start check did not end in %d seconds; stopped\n%s\n%s" % (limit, seen, memory_seen(memory))


def apk_package(apk):
    """The application id an APK installs as: the package attribute of AndroidManifest.xml's <manifest> element, read from
    the compiled (binary) XML in the archive. None when the file is no APK or the manifest cannot be read."""
    import struct
    import zipfile
    try:
        with zipfile.ZipFile(apk) as archive:
            data = archive.read("AndroidManifest.xml")
    except (OSError, KeyError, zipfile.BadZipFile):
        return None
    if len(data) < 8 or struct.unpack_from("<H", data, 0)[0] != 0x0003:
        return None
    strings = []
    at = struct.unpack_from("<H", data, 2)[0]
    while at + 8 <= len(data):
        kind, head, size = struct.unpack_from("<HHI", data, at)
        if size < 8 or at + size > len(data):
            return None
        if kind == 0x0001:  # the string pool
            count, _, flags, start = struct.unpack_from("<IIII", data, at + 8)
            utf8 = bool(flags & 0x100)
            for n in range(count):
                pos = at + start + struct.unpack_from("<I", data, at + head + n * 4)[0]
                if utf8:
                    pos += 2 if data[pos] & 0x80 else 1  # the length in characters
                    length = data[pos]
                    if length & 0x80:
                        length = ((length & 0x7F) << 8) | data[pos + 1]
                        pos += 1
                    strings.append(data[pos + 1:pos + 1 + length].decode("utf-8", "replace"))
                else:
                    length = struct.unpack_from("<H", data, pos)[0]
                    if length & 0x8000:
                        length = ((length & 0x7FFF) << 16) | struct.unpack_from("<H", data, pos + 2)[0]
                        pos += 2
                    strings.append(data[pos + 2:pos + 2 + length * 2].decode("utf-16-le", "replace"))
        elif kind == 0x0102:  # an element's start: the first is <manifest>
            name, attr_start, attr_size, attr_count = struct.unpack_from("<IHHH", data, at + 20)
            if name >= len(strings) or strings[name] != "manifest":
                return None
            for n in range(attr_count):
                ns, attr, raw, _, _, kind_of, value = struct.unpack_from("<IIIHBBI", data, at + 16 + attr_start + n * attr_size)
                if ns == 0xFFFFFFFF and attr < len(strings) and strings[attr] == "package":
                    index = raw if raw != 0xFFFFFFFF else (value if kind_of == 0x03 else None)
                    return strings[index] if index is not None and index < len(strings) else None
            return None
        at += size
    return None


# The test app's runtime permissions (platform/android/app/src/main/AndroidManifest.xml), granted before each run as
# `adb install -g` grants them: a test that opens the microphone or a camera would otherwise leave the system's question
# over the game screen, unanswered on an unattended device, and no later start would draw (12-07: 96 runs, 5 hours).
RUNTIME_PERMISSIONS = ("android.permission.RECORD_AUDIO", "android.permission.CAMERA",
                       "android.permission.POST_NOTIFICATIONS")  # Android 13 on; refused harmlessly before


def grant_permissions(device):
    for permission in RUNTIME_PERMISSIONS:
        device.shell("pm grant %s %s" % (PACKAGE, permission))


def install_test_app(device, apk):
    """adb install -r of `apk` once its own id is PACKAGE: adb installs by the APK's id, so a player's build (dev.nebula.galaxy)
    would replace the player's game. Returns adb's last line; raises SystemExit, before adb is asked, for any other APK."""
    found = apk_package(apk)
    if found != PACKAGE:
        raise SystemExit("refused: %s installs as %s, not the test app %s (nothing was installed)" % (
            apk, found or "an unreadable id", PACKAGE))
    r = device.adb("install", "-r", apk)
    said = (r.stdout + r.stderr).decode("utf-8", "replace").strip().splitlines()
    return said[-1] if said else "adb install said nothing"


def device_lock(path, who):
    """The device's lock (a folder, made at once or not at all): None when taken, else who holds it. The holder line ends with this
    process's `since T pid N` (tools/gate/lockholder.py); a holder whose process has ended loses the lock, with one printed line, so that a
    run that died with it does not keep the tablet away for ever. A line with no pid (taken by hand) holds until it is freed."""
    if path is None:
        return None
    gate = str(pathlib.Path(__file__).resolve().parents[1] / "gate")
    sys.path.insert(0, gate)
    try:
        import lockholder
        import measure_wait
    finally:
        sys.path.remove(gate)
    lock = pathlib.Path(path)
    for _ in range(3):
        try:
            lock.mkdir()
        except FileExistsError:
            holder = lock / "holder.txt"
            text = holder.read_text(encoding="utf-8", errors="replace").strip() if holder.exists() else "unknown"
            old = lockholder.gone(text, measure_wait.process_alive, lockholder.process_started)
            if old is not None and old != os.getpid():
                print("luma_test_android.py: the device lock %s was held by pid %d, which has ended: taken over (%s)" % (lock, old, text),
                      flush=True)
                shutil.rmtree(lock, ignore_errors=True)
                continue
            return text
        (lock / "holder.txt").write_text("%s %s %s\n" % (who, datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"), lockholder.named()),
                                         encoding="utf-8")
        return None
    return "the device lock could not be taken"


def release_lock(path):
    if path is not None and pathlib.Path(path).is_dir():
        shutil.rmtree(path)


def host_for(abi):
    """luma_test.py's HOST for an Android device of this ABI."""
    platform_name = ABIS.get(abi)
    if platform_name is None:
        raise SystemExit("the device's ABI %s is not one the app is built for (%s)" % (abi, ", ".join(ABIS)))
    host = {"platform": platform_name, "exes": {"vulkan": "GameActivity"}, "game": "libsmg_game.so",
            "plain": "libsmg_game_plain.so", "extension": "libnebula_test_extension.so", "importer": None,
            "importer_exe": "nebula-import", "half": "luma-test.so", "ending": ".so"}
    host["code"] = "code/%s/mod%s" % (host["platform"], host["ending"])
    return host


def run_one(lt, device, test, args, run_folder, previous, clock=time.time, sleep=time.sleep):
    """luma_test.run_one on an Android device: the same layout, the start over adb. A failure while the device no
    longer answers adb (unplugged, asleep with USB off) is lt.DeviceLost: the device went, not the test."""
    try:
        return run_on_device(lt, device, test, args, run_folder, previous, clock, sleep)
    except (lt.SetupFailed, RuntimeError, OSError, subprocess.TimeoutExpired) as error:
        if not device.answers():
            raise lt.DeviceLost("%s left adb during the test (%s)" % (device.serial, str(error)[:160])) from error
        raise


def frame_timeline_capture(device, run_folder, limit, clock):
    """With LUMA_TEST_FRAMETIMELINE=1 (tools/gate/pace.py sets it for a device run): the run's FrameTimeline capture
    (tools/gate/frametimeline.py Capture: Perfetto's trace and SurfaceFlinger's records into the run's folder, from the
    harness's frame 0 to the run's end), else None."""
    if os.environ.get("LUMA_TEST_FRAMETIMELINE") != "1":
        return None
    gate = str(pathlib.Path(__file__).resolve().parents[1] / "gate")
    if gate not in sys.path:
        sys.path.insert(0, gate)
    import frametimeline
    return frametimeline.Capture(device, run_folder, PACKAGE, limit, clock)


# The renderer's pipeline library in a run's appdata. Without one each start on the tablet makes 6,570 pipelines before its first frame:
# 16 to 17 s of a test of 2 s (12-16). run --warm FOLDER gives a run the library an earlier one left there. The renderer itself judges
# it (its programs, its settings, the driver) and says in the run's log whether it was good; one that was not is replaced.
PIPELINES = "shadercache"
STALE_WARM = ("no cache file of the renderer's own", "the driver's cache is new or was refused", "the cache is another build's programs'",
              "the cache was written before the start's set was whole")


def keep_warm(run_folder, warm, log):
    """Keeps the run's pipeline library for later runs when it had none that was good. One made for other settings is not kept: the
    tests' usual settings are what the folder is for."""
    made = run_folder / "appdata" / PIPELINES
    if not made.is_dir() or not any(why in log for why in STALE_WARM) or " prepared by " not in log:
        return False
    part = warm.with_name(warm.name + ".part-%d" % os.getpid())
    shutil.rmtree(part, ignore_errors=True)
    shutil.copytree(made, part / PIPELINES)
    shutil.rmtree(warm, ignore_errors=True)
    os.replace(part, warm)
    return True


def write_window(test, run_folder):
    """A window the test names (its pictures' size, which its boxes and references are in) as the run's window.txt: the
    test app draws the game in a surface of that size (Harness.java window), the screen showing it stretched. A test
    that names none plays at the screen's size (the tablet's tour) and has no window.txt."""
    path = pathlib.Path(run_folder) / "window.txt"
    if test.get("window_named"):
        path.write_text("%d %d\n" % tuple(test["window"]), encoding="utf-8", newline="\n")
    elif path.exists():
        path.unlink()


def carry_device_data(lt, previous, run_folder):
    """continue_from on a device: the mods' data and the Exchange folder as the test before left them (lt.CARRIED_DATA).
    The test app keeps them in the run's appdata itself (appdata/mod-data, as the device's run folder comes back), not in
    appdata/Nebula as a computer's game (lt.run_data_folder): carried from there, a continued test found none (12-07:
    2258b-dotted-data-next and 2314-written-at-end read LUMA_E_NOT_FOUND on the tablet)."""
    for sub in lt.CARRIED_DATA:
        source = previous / "appdata" / sub
        if source.is_dir():
            shutil.copytree(source, run_folder / "appdata" / sub, symlinks=True)


# The device folder a run played in (harness/<name>), kept in its run folder: a test continued from it plays in the same
# folder. The game's cook of the mods (host_main.cpp, mods.signature) names each source file by its path and time, so a
# continued test in a folder of another name found every mod changed and prepared their files again, then started again
# (12-07: 1171-choose-again started twice and 1173-option-changed restarted for the cook, not for the layers, on the tablet).
DEVICE_FOLDER = "device-folder.txt"


def device_folder_name(test, previous, now=None):
    """The run's folder name on the device: the continued test's own (previous's DEVICE_FOLDER), else <test>-<HHMMSS>."""
    if previous is not None and (previous / DEVICE_FOLDER).is_file():
        kept = (previous / DEVICE_FOLDER).read_text(encoding="utf-8").strip()
        if kept and kept[0].isalnum() and all(c.isalnum() or c in "._-" for c in kept):
            return kept
    now = now or datetime.datetime.now()
    return "".join(c if c.isalnum() or c in "._-" else "_" for c in ("%s-%s" % (test["name"], now.strftime("%H%M%S")))[:64])


def run_on_device(lt, device, test, args, run_folder, previous, clock=time.time, sleep=time.sleep):
    for m in test["mods"]:
        if m["install"] == "import":
            raise lt.HarnessError("install import: the Android app imports with its own screen, not a start argument")
    if test["hidden"]:
        raise lt.HarnessError("hide_game_files: the device's game is the app's own")
    if test["safe_start"] == "asked":
        raise lt.HarnessError("safe_start asked: the Android game screen takes no start arguments from a run")
    disc = test.get("disc")
    if disc is not None:
        have = lt.pak_disc_of(device.pak_header())
        if have != disc:
            raise lt.NotRun("needs disc %s: the device's game is %s" % (disc, have or "of no known disc"))
    bin_folder = pathlib.Path(args.bin).resolve()
    for need in (lt.HOST["game"], lt.HOST["extension"]):
        if not (bin_folder / need).is_file():
            raise lt.HarnessError("the bin folder has no %s" % need)
    if run_folder.exists():
        shutil.rmtree(run_folder)
    for sub in ("pictures", "saves", "settings", "appdata"):
        (run_folder / sub).mkdir(parents=True)
    settings = run_folder / "settings"
    if previous is not None:
        for sub in ("saves", "settings"):
            shutil.rmtree(run_folder / sub)
            shutil.copytree(previous / sub, run_folder / sub)
        carry_device_data(lt, previous, run_folder)
    warm = None if test["fresh"] or not getattr(args, "warm", None) else pathlib.Path(args.warm)
    given = bool(warm) and (warm / PIPELINES).is_dir()
    if given:
        shutil.copytree(warm / PIPELINES, run_folder / "appdata" / PIPELINES, dirs_exist_ok=True)
    lt.place_saves(test, run_folder)
    # The libraries the app carries are the ones the run starts; their hashes are the bin folder's, built with them.
    frozen = {name: lt.sha256(bin_folder / name) for name in (lt.HOST["game"], lt.HOST["extension"])}
    if not test["bare"]:
        frozen[lt.HOST["half"]] = lt.sha256(bin_folder / lt.HOST["half"])
        lt.install_game_half(settings, bin_folder / lt.HOST["half"])
    # Both ends of a connection a test opens are in the game on the device: a port free here is one its other end is told, and one taken
    # there is refused to the mod that listens, which its test sees. (Until 12-16 no port was picked and nine example tests never ran.)
    placed, imports = lt.place_mods(test, settings, previous, frozen)
    assert not imports, imports
    lt.write_run_settings(test, settings)
    # No sound from the device either: Harness.java sets GALAXY_AUDIO_WAV_DUMP_ONLY on every run itself. env.txt holds the
    # test's GALAXY_TEST_ hooks only, the names Harness.java takes from it; another name stops the game at its start (from
    # 12-16 to 12-18 the background mode's no-sound line written here stopped every tablet run started in it).
    hooks = [a for a in test.get("settings", []) if a.partition("=")[0] in lt.TEST_HOOKS]
    if hooks:
        (run_folder / "env.txt").write_text("".join(h + "\n" for h in hooks), encoding="utf-8", newline="\n")
    # The game's --diagnostics, which the game screen reads from diagnostics.txt (Harness.java): a timeline is
    # written to the run's folder as on the desktop.
    diagnostics = lt.run_diagnostics(test, args)
    if diagnostics:
        (run_folder / "diagnostics.txt").write_text(",".join(diagnostics) + "\n", encoding="utf-8", newline="\n")
    write_window(test, run_folder)
    name = device_folder_name(test, previous)
    app_files = device.files()
    remote = "%s/harness/%s" % (app_files, name)
    (run_folder / "plan.txt").write_text(lt.plan_text(test, remote), encoding="utf-8", newline="\n")
    limit = int(math.ceil(test["limit"]))

    archive = run_folder.parent / (run_folder.name + ".out.tar")
    with tarfile.open(archive, "w") as tar:
        tar.add(run_folder, arcname=name)
    pushed = "/data/local/tmp/luma-%s.tar" % name
    r = device.adb("push", str(archive), pushed)
    archive.unlink()
    if r.returncode != 0:
        raise lt.SetupFailed("adb push: %s" % r.stderr.decode("utf-8", "replace").strip()[:200])
    code, out = device.run_as("mkdir -p %s/harness && cd %s/harness && rm -rf %s && tar -xf %s" % (app_files, app_files, name, pushed))
    device.shell("rm -f " + pushed)
    if code != 0:
        raise lt.SetupFailed("the run's folder could not be unpacked on the device: %s" % out.strip()[:200])

    grant_permissions(device)
    device.shell("am force-stop " + PACKAGE)
    device.adb("logcat", "-c")
    device.adb("logcat", "-b", "crash", "-c")  # a crash in it after this is the run's (crash_log with no pid)
    began = clock()
    code, out = device.start_activity("--es nebula.harness %s --ei nebula.seconds %d" % (
        name, limit + int(lt.HANG_SECONDS) + 30))
    if code != 0 or "Error" in out:
        raise lt.SetupFailed("am start: %s" % out.strip()[:300])
    ended, game_pid, gone, starts = None, device.first_pid() if not out else "", False, 1
    # The game's progress is read from the device's log (lt.Progress). The limit is when the runner looks at how the run
    # stands, judged by the steps as on a PC (luma_test.py watch_run, evaluate): the game's own --seconds is set beyond it.
    # Hung when no step came for lt.HANG_SECONDS while the process lived; a limit that passes in a pause waits for steps to
    # come again or for the hang; one that passes with the game stepping, or with no step ever, ends the game (limit_hit).
    progress = lt.Progress(None, clock)
    capture = frame_timeline_capture(device, run_folder, limit, clock)
    looked, hung, no_record, limit_hit = None, None, False, False
    deadline = began + limit
    while True:
        past = clock() >= deadline
        if past and not game_pid:
            break  # the game never appeared
        now_pid = device.pid(game_pid)
        if now_pid and game_pid and now_pid != game_pid:
            old_end = end_before_replaced(device, game_pid, clock, sleep)
            if old_end is not None:
                # The run's process ended (a crash) and another started in its place before this look: the run ended
                # there, and the other is stopped before the run's folder is read back.
                (run_folder / "exit-info.txt").write_text(device.exit_seen, encoding="utf-8")
                device.shell("am force-stop " + PACKAGE)
                ended, gone = old_end, True
                break
            # The game started again (GameActivity.restartGame) between two looks: the new process is the run's.
            starts += 1
            deadline = clock() + limit
            past = False
            progress.new_process()
            looked = None
        if now_pid:
            game_pid = now_pid
            if looked is None or past or clock() - looked >= PROGRESS_POLL_SECONDS:
                looked = clock()
                tail = device.log_tail(now_pid)
                progress.feed_lines(tail.split("\n"))
                crash = device.crash_log(now_pid)
                if crash:
                    # Crashed in Java, its process still listed: the run ends here as a crash (134, as Android's record
                    # of a CRASH end), not at its limit; the stack is kept in the run's folder.
                    (run_folder / "java-crash.txt").write_text(crash + "\n", encoding="utf-8")
                    device.shell("am force-stop " + PACKAGE)
                    ended, gone = 134, True
                    break
                if capture is not None:
                    capture.poll(now_pid, tail)
                quiet = progress.quiet()
                if quiet is not None and quiet >= lt.HANG_SECONDS:
                    # No step for that long, the process alive: hung. The game writes no dump on Android.
                    hung = {"seconds": int(quiet), "frame": progress.frame, "dumps": []}
                    break
                if past and not (quiet is not None and quiet > lt.STALL_SECONDS):
                    limit_hit = True
                    break
        elif not game_pid and (looked is None or past or clock() - looked >= PROGRESS_POLL_SECONDS):
            # No game process seen yet: one that crashed at once is in the crash log, its process maybe never listed.
            looked = clock()
            crash = device.crash_log()
            if crash:
                (run_folder / "java-crash.txt").write_text(crash + "\n", encoding="utf-8")
                device.shell("am force-stop " + PACKAGE)
                ended, gone = 134, True
                break
        elif game_pid:
            found, ended = device.exit_record(game_pid, clock, sleep)
            (run_folder / "exit-info.txt").write_text(device.exit_seen, encoding="utf-8")
            if not found and device.pid(game_pid) == game_pid:
                # pidof answered nothing for a process that is still there (adb's answer lost, not the process):
                # still running.
                continue
            # restartGame ends its process with SIGKILL (137) after starting the new one with the same extras.
            new_pid = ""
            if ended == 137:
                for _ in range(15):
                    new_pid = device.pid()
                    if new_pid:
                        break
                    sleep(1)
            if not new_pid:
                gone = True
                no_record = not found  # Android never wrote its record of the end: the tool's fault (kind tool)
                break
            starts += 1
            game_pid, ended = new_pid, None
            deadline = clock() + limit
            progress.new_process()
            looked = None
        sleep(0.5)
    if capture is not None:
        capture.finish(sleep)  # the trace ends with the play, before the game is stopped
    if not gone:
        if hung is None and not limit_hit and game_pid:
            progress.feed_lines(device.log_tail(game_pid).split("\n"))  # how the game stood
        device.shell("am force-stop " + PACKAGE)  # past its limit, or hung: stopped, and the verdict says so (code None)
        ended = None
    seconds = clock() - began

    back = run_folder.parent / (run_folder.name + ".back.tar")
    back.write_bytes(read_back(lt, device, "cd %s/harness && tar -cf - %s" % (app_files, name)))
    take_back(back, run_folder, name)
    back.unlink()
    (run_folder / DEVICE_FOLDER).write_text(name + "\n", encoding="utf-8", newline="\n")
    device.run_as("rm -rf %s/harness/%s" % (app_files, name))
    log = device.adb("logcat", "-d", "-v", "raw", "-s", *LOG_TAGS).stdout
    (run_folder / "run.log").write_bytes(log.replace(b"\r\n", b"\n"))
    if warm and ended == 0 and starts == 1:
        keep_warm(run_folder, warm, log.decode("utf-8", "replace"))
    return {"code": ended, "seconds": seconds, "frozen": frozen, "mods": placed, "exe": "GameActivity", "starts": starts,
            "warm": lt.started_warm(given, previous),
            "no_exit_record": no_record, **dict(progress.snapshot(), hung=hung, limit_hit=limit_hit)}


def read_back(lt, device, command):
    """The tar `command` writes in the app's folder, over adb. A copy that stands still (a stalled transfer, 12-27: the
    device's tar waited for good on adb) is ended after COPY_SECONDS and made once more: the folder is still there."""
    for _ in range(2):
        try:
            r = device.adb("exec-out", "run-as %s sh -c '%s'" % (PACKAGE, command), timeout=COPY_SECONDS)
        except subprocess.TimeoutExpired:
            continue
        if r.returncode == 0 and r.stdout:
            return r.stdout
    raise lt.SetupFailed("the run's folder could not be read back from the device")


def take_back(back, run_folder, name):
    """The run's folder as the device left it, from the tar `back` (its files under `name`): the saves, settings and
    appdata the tar holds replace the run folder's whole, so a file the game removed stays removed (a crash record it
    took, M-031: kept, a test continued from this one started with it again; a mod's data folder FORGET removed, 12-08:
    kept from the carried copy, 2258d-dotted-after-forget read it on the tablet). Only the run's own files (no absolute path, no ".."). Each
    file keeps the time the device gave it, so a continued test's mods are the files the game cooked (DEVICE_FOLDER)."""
    with tarfile.open(back) as tar:
        members = []
        for member in tar.getmembers():
            parts = pathlib.PurePosixPath(member.name).parts
            if not parts or parts[0] != name or ".." in parts or not (member.isfile() or member.isdir()):
                continue
            members.append((member, parts[1:]))
        for sub in ("saves", "settings", "appdata"):
            if any(rest[:1] == (sub,) for _, rest in members) and (run_folder / sub).exists():
                shutil.rmtree(run_folder / sub)
        for member, rest in members:
            target = run_folder.joinpath(*rest)
            if member.isdir():
                target.mkdir(parents=True, exist_ok=True)
            else:
                target.parent.mkdir(parents=True, exist_ok=True)
                with tar.extractfile(member) as source, open(target, "wb") as out_file:
                    shutil.copyfileobj(source, out_file)
                os.utime(target, (member.mtime, member.mtime))


def prepare(args):
    device = Device(args.device)
    if not device.answers():
        raise SystemExit("%s does not answer adb" % args.device)
    taken = device_lock(args.device_lock, args.who)
    if taken is not None:
        raise SystemExit("the device's lock %s is held: %s" % (args.device_lock, taken))
    try:
        # The APK's own id is read first (install_test_app): a build without -Debuggable is dev.nebula.galaxy, which adb
        # would install over the player's game.
        print("install:", install_test_app(device, args.apk))
        if not device.installed():
            raise SystemExit("the test app %s is not on the device after the install" % PACKAGE)
        push_pak(device, args.pak, getattr(args, "key", ""))
    finally:
        release_lock(args.device_lock)
    return 0


def kept_key(pak, given=""):
    """The key the game data goes by: `given`, else the registry's key for this file (tools/gate/gamedata.py: RMGE01-37-3aa6533b1f08),
    else the name of the folder it is in; only letters, digits, dot, dash and underscore."""
    key = given
    if not key:
        try:
            want = os.path.normcase(os.path.abspath(str(pak)))
            for line in pathlib.Path(DATA_REGISTRY).read_text(encoding="utf-8").splitlines()[1:]:
                cells = line.split("\t")
                if len(cells) >= 2 and os.path.normcase(os.path.abspath(cells[1])) == want:
                    key = cells[0]
                    break
        except OSError:
            pass
    key = key or pathlib.Path(pak).resolve().parent.name or "data"
    return re.sub(r"[^A-Za-z0-9._-]", "_", key)


def kept_paths(key):
    """(the kept file, its info file) of a key on the device."""
    return "%s/game-%s.pak" % (KEPT_DIR, key), "%s/game-%s.pak.info" % (KEPT_DIR, key)


def pc_hash(pak, algorithm):
    import hashlib
    digest = hashlib.new(algorithm)
    with open(pak, "rb") as f:
        for chunk in iter(lambda: f.read(8 << 20), b""):
            digest.update(chunk)
    return digest.hexdigest()


def read_info(text):
    """{'size': int, 'hash': (algorithm, hex) or None} of an info file, or None when it is not one."""
    if not text:
        return None
    found = {}
    for line in text.splitlines():
        cells = line.split()
        if len(cells) >= 2 and cells[0] == "size" and cells[1].isdigit():
            found["size"] = int(cells[1])
        elif len(cells) >= 2 and cells[0] == "hash":
            found["hash"] = (cells[1], cells[2]) if len(cells) >= 3 and cells[1] != "none" else None
    return found if "size" in found else None


def gb(n):
    return "%.1f GB" % (n / 1e9)


def ensure_kept(device, pak, key, say=print, pc_digest=pc_hash):
    """The game data kept on the device for `key`. Returns (how, kept path or None): `kept` (it was there, of the recorded size, with its
    info file), `pushed` (put there now, its hash made on the device and equal to the PC's, or its size only where the device has no hash
    tool), `streamed` (no room to keep it: nothing was kept, the caller pushes it the old way). A copy of another key is removed first.
    SystemExit(EXIT_TOOL-worded) when the hash stays unequal after a second push or a push fails."""
    size = pathlib.Path(pak).stat().st_size
    path, info_path = kept_paths(key)
    names = device.list_names(KEPT_DIR)
    stale = [n for n in names if n.startswith("game-") and n not in (path.rsplit("/", 1)[1], info_path.rsplit("/", 1)[1])]
    if stale:
        device.remove_files(*["%s/%s" % (KEPT_DIR, n) for n in stale])
        say("machine: removed the kept game data of another key: %s" % ", ".join(sorted(stale)))
    info = read_info(device.read_text(info_path)) if info_path.rsplit("/", 1)[1] in names else None
    on_device = device.size_of(path) if path.rsplit("/", 1)[1] in names else None
    if info is not None and on_device == info["size"] == size:
        return "kept", path
    if on_device is not None or info is not None:
        why = ("its size is %s, the recorded one %s, the pak's %d" % (on_device, info["size"] if info else "none", size)
               if info is not None else "it has no info file")
        say("machine: the kept game data %s is wrong (%s): it is pushed again" % (key, why))
        device.remove_files(path, info_path)
    free = device.free_bytes("/data")
    need = 2 * size + KEPT_SPARE_BYTES
    if free is not None and free < need:
        say("machine: not enough room to keep the game data on the tablet (%s free, the kept copy, the app's copy and 1 GB need %s): "
            "it goes into the app the old way for this run, nothing is kept" % (gb(free), gb(need)))
        return "streamed", None
    if not device.make_folder(KEPT_DIR):
        raise SystemExit("%s could not be made on the device" % KEPT_DIR)
    part = path + ".part"
    for attempt in (1, 2):
        ok, said = device.push_file(pak, part)
        if not ok:
            device.remove_files(part)
            raise SystemExit("the pak did not reach the device: %s" % said)
        algorithm, theirs = device.hash_of(part)
        if algorithm is None:
            say("machine: the tablet has no sha256sum and no md5sum: the kept game data %s is checked by its size only" % key)
            mine = None
        else:
            mine = pc_digest(pak, algorithm)
        got = device.size_of(part)
        if got != size or (algorithm is not None and theirs != mine):
            device.remove_files(part)
            if attempt == 1:
                say("machine: the pushed game data is not the PC's (size %s of %d, %s %s against %s): pushed once more" % (
                    got, size, algorithm or "no hash", theirs, mine))
                continue
            print("tool: the game data on the tablet is not the PC's after two pushes: size %s of %d, %s %s against %s" % (
                got, size, algorithm or "no hash", theirs, mine))
            raise SystemExit(EXIT_TOOL)
        break
    if not device.move_file(part, path):
        raise SystemExit("the kept game data could not be put in place on the device")
    record = "size %d\nhash %s %s\n" % (size, algorithm or "none", theirs or "") if algorithm else "size %d\nhash none\n" % size
    if not device.write_text(info_path, record):
        raise SystemExit("the info file of the kept game data could not be written on the device")
    say("pushed %s (%d bytes) to %s%s" % (pak, size, path, (", %s %s" % (algorithm, theirs)) if algorithm else ", size only"))
    return "pushed", path


def push_pak(device, pak, key="", say=print, clock=time.time):
    """The game.pak into the test app's files/game, checked by size (SystemExit with the reason when it did not get there). The data is
    kept on the device between runs and copied into the app there (ensure_kept); with no room to keep it, it is pushed to a temporary
    file and copied in, as it always was."""
    pak = pathlib.Path(pak)
    size = pak.stat().st_size
    key = kept_key(pak, key)
    began = clock()
    how, kept = ensure_kept(device, pak, key, say)
    if how == "streamed":
        # adb push (checked by size below), then copied in as the app: the app's own files take nothing from adb directly.
        # Streaming through `adb exec-in` stopped after 61 MB of 4 GB on Windows with exit 0.
        pushed = "/data/local/tmp/luma-game.pak"
        ok, said = device.push_file(pak, pushed)
        if not ok:
            device.remove_files(pushed)
            raise SystemExit("the pak did not reach the device: %s" % said)
        device.shell("chmod 644 " + pushed)
        ok, said = device.copy_into_app(pushed)
        device.remove_files(pushed)
    else:
        ok, said = device.copy_into_app(kept)
    if not ok:
        raise SystemExit("the pak could not be copied into the app's files: %s" % said)
    got = device.app_pak_size()
    if got != size:
        raise SystemExit("the device's game.pak is %s bytes, the pak %d" % (got if got is not None else "no", size))
    say("pak: %s (%d bytes) in %s's files/game (%s, %.1f s)" % (pak, size, PACKAGE, {"kept": "copied on the tablet",
                                                                                 "pushed": "pushed, then copied on the tablet",
                                                                                 "streamed": "pushed to a temporary file"}[how],
                                                              clock() - began))
    if how != "streamed":
        say("machine: game data kept on the tablet: %s, %s" % (key, gb(size)))


def push_data(args):
    """Puts the game.pak again into the test app that is already installed (the gate's check of the tablet's data, N-1079)."""
    device = Device(args.device)
    if not device.answers():
        raise SystemExit("%s does not answer adb" % args.device)
    taken = device_lock(args.device_lock, args.who)
    if taken is not None:
        raise SystemExit("the device's lock %s is held: %s" % (args.device_lock, taken))
    try:
        if not device.installed():
            raise SystemExit("%s is not installed: there is no app to push the data into" % PACKAGE)
        push_pak(device, args.pak, getattr(args, "key", ""))
    finally:
        release_lock(args.device_lock)
    return 0


def kept_report(device):
    """(key, size) of the game data kept on the device, or None: what the gate says of it at a landing's start."""
    names = device.list_names(KEPT_DIR)
    for name in sorted(names):
        if name.startswith("game-") and name.endswith(".pak"):
            info = read_info(device.read_text("%s/%s.info" % (KEPT_DIR, name)))
            size = device.size_of("%s/%s" % (KEPT_DIR, name))
            if info is not None and size == info["size"]:
                return name[len("game-"):-len(".pak")], size
    return None


def remove_kept(args):
    """remove --data: the kept game data (every game-*.pak and game-*.pak.info in KEPT_DIR) removed from the device, and nothing else."""
    device = Device(args.device)
    if not device.answers():
        print("%s does not answer adb: the kept game data could not be removed" % args.device)
        return 1
    names = [n for n in device.list_names(KEPT_DIR) if n.startswith("game-")]
    if not names:
        print("no game data is kept on the tablet")
        return 0
    device.remove_files(*["%s/%s" % (KEPT_DIR, n) for n in names])
    left = [n for n in device.list_names(KEPT_DIR) if n.startswith("game-")]
    print("kept game data removed: %s%s" % (", ".join(sorted(names)), ("; still there: " + ", ".join(left)) if left else ""))
    return 0 if not left else 1


def remove(args):
    if getattr(args, "data", False):
        return remove_kept(args)
    device = Device(args.device)
    if not device.answers():
        # Not "not installed": nothing is known of a device that does not answer, and the app may still be on it.
        print("%s does not answer adb: %s could not be removed" % (args.device, PACKAGE))
        return 1
    if not device.installed():
        print("%s is not installed" % PACKAGE)
        return 0
    r = device.adb("uninstall", PACKAGE)
    print("uninstall %s: %s" % (PACKAGE, (r.stdout + r.stderr).decode("utf-8", "replace").strip()))
    return 0 if not device.installed() else 1


def start_check_command(args):
    device = Device(args.device)
    if not device.answers():
        raise SystemExit("%s does not answer adb" % args.device)
    taken = device_lock(args.device_lock, args.who)
    if taken is not None:
        raise SystemExit("the device's lock %s is held: %s" % (args.device_lock, taken))
    try:
        if args.apk:
            print("install:", install_test_app(device, args.apk))
        code, seen = start_check(device, args.frames, args.limit)
        log = read_log(device, "-d", "-v", "brief", "-s", *LOG_TAGS)
        print(log.strip())
        print(seen.strip())
        print("start check: %s" % ("pass" if code == 0 else "FAILED (exit %s)" % code))
        return 0 if code == 0 else 1
    finally:
        release_lock(args.device_lock)


def main():
    # A self-test that starts this tool as a child process runs it under the live-state guard (tools/gate/selftest_guard.py).
    import pathlib as _pathlib
    import sys as _sys
    _gate = str(_pathlib.Path(__file__).resolve().parents[1] / "gate")
    _sys.path.insert(0, _gate)
    try:
        import selftest_guard
    finally:
        _sys.path.remove(_gate)
    selftest_guard.install_if_asked()
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="command", required=True)
    p = sub.add_parser("prepare")
    p.add_argument("--device", required=True)
    p.add_argument("--apk", required=True)
    p.add_argument("--pak", required=True)
    p.add_argument("--key", default="", help="the key of the game data (default: the registry's, else the pak's folder name)")
    p.add_argument("--who", default="?")
    p.add_argument("--device-lock", default=os.environ.get("LUMA_TEST_DEVICE_LOCK"))
    d = sub.add_parser("push-data")
    d.add_argument("--device", required=True)
    d.add_argument("--pak", required=True)
    d.add_argument("--key", default="")
    d.add_argument("--who", default="?")
    d.add_argument("--device-lock", default=os.environ.get("LUMA_TEST_DEVICE_LOCK"))
    r = sub.add_parser("remove")
    r.add_argument("--device", required=True)
    r.add_argument("--data", action="store_true", help="remove the game data kept on the tablet (and nothing else)")
    s = sub.add_parser("start-check")
    s.add_argument("--device", required=True)
    s.add_argument("--apk", default="", help="the test app to install first")
    s.add_argument("--frames", type=int, default=300)
    s.add_argument("--limit", type=int, default=300, help="seconds the check may take")
    s.add_argument("--who", default="?")
    s.add_argument("--device-lock", default=os.environ.get("LUMA_TEST_DEVICE_LOCK"))
    args = parser.parse_args()
    return {"prepare": prepare, "push-data": push_data, "remove": remove,
            "start-check": start_check_command}[args.command](args)


if __name__ == "__main__":
    sys.exit(main())
