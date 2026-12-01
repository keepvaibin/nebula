"""icarus_writer.py: a writer's build on the second PC, Icarus, so it does not wait for this PC (mend M-036).

    python -X utf8 -I tools/gate/icarus_writer.py [--folder WORK] [--unit NAME ...] [--no-android] [--out DIR]

Run from a step's work folder (--folder, else the folder of the current directory). The folder as it is, uncommitted and new files too
(ignored ones not; the folder, its index and its branches are not changed), is pushed to Icarus's mirror, to the ref from-pc/writer, and
built there: the Windows build (tools/gate/build_windows.ps1), the unit tests, and the Android test app as the gate builds it
(build_apk.ps1 -Debuggable -Harness, arm64, the release key given as '', the launcher's JVM tests). Without --unit every Windows unit
test, the game's and the Rust tests; with --unit only the named unit-test programs. Brought back to --out
(D:/NebulaWork/build/icarus/writer/<folder's name>): bins/ (what the tour and the engine tests take as --bin), android/Nebula.apk
(signed again here with this PC's debug key, as a build here is), android/test-bin-arm64-v8a/ (--android-bin), logs/, result.json.

The last line:  VERDICT pass (exit 0)    VERDICT fail (exit 1: a compiler's or a test's line, named above it)
                NOT JUDGED: ... build here as before (exit 2: Icarus away or busy, or the machine or this tool failed)

A speed measure on this PC: the part that runs here (the folder's snapshot and push, bringing the result back, signing the app)
waits while one runs and says so (measure_wait.py); it takes no lock. A measure that outlasts the wait: NOT JUDGED.

Locks: only D:/NebulaWork/plan/icarus.lock, which the gate's Icarus lane (icarus.py) takes too; none of this PC's other locks. The lane
goes first: when it asks (icarus.wanted_path), the run there is stopped, the lock freed, and the build starts again after the lane,
going on from what was built. Icarus's work folder and build folders are the lane's, so the first build there is no cold one.

The file runs on both PCs: with --there it is the run on Icarus (copied there by this PC's side, standard library only, so a branch made
before this file builds too); it calls the pushed tree's own build scripts.
"""
import argparse
import datetime
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile
import time
import xml.etree.ElementTree

HERE = pathlib.Path(__file__).resolve().parent

PASS, FAIL, ENV, NOT_RUN = "pass", "fail", "env", "not-run"
WRITER_REF = "refs/heads/from-pc/writer"         # the writer's own ref of the mirror, forced; never a branch of the repository's name
TASK = "NebulaWriter"                           # the writer's task on Icarus (icarus.WRITER_TASK)
STOP_FILE = "C:/NebulaWork/icarus/writer.stop"  # the run there ends when this file appears (icarus.WRITER_STOP)
REMOTE_RUNS = "C:/NebulaWork/icarus/writer"
OUT_ROOT = pathlib.Path("D:/NebulaWork/build/icarus/writer")
WAIT_MINUTES = 45.0                             # the longest the writer waits for the lane and for a busy Icarus, all waits together
RUN_MINUTES = 90.0                              # one run there; a cold build of everything took 63 minutes (11-29)
POLL_SECONDS = 10

# Icarus's folders (it has no D: drive; tools/gate/icarus_remote.py).
THERE_BUILD = "C:/NebulaWork/build/gate-Nebula"
THERE_DEPS = "C:/NebulaWork/deps"
BUILD_OPTIONS = ("-Dxc", "C:/NebulaWork/build/luma-bins/lh7/dxc", "-Ffx", "C:/NebulaWork/deps/ffx-fg/FidelityFX-SDK-1.1.4", "-Llvm",
                 "C:/Program Files/LLVM/bin", "-SccacheDir", "C:/NebulaWork/sccache", "-MeasureLock", "C:/NebulaWork/plan/measure.lock")
POWERSHELL = ("powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File")
LIMITS = {"build/windows": 2700, "unit": 900, "unit/rust": 900, "build/android": 3600}
STOPPED, TIMED_OUT = -9, 124
ERROR_LINE = re.compile(r"error C\d|error LNK|: error:|: fatal error|\berror: |^e: |\*\*\*Failed|\*\*\*Exception|\*\*\*Timeout|"
                        r"CMake Error|^error(\[E\d+\])?: |What went wrong|^FAILED:")


