"""icarus_remote.py: the Icarus lane's run, on Icarus, from the tree it proves (tools/gate/icarus.py starts it; mend M-024).

    python -X utf8 -I tools/gate/icarus_remote.py --tree TREE --commit SHA --steps a,b,... --out FOLDER

The tree is Icarus's own work folder at the commit, clean. The Windows build and the unit tests (the gate's own scripts, with
Icarus's paths) run beside the Linux steps (WSL, tools/gate/icarus_linux.sh in the Linux clone at the same commit). After both,
alone: linux/timing, the processor-time test the three Linux unit runs leave out, from each set's build (mend M-037); then
harness/self, whose tests are sensitive to load too, as the gate's own function runs it. FOLDER/result.json is written after
every step ({"commit", "tree", "complete", "checks"}), each step's log beside it. A step's state: pass; fail (the change's: a
compiler or test message, or a self-test that failed twice); flake (a self-test that failed once and passed alone: no proof, no
refusal); env (the machine could not run it); not-run (a step before it failed). Exit 0 when the run reached its end, 2 when not.
"""
import argparse
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import threading
import time
import types

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import gate  # noqa: E402
import icarus  # noqa: E402

# Icarus's folders (it has no D: drive, so the gate's own defaults do not hold there; made when it was set up, 11-29).
BUILD = pathlib.Path("C:/NebulaWork/build/gate-Nebula")
BUILD_OPTIONS = ("-Dxc", "C:/NebulaWork/build/luma-bins/lh7/dxc", "-Ffx", "C:/NebulaWork/deps/ffx-fg/FidelityFX-SDK-1.1.4", "-Llvm",
                 "C:/Program Files/LLVM/bin", "-SccacheDir", "C:/NebulaWork/sccache", "-MeasureLock", "C:/NebulaWork/plan/measure.lock")
GIT_SH = "C:/Program Files/Git/bin"             # sh.exe, which a self-test starts; at the end of PATH, for this run alone
DISTRIBUTION = "Ubuntu-24.04"
LINUX_TREE = "/root/nebula"
LIMITS = {"build/windows": 2400, "unit/windows": 900, "unit/game": 600, "linux/plain": 1500, "linux/asan": 1800, "linux/thread": 1800,
          "linux/timing": 600}
POWERSHELL = ("powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File")
SANITIZER_REPORT = re.compile(r"ERROR: \w+Sanitizer|WARNING: ThreadSanitizer|runtime error:")
FIRST_ERROR = re.compile(r"error C\d|error LNK|: error:|: fatal error|\berror: |\*\*\*Failed|\*\*\*Exception|\*\*\*Timeout|CMake Error")


def first_error(text):
    """The line of a log that says what failed: a sanitizer's first report, else the first compiler's or test's line; without what
    changes from run to run (a test's number and seconds, a process's number, addresses)."""
    lines = text.splitlines()
    for pattern in (SANITIZER_REPORT, FIRST_ERROR):
        for line in lines:
            if pattern.search(line) and not line.startswith("sccache: error"):
                line = re.sub(r"==\d+==", "", line)
                line = re.sub(r"^\s*\d+/\d+ Test\s+#\d+: ", "", line)
                line = re.sub(r"\s+\d+(\.\d+)? sec\b", "", line)
                line = re.sub(r"\b0x[0-9a-f]{6,}\b", "0x..", line)
                return " ".join(line.split())[:200].rstrip(" :")
    return ""


def read(log):
    try:
        return pathlib.Path(log).read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