# The run on Icarus --------------------------------------------------------------------------------------------------------


def read(log):
    try:
        return pathlib.Path(log).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def first_error(text):
    """The line of a log that says what the compiler or a test refused, "" for none. A `FAILED:` line only where nothing else says."""
    found = [l.strip() for l in text.splitlines() if ERROR_LINE.search(l.rstrip()) and not l.startswith("sccache: error")]
    named = [l for l in found if not l.startswith("FAILED:")]
    return (named or found or [""])[0][:300]


def last_line(text):
    lines = [l.strip() for l in text.splitlines() if l.strip()]
    return lines[-1][:300] if lines else "no output"


def run_stoppable(command, log, timeout, cwd=None, env=None, stop=STOP_FILE):
    """Runs a program, its output in `log`; ends it and its children (taskkill /T) when the stop file appears (STOPPED) or after
    `timeout` seconds (TIMED_OUT)."""
    with open(log, "wb") as out:
        process = subprocess.Popen([str(c) for c in command], stdout=out, stderr=subprocess.STDOUT, stdin=subprocess.DEVNULL, cwd=cwd,
                                   env=env)
        end = time.time() + timeout
        while True:
            try:
                return process.wait(timeout=0.5)
            except subprocess.TimeoutExpired:
                pass
            why = STOPPED if pathlib.Path(stop).exists() else TIMED_OUT if time.time() >= end else None
            if why is not None:
                subprocess.run(["taskkill", "/T", "/F", "/PID", str(process.pid)], capture_output=True)
                process.kill()
                process.wait()
                return why