class Run:
    def __init__(self, a, tree_hash):
        self.tree, self.commit, self.out = pathlib.Path(a.tree), a.commit, pathlib.Path(a.out)
        self.steps = [s for s in a.steps.split(",") if s]
        self.result = {"commit": a.commit, "tree": tree_hash, "complete": False, "checks": {}}
        self.lock = threading.Lock()
        self.out.mkdir(parents=True, exist_ok=True)
        self.save()

    def save(self):
        part = self.out / "result.json.part"
        part.write_text(json.dumps(self.result, indent=1) + "\n", encoding="utf-8")
        os.replace(part, self.out / "result.json")

    def step(self, name, fn):
        """Runs one asked-for step: fn(log) returns (state, detail). True when it passed or was not asked for."""
        if name not in self.steps:
            return True
        log = self.out / (name.replace("/", "-") + ".log")
        started = time.time()
        try:
            state, detail = fn(log)
        except Exception as error:  # noqa: BLE001 - this machine's or this tool's fault, never the change's
            state, detail = "env", "%s: %s" % (type(error).__name__, error)
        with self.lock:
            self.result["checks"][name] = {"state": state, "detail": detail, "seconds": round(time.time() - started, 1), "log": log.name}
            self.save()
        print("%-14s %-7s %6.0f s  %s" % (name, state, time.time() - started, detail), flush=True)
        return state == "pass"

    # Windows ---------------------------------------------------------------------------------------------------------

    def build(self, log):
        code = gate.run([*POWERSHELL, self.tree / "tools" / "gate" / "build_windows.ps1", "-Tree", self.tree, "-Root", BUILD, "-Bin",
                         BUILD / "bins", *BUILD_OPTIONS, "-Sccache", shutil.which("sccache") or "sccache",
                         "-Jobs", os.cpu_count() or 8], log, timeout=LIMITS["build/windows"])
        text = read(log)
        if code == 0 and not any(l.startswith("FAILED:") for l in text.splitlines()):
            return "pass", "built"
        if code == 124 or gate.NOT_JUDGED_BUILD in text:
            return "env", "exit %d: %s" % (code, gate.last_line(text)[:200])
        said = first_error(text) or gate.build_failure(text)[1]
        return "fail", said

    def units(self, name, folder):
        def fn(log):
            code = gate.run([*POWERSHELL, self.tree / "tools" / "gate" / "ctest.ps1", "-Dir", BUILD / folder], log, timeout=LIMITS[name])
            text = read(log)
            summary = next((l.strip() for l in text.splitlines() if "tests passed" in l), gate.last_line(text))
            out = gate.counted(code, summary, text, gate.tests_of(name))
            if out[0]:
                return "pass", summary
            if len(out) > 3:
                return "env", out[1]
            failed = re.findall(r"^\s*\d+ - (\S+) \(", text, re.M)
            return "fail", "%s%s" % (summary, ": " + ", ".join(failed[:5]) if failed else "")
        return fn

    def windows(self):
        if self.step("build/windows", self.build):
            self.step("unit/windows", self.units("unit/windows", "msvc"))
            self.step("unit/game", self.units("unit/game", "game"))
            return
        for name in ("unit/windows", "unit/game"):
            self.step(name, lambda log: ("not-run", "the build did not pass"))

    # Linux -----------------------------------------------------------------------------------------------------------

    def wsl(self, before, arguments, name, log):
        """(state, detail) of tools/gate/icarus_linux.sh with `arguments` in the Linux clone, after `before` there."""
        command = "cd %s && %s || exit 2; exec bash tools/gate/icarus_linux.sh %s" % (LINUX_TREE, before, arguments)
        code = gate.run(["wsl.exe", "-d", DISTRIBUTION, "-u", "root", "-e", "bash", "-c", command], log, timeout=LIMITS[name])
        text = read(log)
        if code == 0:
            passed = [l.strip() for l in text.splitlines() if "tests passed" in l]
            return "pass", "; ".join(passed) or "passed"
        failed = next((l[len("FAILED "):].strip() for l in text.splitlines() if l.startswith("FAILED ")), "")
        if code == 1 and failed:
            return "fail", "%s: %s" % (failed, first_error(text) or "see the log")
        return "env", "exit %d: %s" % (code, gate.last_line(text)[:200])

    def linux(self):
        apart = " apart" if icarus.TIMING_STEP in self.steps else ""
        checkout = "git fetch -q origin %s && git checkout -q -f --detach %s" % (
            icarus.MIRROR_REF.replace("refs/heads/", ""), self.commit)
        for name in icarus.LINUX_STEPS:
            self.step(name, lambda log, name=name: self.wsl(checkout, name.split("/")[1] + apart, name, log))

    def timing(self, log):
        """The processor-time test of every Linux set asked, from the set's build; the caller has nothing else running. A set that
        did not pass is not timed: its build folder may hold an earlier commit's program."""
        asked = [n for n in icarus.LINUX_STEPS if n in self.steps]
        built = [n for n in asked if self.result["checks"].get(n, {}).get("state") == "pass"]
        if built:
            state, detail = self.wsl('test "$(git rev-parse HEAD)" = %s' % self.commit,
                                     "timing %s" % " ".join(n.split("/")[1] for n in built), icarus.TIMING_STEP, log)
            if state != "pass":
                return state, detail
        if not built or built != asked:
            return "not-run", "did not pass, so not timed: %s" % (", ".join(n for n in asked if n not in built) or "no Linux set asked")
        return "pass", detail

    # harness/self ----------------------------------------------------------------------------------------------------

    def scripts(self, log, paths, work, workers):
        shutil.rmtree(work, ignore_errors=True)
        work.mkdir(parents=True, exist_ok=True)
        fn = gate.scripts(types.SimpleNamespace(work=work), paths, ("--work", "{out}"), workers=workers, alone=gate.HARNESS_ALONE)
        out = fn(log)
        return out[0], out[1], len(out) > 3 and out[3] == "tool"

    def seen(self, name, log):
        """One self-test by itself (a step `seen/<script>`, mend M-043)."""
        stem = name[len(icarus.SEEN_STEP):]
        paths = [p for p in gate.HARNESS_SELF if p.stem == stem]
        if not paths:
            return "env", "no self-test is named %s" % stem
        return self.self_tests(log, paths, "seen-" + stem)

    def self_tests(self, log, paths=None, name="harness-self"):
        paths = gate.HARNESS_SELF if paths is None else paths
        work = pathlib.Path(str(self.out) + "-work")
        passed, detail, none = self.scripts(log, paths, work / "self", gate.self_workers())
        if passed:
            shutil.rmtree(work, ignore_errors=True)
            return "pass", detail
        if none:
            return "env", detail
        named = re.search(r"; not: ([^;]+)", detail)
        names = set(n.strip() for n in named.group(1).split(",")) if named else set()
        again = [p for p in paths if p.stem in names]
        if not again:
            return "fail", detail
        passed, second, _ = self.scripts(self.out / (name + "-again.log"), again, work / "again", 1)
        shutil.rmtree(work, ignore_errors=True)
        if passed:
            return "flake", "%s; each passed when run again alone" % detail
        return "fail", "run again alone: %s" % second