class There:
    """The steps on Icarus. OUT/result.json is written after each: {"commit", "complete", "steps": {name: {state, detail, seconds,
    log}}}; the logs in OUT/logs; the programs and the test app copied to OUT only when their step passed."""

    def __init__(self, tree, commit, build, out, units, android, run=run_stoppable, stop=STOP_FILE):
        self.tree, self.build, self.out = pathlib.Path(tree), pathlib.Path(build), pathlib.Path(out)
        self.units, self.android, self.process, self.stop = list(units), android, run, pathlib.Path(stop)
        self.logs = self.out / "logs"
        self.logs.mkdir(parents=True, exist_ok=True)
        self.result = {"commit": commit, "complete": False, "steps": {}}
        self.stopped = False
        self.save()

    def save(self):
        part = self.out / "result.json.part"
        part.write_text(json.dumps(self.result, indent=1) + "\n", encoding="utf-8")
        os.replace(part, self.out / "result.json")

    def call(self, command, log, timeout, cwd=None, env=None):
        if self.process is run_stoppable:
            code = run_stoppable(command, log, timeout, cwd=cwd, env=env, stop=self.stop)
        else:
            code = self.process(command, log, timeout, cwd=cwd, env=env)
        self.stopped = self.stopped or code == STOPPED
        return code

    def step(self, name, fn):
        """fn(log) returns (state, detail). True when it passed."""
        self.stopped = self.stopped or self.stop.exists()
        if self.stopped:
            return False
        log = self.logs / (name.replace("/", "-") + ".log")
        started = time.time()
        try:
            state, detail = fn(log)
        except Exception as error:  # noqa: BLE001 - this machine's or this tool's fault, never the change's
            state, detail = ENV, "%s: %s" % (type(error).__name__, error)
        if self.stopped:
            state, detail = NOT_RUN, "stopped"
        self.result["steps"][name] = {"state": state, "detail": detail, "seconds": round(time.time() - started, 1), "log": log.name}
        self.save()
        print("%-24s %-7s %6.0f s  %s" % (name, state, time.time() - started, detail), flush=True)
        return state == PASS

    def not_run(self, names, why):
        for name in names:
            self.step(name, lambda log: (NOT_RUN, why))

    def windows(self, log):
        code = self.call([*POWERSHELL, self.tree / "tools" / "gate" / "build_windows.ps1", "-Tree", self.tree, "-Root", self.build,
                          "-Bin", self.build / "bins", *BUILD_OPTIONS, "-Sccache", shutil.which("sccache") or "sccache",
                          "-Jobs", os.cpu_count() or 8], log, LIMITS["build/windows"])
        text = read(log)
        if code == 0 and not any(l.startswith("FAILED:") for l in text.splitlines()):
            return PASS, "built"
        said = first_error(text)
        if code in (2, 3, TIMED_OUT) or not said:       # the compiler cache alone, a measure's wait, no end, no line of a fault
            return ENV, "exit %d: %s" % (code, last_line(text))
        return FAIL, said

    def ctest(self, folder, log, name=""):
        code = self.call([*POWERSHELL, self.tree / "tools" / "gate" / "ctest.ps1", "-Dir", self.build / folder,
                          *(["-Name", name] if name else [])], log, LIMITS["unit"])
        text = read(log)
        summary = next((l.strip() for l in text.splitlines() if "tests passed" in l), "")
        if code == 0 and summary:
            return PASS, summary
        if summary:
            failed = re.findall(r"^\s*\d+ - (\S+) \(", text, re.M)
            return FAIL, "%s: %s" % (summary, ", ".join(failed[:8]))
        if "No tests were found" in text:
            return None, ""
        return ENV, "exit %d: %s" % (code, last_line(text))

    def suite(self, folder):
        def fn(log):
            state, detail = self.ctest(folder, log)
            return (state, detail) if state else (ENV, "no test is in %s" % folder)
        return fn

    def named(self, name):
        def fn(log):
            for folder in ("msvc", "game"):
                state, detail = self.ctest(folder, log, name)
                if state:
                    return state, detail
            return FAIL, "no unit test is named %s in the Windows build or the game's" % name
        return fn

    def rust(self, log):
        env = dict(os.environ, CARGO_TARGET_DIR=(self.build / "cargo-test").as_posix())
        code = self.call(["cargo", "test", "--release", "--locked", "--offline", "-p", "nebula-import", "-p", "luma-validate"], log,
                         LIMITS["unit/rust"], cwd=str(self.tree), env=env)
        text = read(log)
        counts = re.findall(r"^test result: \w+\. (\d+) passed; (\d+) failed", text, re.M)
        passed, failed = sum(int(a) for a, _ in counts), sum(int(b) for _, b in counts)
        if code == 0 and passed and not failed:
            return PASS, "%d pass" % passed
        if failed or first_error(text):
            return FAIL, first_error(text) or "%d fail, %d pass" % (failed, passed)
        return ENV, "exit %d: %s" % (code, last_line(text))

    def test_app(self, log):
        work = self.build / "android"
        results = self.tree / "platform" / "android" / "app" / "build" / "test-results" / "testReleaseUnitTest"
        shutil.rmtree(results, ignore_errors=True)
        (work / "Nebula.apk").unlink(missing_ok=True)
        code = self.call([*POWERSHELL, self.tree / "platform" / "android" / "build_apk.ps1", "-Deps", THERE_DEPS, "-Work", work,
                          "-HostTools", self.build / "msvc", "-Abis", "arm64-v8a", "-Debuggable", "-Harness",
                          self.tree / "tools" / "test_driver" / "android" / "java", "-ReleaseKey", "", "-UnitTests"], log,
                         LIMITS["build/android"])
        text = read(log)
        tests = bad = 0
        for path in sorted(results.glob("*.xml")):
            suite = xml.etree.ElementTree.parse(path).getroot()
            tests += int(suite.get("tests", "0"))
            bad += sum(int(suite.get(k, "0")) for k in ("failures", "errors", "skipped"))
        made = (work / "Nebula.apk").is_file() and (work / "test-bin-arm64-v8a" / "libnebula_test_extension.so").is_file()
        if code == 0 and made and tests and not bad:
            return PASS, "Nebula.apk %.1f MB; JVM tests %d of %d" % ((work / "Nebula.apk").stat().st_size / 1e6, tests, tests)
        if bad:
            return FAIL, "the launcher's JVM tests: %d of %d did not pass" % (bad, tests)
        if code == 0:
            return FAIL, "the launcher's JVM tests did not run" if not tests else "no test app or test-bin was made"
        # The script shows a failed step's first error lines and then names that step's own log.
        logged = re.search(r"see (.+\.log)", text)
        said = first_error(text) or (first_error(read(logged.group(1).strip())) if logged else "")
        if code == TIMED_OUT or not said:
            return ENV, "exit %d: %s" % (code, last_line(text))
        return FAIL, said

    def keep_logs(self, folder, prefix):
        for log in pathlib.Path(folder).glob("*.log"):
            shutil.copy2(log, self.logs / (prefix + log.name))

    def all(self):
        unit_steps = ["unit/%s" % n for n in self.units] if self.units else ["unit/windows", "unit/game", "unit/rust"]
        after = unit_steps + (["build/android"] if self.android else [])
        if self.step("build/windows", self.windows):
            shutil.copytree(self.build / "bins", self.out / "bins", dirs_exist_ok=True)
            if self.units:
                for name in self.units:
                    self.step("unit/%s" % name, self.named(name))
            else:
                self.step("unit/windows", self.suite("msvc"))
                self.step("unit/game", self.suite("game"))
                self.step("unit/rust", self.rust)
            if self.android and self.step("build/android", self.test_app):
                work = self.build / "android"
                (self.out / "android").mkdir(exist_ok=True)
                shutil.copy2(work / "Nebula.apk", self.out / "android" / "Nebula.apk")
                shutil.copytree(work / "test-bin-arm64-v8a", self.out / "android" / "test-bin-arm64-v8a", dirs_exist_ok=True)
        else:
            self.not_run(after, "the Windows build did not pass")
        self.keep_logs(self.build, "there-")
        if self.android:
            self.keep_logs(self.build / "android", "there-android-")
        self.result["complete"] = not self.stopped
        self.save()


def there_main(a):
    os.environ["NEBULA_NO_MEASURE_WAIT"] = "1"

    def git(*args):
        r = subprocess.run(["git", "-C", a.folder, *args], capture_output=True, text=True)
        return r.returncode, r.stdout.strip()
    head, before = git("rev-parse", "HEAD"), git("status", "--porcelain")
    if head[0] or before[0] or head[1] != a.commit or before[1]:
        print("icarus_writer.py: %s is not a clean checkout of %s (head %s): %s" % (a.folder, a.commit, head[1], before[1][:400]))
        return 2
    There(a.folder, a.commit, THERE_BUILD, a.out, a.unit, not a.no_android).all()
    left = git("status", "--porcelain")[1]
    if left:
        # The folder was clean at the start: what is untracked now this build made. The lane needs it clean.
        print("icarus_writer.py: the build left files in the folder, removed:\n%s" % left[:2000])
        git("checkout", "-q", "-f", "--detach", a.commit)
        git("clean", "-q", "-f", "-d")
    return 0


# This PC's side -----------------------------------------------------------------------------------------------------------


def git_out(folder, *args, env=None):
    import landing
    r = subprocess.run([landing.GIT, "-C", str(folder), *args], capture_output=True, text=True, encoding="utf-8", errors="replace",
                       env=env)
    if r.returncode != 0:
        raise RuntimeError("git %s: %s" % (" ".join(args), (r.stderr or r.stdout).strip()))
    return r.stdout.strip()


def snapshot(folder):
    """The commit of the folder as it is: HEAD when nothing is changed, else a commit on HEAD of every tracked change and new file,
    made through a copy of the index. No branch, index, stash or file of the folder changes."""
    head = git_out(folder, "rev-parse", "HEAD")
    index = pathlib.Path(folder) / git_out(folder, "rev-parse", "--git-path", "index")
    with tempfile.TemporaryDirectory() as scratch:
        copy = pathlib.Path(scratch) / "index"
        if index.is_file():
            shutil.copy2(index, copy)           # keeps the file times git compares, so only changed files are read again
        env = dict(os.environ, GIT_INDEX_FILE=str(copy))
        git_out(folder, "add", "-A", env=env)
        tree = git_out(folder, "write-tree", env=env)
    if tree == git_out(folder, "rev-parse", "HEAD^{tree}"):
        return head
    return git_out(folder, "commit-tree", tree, "-p", head, "-m", "A writer's folder as built on Icarus")


def push_command(commit, host=None):
    import icarus
    import landing
    return [landing.GIT, "push", "-q", "--force", "--receive-pack=%s" % icarus.MIRROR_RECEIVE,
            "%s:%s" % (host or icarus.HOST, icarus.MIRROR), "%s:%s" % (commit, WRITER_REF)]