def main(argv=None):
    p = argparse.ArgumentParser(prog="icarus_remote.py", description=__doc__.split("\n")[0])
    for name in ("--tree", "--commit", "--steps", "--out"):
        p.add_argument(name, required=True)
    a = p.parse_args(argv)
    sys.stdout.reconfigure(line_buffering=True)
    os.environ["NEBULA_NO_MEASURE_WAIT"] = "1"
    os.environ["PATH"] = os.environ.get("PATH", "") + os.pathsep + str(pathlib.Path(GIT_SH))

    def git(*args):
        r = subprocess.run([gate.GIT, "-C", a.tree, *args], capture_output=True, text=True)
        return r.returncode, r.stdout.strip()
    head, tree_hash, status = git("rev-parse", "HEAD"), git("rev-parse", "HEAD^{tree}"), git("status", "--porcelain")
    if head[0] or tree_hash[0] or status[0] or head[1] != a.commit or status[1]:
        print("icarus_remote.py: %s is not a clean checkout of %s (head %s): %s" % (a.tree, a.commit, head[1], status[1][:400]))
        return 2
    run = Run(a, tree_hash[1])
    beside = [threading.Thread(target=run.windows), threading.Thread(target=run.linux)]
    for thread in beside:
        thread.start()
    for thread in beside:
        thread.join()
    run.step(icarus.TIMING_STEP, run.timing)       # after both: nothing else of this run goes on beside it
    for name in run.steps:
        if name.startswith(icarus.SEEN_STEP):
            run.step(name, lambda log, name=name: run.seen(name, log))
    run.step(icarus.SELF_STEP, run.self_tests)
    run.result["complete"] = git("status", "--porcelain")[1] == "" and git("rev-parse", "HEAD")[1] == a.commit
    run.save()
    return 0 if run.result["complete"] else 2


if __name__ == "__main__":
    sys.exit(main())