def there_script(commit, options, run):
    """The script session-run.ps1 starts there: the commit checked out in Icarus's work folder, then this file's --there."""
    import icarus
    return "\r\n".join((
        "$ErrorActionPreference = 'Continue'",
        "$tree = '%s'" % icarus.REMOTE_TREE,
        "git -C $tree fetch -q origin %s" % WRITER_REF.replace("refs/heads/", ""),
        "if ($LASTEXITCODE) { 'writer: git fetch failed'; exit 2 }",
        "git -C $tree checkout -q -f --detach %s" % commit,
        "if ($LASTEXITCODE) { 'writer: git checkout failed'; exit 2 }",
        "python -X utf8 -I '%s/icarus_writer.py' --there --folder $tree --commit %s --out '%s/out' %s" % (
            run, commit, run, " ".join(options)),
        "exit $LASTEXITCODE", ""))


class Remote:
    """Icarus as the writer reaches it, over the lane's own calls (icarus.Ssh)."""

    def __init__(self, scratch, host=None):
        import icarus
        self.icarus = icarus
        self.ssh = icarus.Ssh(host=host or icarus.HOST)
        self.scratch = pathlib.Path(scratch)
        self.silent = 0

    def folder(self, run_name):
        return "%s/%s" % (REMOTE_RUNS, run_name)

    def log(self, run_name):
        return "%s/session.log" % self.folder(run_name)

    def must(self, answer, what):
        code, text = answer
        if code != 0:
            raise self.icarus.NotJudged("%s: %s" % (what, (text.splitlines() or ["exit %d" % code])[-1]))
        return text

    def ready(self):
        """A writer's run nobody holds the lock for is ended (this writer holds it); a lane's run or one started by hand is busy."""
        lane = ",".join("'%s'" % n for n in (self.icarus.TASK,) + self.icarus.OTHER_TASKS)
        text = self.must(self.ssh.powershell(
            "if (-not (Test-Path '%s')) { 'no session-run.ps1'; exit 4 }\n%s\n"
            "Get-ScheduledTask -TaskName %s -ErrorAction SilentlyContinue | Where-Object { $_.State -eq 'Running' } | "
            "ForEach-Object { 'running ' + $_.TaskName }\nexit 0" % (
                self.icarus.SESSION_RUN, self.icarus.end_writer_script(), lane), 200), "away")
        if "running " in text:
            raise self.icarus.Busy("busy: %s" % ", ".join(l for l in text.splitlines() if l.startswith("running ")))
        if "writer still runs" in text:
            raise self.icarus.NotJudged("an earlier writer's run there does not end")

    def push(self, tree, commit):
        env = dict(os.environ, GIT_SSH=self.icarus.SSH, GIT_TERMINAL_PROMPT="0")
        self.must(self.ssh.call(push_command(commit, self.ssh.host), 900, env=env, cwd=str(tree)),
                  "the commit could not be pushed to Icarus's mirror")

    def start(self, run_name, commit, options):
        run = self.folder(run_name)
        script = self.scratch / "writer.ps1"
        script.write_text(there_script(commit, options, run), encoding="ascii", newline="")
        self.must(self.ssh.powershell("Remove-Item -LiteralPath '%s' -Force -ErrorAction SilentlyContinue\n"
                                      "New-Item -ItemType Directory -Force '%s' | Out-Null\nexit 0" % (STOP_FILE, run)), "away")
        for source in (script, pathlib.Path(__file__).resolve()):
            self.must(self.ssh.call([self.icarus.SCP, "-q", *self.icarus.SSH_OPTIONS, str(source),
                                     "%s:%s/%s" % (self.ssh.host, run, source.name)], 120), "the run's script could not be copied")
        self.silent = 0
        self.must(self.ssh.session("-Script '%s/writer.ps1' -Log '%s' -Name %s" % (run, self.log(run_name), TASK), 120),
                  "the run could not be started there")

    def ended(self, run_name, seconds):
        code, text = self.ssh.session("-Status -Log '%s' -Name %s -Wait %d" % (self.log(run_name), TASK, max(1, int(seconds))),
                                      int(seconds) + 60)
        if "session-run: ended" in text:
            return True
        if "session-run: still running" in text:
            self.silent = 0
            return False
        self.silent += 1
        if self.silent >= 5:
            raise self.icarus.NotJudged("away: no answer five times while the run went on there")
        time.sleep(seconds)
        return False

    def stop(self):
        text = self.must(self.ssh.powershell(self.icarus.end_writer_script() + "\nexit 0", 200), "the run there could not be stopped")
        if "writer still runs" in text:
            raise self.icarus.NotJudged("the run there did not stop")

    def fetch(self, run_name, out):
        """The run's files to `out`; then the programs and the test app are removed there (they are 900 MB a run)."""
        run = self.folder(run_name)
        # One archive crosses the network: file by file, a run's 16,000 files took over three minutes.
        self.must(self.ssh.powershell("& tar.exe -cf '%s/out.tar' -C '%s/out' .\nexit $LASTEXITCODE" % (run, run), 600),
                  "the result could not be packed there")
        archive = self.scratch / "out.tar"
        for source, to in (("out.tar", archive), ("session.log", pathlib.Path(out) / "session.log")):
            self.must(self.ssh.call([self.icarus.SCP, "-q", *self.icarus.SSH_OPTIONS, "%s:%s/%s" % (self.ssh.host, run, source),
                                     str(to)], 900), "the result could not be brought back")
        with tarfile.open(archive) as packed:
            packed.extractall(out, filter="data")      # nothing outside `out`, no link that leads out of it
        archive.unlink()
        self.drop(run_name)

    def drop(self, run_name):
        """The run's programs and test app are removed there; its logs stay."""
        run = self.folder(run_name)
        self.ssh.powershell("Remove-Item -Recurse -Force -ErrorAction SilentlyContinue '%s/out/bins','%s/out/android','%s/out.tar'"
                            "\nexit 0" % (run, run, run), 120)


def sign_command(java, jar, keystore, apk):
    """apksigner with this PC's Android debug key: the key Gradle signs every build here with, with the SDK's own fixed password."""
    return [str(java), "-jar", str(jar), "sign", "--ks", str(keystore), "--ks-key-alias", "androiddebugkey", "--ks-pass",
            "pass:android", "--key-pass", "pass:android", str(apk)]


def sign_here(apk):
    """"" when signed: an app signed with Icarus's debug key does not install over one built here. Else what stood in the way."""
    sdk = pathlib.Path(os.environ.get("ANDROID_HOME") or pathlib.Path(os.environ.get("LOCALAPPDATA", "")) / "Android" / "Sdk")
    jars = sorted((sdk / "build-tools").glob("*/lib/apksigner.jar"))
    home = os.environ.get("JAVA_HOME") or "C:/Program Files/Android/Android Studio/jbr"
    java = pathlib.Path(home) / "bin" / "java.exe"
    keystore = pathlib.Path.home() / ".android" / "debug.keystore"
    for needed in ([jars[-1]] if jars else [sdk / "build-tools" / "apksigner.jar"]) + [java, keystore]:
        if not needed.is_file():
            return "%s is not there" % needed.name
    r = subprocess.run(sign_command(java, jars[-1], keystore, apk), capture_output=True, text=True, errors="replace", timeout=300)
    pathlib.Path(str(apk) + ".idsig").unlink(missing_ok=True)
    return "" if r.returncode == 0 else "apksigner exit %d: %s" % (r.returncode, last_line(r.stderr or r.stdout))


MEASURE_MINUTES = 90.0       # the longest the part that runs here waits for a speed measure of this PC


class Writer:
    def __init__(self, remote, lock=None, say=print, wait=WAIT_MINUTES, limit=RUN_MINUTES, poll=POLL_SECONDS, sign=sign_here,
                 clock=time.time, sleep=time.sleep, measure=None):
        import icarus
        import landing
        self.icarus, self.landing = icarus, landing
        self.remote, self.say, self.sign, self.clock, self.sleep = remote, say, sign, clock, sleep
        self.lock = landing.FolderLock(lock or icarus.LOCK)
        self.wanted = icarus.wanted_path(self.lock.path)
        self.wait_left, self.limit, self.poll = 60.0 * wait, 60.0 * limit, poll
        self.measure = measure

    def quiet(self):
        """Returns when no speed measure runs on this PC, said while it waits (measure_wait.py); NotJudged when one outlasts the
        minutes."""
        if self.measure is None:
            import measure_wait
            self.measure = lambda: measure_wait.wait(minutes=MEASURE_MINUTES, say=lambda text: self.say("icarus_writer.py: " + text))
        if self.measure() == "went on":
            raise self.icarus.NotJudged("a speed measure still runs on this PC after %g minutes" % MEASURE_MINUTES)

    def lane_asks(self):
        """The lane's mark, while the process that made it runs; the mark of one that ended is removed."""
        import lockholder
        try:
            text = self.wanted.read_text(encoding="utf-8").strip()
        except OSError:
            return ""
        if lockholder.gone(text, self.landing.process_alive, lockholder.process_started) is not None:
            self.wanted.unlink(missing_ok=True)
            return ""
        return text or "the lane"

    def pause(self, why, said):
        """One poll of waiting; NotJudged when the minutes given are used up."""
        if why != said:
            self.say("icarus_writer.py: waiting: %s (%.0f minutes of waiting left)" % (why, self.wait_left / 60.0))
        if self.wait_left <= 0:
            raise self.icarus.NotJudged("busy: %s" % why)
        started = self.clock()
        self.sleep(self.poll)
        self.wait_left -= max(self.clock() - started, self.poll)
        return why

    def one_run(self, tree, commit, options, run_name):
        """Takes the lock, runs once. True: the run ended there; False: the lane asked and the run was stopped."""
        said = ""
        while True:
            asks = self.lane_asks()
            if asks:
                said = self.pause("the gate's Icarus lane goes first (%s)" % asks, said)
                continue
            if not self.lock.try_take("%s: %s %s" % (self.icarus.WRITER_MARK, pathlib.Path(tree).name, commit[:9])):
                said = self.pause("the lock is held: %s" % self.lock.holder()[0], said)
                continue
            running = False
            try:
                if self.lane_asks():
                    continue
                try:
                    self.remote.ready()
                except self.icarus.Busy as why:
                    self.icarus.release(self.lock)
                    said = self.pause(str(why), said)
                    continue
                self.remote.push(tree, commit)
                self.remote.start(run_name, commit, options)
                running = True
                self.say("icarus_writer.py: %s builds %s on Icarus (run %s)" % (self.clock_text(), commit[:9], run_name))
                end = self.clock() + self.limit
                while not self.remote.ended(run_name, self.poll):
                    if self.lane_asks():
                        self.remote.stop()
                        running = False
                        self.remote.drop(run_name)
                        self.say("icarus_writer.py: %s the gate's Icarus lane asks: the run is stopped; it starts again after the lane"
                                 % self.clock_text())
                        return False
                    if self.clock() >= end:
                        raise self.icarus.NotJudged("no end in %g minutes" % (self.limit / 60.0))
                running = False
                return True
            finally:
                if running:
                    try:
                        self.remote.stop()
                    except Exception as error:  # noqa: BLE001 - the lane ends it too (icarus.Ssh.run)
                        self.say("icarus_writer.py: the run there could not be stopped: %s" % error)
                if self.lock.holder()[1] == os.getpid():
                    self.icarus.release(self.lock)

    def clock_text(self):
        return datetime.datetime.now().strftime("%H:%M:%S")

    def build(self, tree, out, units, android):
        """The exit code: 0 pass, 1 fail, 2 not judged."""
        started = self.clock()
        out = pathlib.Path(out)
        try:
            for part in ("bins", "android", "logs"):
                shutil.rmtree(out / part, ignore_errors=True)
            for part in ("result.json", "session.log"):
                (out / part).unlink(missing_ok=True)
            out.mkdir(parents=True, exist_ok=True)
            self.quiet()
            commit = snapshot(tree)
            head = git_out(tree, "rev-parse", "HEAD")
            self.say("icarus_writer.py: %s %s" % (pathlib.Path(tree).name, "at %s" % commit[:9] if commit == head else
                                                  "as it is, uncommitted changes on %s: %s" % (head[:9], commit[:9])))
            options = [] if android else ["--no-android"]
            for name in units:
                if not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
                    raise self.icarus.NotJudged("%r is no unit test's name" % name)
                options += ["--unit", name]
            for attempt in range(1, 1000):
                run_name = "%s-%s-%d" % (datetime.datetime.now().strftime("%Y%m%d-%H%M%S"), commit[:9], attempt)
                if self.one_run(tree, commit, options, run_name):
                    break
            self.quiet()
            ended = self.clock()
            self.remote.fetch(run_name, out)
            self.say("icarus_writer.py: the result was brought back in %.0f s" % (self.clock() - ended))
            try:
                result = json.loads((out / "result.json").read_text(encoding="utf-8"))
            except (OSError, ValueError):
                raise self.icarus.NotJudged("no result came back: %s" % last_line(read(out / "session.log")))
            return self.verdict(result, commit, out, units, android, started)
        except self.icarus.NotJudged as why:
            return self.not_judged(str(why))
        except Exception as error:  # noqa: BLE001 - this tool's or the machine's fault says nothing of the change
            return self.not_judged("%s: %s" % (type(error).__name__, error))

    def not_judged(self, why):
        self.say("NOT JUDGED: Icarus: %s: build here as before" % why)
        return 2

    def verdict(self, result, commit, out, units, android, started):
        steps = result.get("steps", {})
        asked = ["build/windows"] + (["unit/%s" % n for n in units] or ["unit/windows", "unit/game", "unit/rust"])
        asked += ["build/android"] if android else []
        if result.get("commit") != commit:
            raise self.icarus.NotJudged("the result is of another commit (%s)" % result.get("commit"))
        for name in asked:
            row = steps.get(name)
            self.say("icarus_writer.py: %-24s %-7s %6.0f s  %s" % (name, row["state"], row.get("seconds", 0.0), row.get("detail", ""))
                     if row else "icarus_writer.py: %-24s not run" % name)
        failed = [n for n in asked if steps.get(n, {}).get("state") == FAIL]
        short = [n for n in asked if steps.get(n, {}).get("state") != PASS]
        apk = out / "android" / "Nebula.apk"
        if android and "build/android" not in short:
            self.quiet()
            why = self.sign(apk)
            if why:
                os.replace(apk, apk.with_name("Nebula-not-signed-here.apk"))
                if not failed:
                    return self.not_judged("the test app could not be signed with this PC's debug key (%s)" % why)
        self.say("icarus_writer.py: %.1f minutes in all; logs %s" % ((self.clock() - started) / 60.0, (out / "logs").as_posix()))
        if "build/windows" not in short:
            self.say("icarus_writer.py: programs (--bin): %s" % (out / "bins").as_posix())
        if android and "build/android" not in short:
            self.say("icarus_writer.py: test app (--apk): %s" % apk.as_posix())
            self.say("icarus_writer.py: test-bin (--android-bin): %s" % (out / "android" / "test-bin-arm64-v8a").as_posix())
        if failed:
            self.say("VERDICT fail: %s" % ", ".join(failed))
            return 1
        if short or result.get("complete") is not True:
            return self.not_judged("not run to the end (%s)" % (", ".join(short) or "the run did not end"))
        self.say("VERDICT pass: %s on %s" % (", ".join(asked), commit[:9]))
        return 0


def main(argv=None):
    p = argparse.ArgumentParser(prog="icarus_writer.py", description=__doc__.split("\n")[0])
    p.add_argument("--folder", help="the step's work folder (default: the work folder of the current directory)")
    p.add_argument("--unit", action="append", default=[], help="a unit-test program to run, again for each (default: every one)")
    p.add_argument("--no-android", action="store_true", help="the Windows build and the unit tests only")
    p.add_argument("--out", help="where the results come (default: %s/<the folder's name>)" % OUT_ROOT.as_posix())
    p.add_argument("--wait", type=float, default=WAIT_MINUTES, help="minutes to wait for the lane or a busy Icarus")
    p.add_argument("--there", action="store_true", help=argparse.SUPPRESS)
    p.add_argument("--commit", help=argparse.SUPPRESS)
    a = p.parse_args(argv)
    sys.stdout.reconfigure(line_buffering=True)
    if a.there:
        return there_main(a)
    sys.path.insert(0, str(HERE))
    try:
        tree = pathlib.Path(git_out(a.folder or os.getcwd(), "rev-parse", "--show-toplevel"))
    except (RuntimeError, OSError) as error:
        print("icarus_writer.py: no work folder: %s" % error)
        return 2
    out = pathlib.Path(a.out) if a.out else OUT_ROOT / tree.name
    with tempfile.TemporaryDirectory() as scratch:
        return Writer(Remote(scratch), wait=a.wait).build(tree, out.resolve(), a.unit, not a.no_android)


if __name__ == "__main__":
    sys.exit(main())