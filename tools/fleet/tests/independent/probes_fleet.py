"""The shared dispatcher (tools/fleet: fleet.py, leases.py, hosts.py), by its contract (INTERFACE.md section 1) and not by its own tests.
Every run has NEBULA_FLEET_TEST_ROOT set to the probe's folder: no live lock is read or made. No other machine is reached."""
import contextlib
import io
import json
import os
import pathlib
import subprocess
import sys
import time

from prove import probe

PY = sys.executable


class Fleet:
    def __init__(self, t):
        self.t, self.program = t, t.need("tools/fleet/fleet.py")
        self.root = t.work / "root"
        self.root.mkdir(exist_ok=True)
        self.env = {k: v for k, v in os.environ.items() if not k.startswith(("NEBULA_", "GIT_"))}
        self.env["NEBULA_FLEET_TEST_ROOT"] = str(self.root)

    def args(self, *more):
        return [PY, "-X", "utf8", "-I", str(self.program), *more]

    def call(self, *more, cwd=None, seconds=90):
        r = subprocess.run(self.args(*more), capture_output=True, text=True, encoding="utf-8", errors="replace", env=self.env, cwd=cwd, timeout=seconds)
        return r.returncode, r.stdout + r.stderr

    def run(self, command, *more, resource="quiet", **options):
        return self.call("run", "--agent", "4", "--resources", resource, "--task-id", "probe", "--class", "check", *more, "--", *command, **options)

    def start(self, command, *more, resource="quiet"):
        return subprocess.Popen(self.args("run", "--agent", "4", "--resources", resource, "--task-id", "probe", "--class", "check", *more, "--", *command),
                                stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, env=self.env)

    def batch(self, cases, *more, cwd=None, resource="quiet"):
        path = self.t.work / "cases.json"
        path.write_text(json.dumps(cases))
        code, said = self.call("batch", "--agent", "4", "--resources", resource, "--task-id", "b", "--cases", str(path), "--results",
                               str(self.t.work / "results.json"), *more, cwd=cwd)
        return code, said, json.loads((self.t.work / "results.json").read_text())["cases"]

    def locks(self):
        return [p.as_posix().split("/root/")[1] for p in self.root.rglob("*.lock") if p.is_dir()]


def until(what, seconds=30.0):
    end = time.monotonic() + seconds
    while time.monotonic() < end:
        if what():
            return True
        time.sleep(0.05)
    return False


# One job -----------------------------------------------------------------------------------------------------------------------


@probe("fleet.run.good", "good", "fleet.py run", "a command that ends with 0: exit 0 and no lock left")
def run_good(t):
    f = Fleet(t)
    code, said = f.run([PY, "-c", "print('hello')"])
    return code == 0 and "hello" in said and not f.locks(), "exit %s, locks %s" % (code, f.locks())


@probe("fleet.run.fails", "broken", "fleet.py run", "the command ends with 3")
def run_fails(t):
    code, _ = Fleet(t).run([PY, "-c", "raise SystemExit(3)"])
    return code == 0, "exit %s" % code


@probe("fleet.run.crash", "broken", "fleet.py run", "the command ends with an access violation")
def run_crash(t):
    code, _ = Fleet(t).run([PY, "-c", "import ctypes; ctypes.string_at(0)"])
    return code == 0, "exit %s" % code


@probe("fleet.run.missing-program", "broken", "fleet.py run", "the program does not exist")
def run_missing(t):
    f = Fleet(t)
    code, _ = f.run([str(t.work / "nothing.exe")])
    return code == 0 or bool(f.locks()), "exit %s, locks %s" % (code, f.locks())


@probe("fleet.run.limit", "broken", "fleet.py run", "a command that would run for a minute, with --limit 2")
def run_limit(t):
    f = Fleet(t)
    code, _ = f.run([PY, "-c", "import time; print('x', flush=True); time.sleep(60)"], "--limit", "2")
    return code == 0 or bool(f.locks()), "exit %s, locks %s" % (code, f.locks())


@probe("fleet.run.left-behind", "broken", "fleet.py run", "the command ends with 0 and leaves a program running that never ends: the contract's one "
       "owner has not finished, and what is ended by force is no clean end")
def left_behind(t):
    f = Fleet(t)
    code, said = f.run([PY, "-c", "import subprocess, sys; subprocess.Popen([sys.executable, '-c', 'import time; time.sleep(120)'])"])
    return code == 0, "exit %s; %s" % (code, " ".join(said.split())[-150:])


@probe("fleet.run.killed-holder", "good", "fleet.py run + leases.recover",
       "the holder is ended by force in the middle: what it started must end, and the next job must get the machine")
def killed_holder(t):
    f = Fleet(t)
    beat = t.work / "beat"
    p = f.start([PY, "-c", "import time, pathlib\nfor i in range(600):\n pathlib.Path(%r).write_text(str(i)); time.sleep(0.1)" % str(beat)])
    assert until(beat.exists), "the job never began"
    p.kill()
    p.wait()
    time.sleep(0.6)
    last = beat.read_text()
    time.sleep(0.6)
    dead = beat.read_text() == last
    code, said = f.run([PY, "-c", "pass"], "--wait", "20")
    return code == 0 and dead and not f.locks(), "its child ended: %s; the next job: exit %s; locks %s" % (dead, code, f.locks())


@probe("fleet.run.foreign-live-holder", "broken", "leases.Request.take", "a live process of the old orchestrator.py holds the machine (holder.json only)")
def foreign_holder(t):
    f = Fleet(t)
    p = subprocess.Popen([PY, "-c", "import time; time.sleep(60)"])
    try:
        lock = f.root / "orchestrator" / "locks" / "macos.lock"
        lock.mkdir(parents=True)
        (lock / "holder.json").write_text(json.dumps({"agent": 2, "pid": p.pid, "label": "x", "acquired_at": time.strftime("%Y-%m-%dT%H:%M:%SZ", time.gmtime())}))
        code, _ = f.run([PY, "-c", "pass"], "--wait", "4", resource="macos")
        return code == 0, "exit %s" % code
    finally:
        p.kill()


@probe("fleet.run.empty-lock-folder", "broken", "leases.Request.take", "a lock folder with nothing in it yet (gate.py makes the folder, then writes its holder)")
def empty_lock(t):
    f = Fleet(t)
    (f.root / "plan" / "measure.lock").mkdir(parents=True)
    code, _ = f.run([PY, "-c", "pass"], "--wait", "4")
    return code == 0, "exit %s" % code


# What another machine said ---------------------------------------------------------------------------------------------------------


def remote_text(t, text):
    """The exit code of what hosts.command would run on Icarus, run by this PC's own cmd and PowerShell (the same programs)."""
    t.need("tools/fleet/fleet.py")
    hosts = t.module("tools/fleet/hosts.py")
    line = hosts.command("icarus", "fleet-a4-probe", text)[-1]
    assert line.startswith("cmd /d /c "), line[:60]
    r = subprocess.run(line, capture_output=True, text=True, errors="replace", timeout=60)
    return r.returncode, " ".join((r.stdout + r.stderr).split())[-160:]


@probe("fleet.icarus.good", "good", "hosts.command", "a program that ends with 0 on Icarus")
def icarus_good(t):
    code, said = remote_text(t, "cmd.exe /c exit 0")
    return code == 0, "exit %s" % code


@probe("fleet.icarus.fails", "broken", "hosts.command", "a program that ends with 7 on Icarus")
def icarus_fails(t):
    code, said = remote_text(t, "cmd.exe /c exit 7")
    return code == 0, "exit %s" % code


@probe("fleet.icarus.missing-program", "broken", "hosts.command", "the program asked for is not on Icarus: PowerShell says so and goes on")
def icarus_missing(t):
    code, said = remote_text(t, "C:/NebulaWork/w8/no-such-program.exe --all")
    return code == 0, "exit %s: %s" % (code, said)


@probe("fleet.icarus.failed-cmdlet", "broken", "hosts.command", "the folder to work in is not there: Set-Location fails, the program after it runs in the wrong folder")
def icarus_cmdlet(t):
    code, said = remote_text(t, "Set-Location C:/NebulaWork/w8/no-such-folder; cmd.exe /c exit 0")
    return code == 0, "exit %s: %s" % (code, said)


@probe("fleet.icarus.copy-failed", "broken", "hosts.command", "only a copy was asked, and its source is missing")
def icarus_copy(t):
    code, said = remote_text(t, "Copy-Item C:/NebulaWork/w8/no-such-file C:/NebulaWork/w8/x")
    return code == 0, "exit %s: %s" % (code, said)


# A batch and what it keeps ---------------------------------------------------------------------------------------------------------


def case(ident, command, inputs):
    return {"id": ident, "command": command, "estimate_s": 1, "limit_s": 30, "inputs": inputs}


def reads(path):
    """A command that fails when the file says bad."""
    return [PY, "-c", "import sys; sys.exit(open(sys.argv[1]).read().strip() == 'bad')", str(path)]


@probe("fleet.batch.kept", "good", "fleet.py batch", "the same batch again with nothing changed: the kept pass counts")
def kept(t):
    f = Fleet(t)
    a = t.work / "a.txt"
    a.write_text("ok")
    first = f.batch([case("a", reads(a), [str(a)])])
    second = f.batch([case("a", reads(a), [str(a)])])
    return first[0] == 0 and second[0] == 0 and second[2][0]["kept"], "exits %s %s, kept %s" % (first[0], second[0], second[2][0]["kept"])


@probe("fleet.batch.input-changed", "broken", "fleet.identity", "a named input changed since the kept pass, and the test now fails")
def input_changed(t):
    f = Fleet(t)
    a = t.work / "a.txt"
    a.write_text("ok")
    assert f.batch([case("a", reads(a), [str(a)])])[0] == 0
    a.write_text("bad")
    code, _, rows = f.batch([case("a", reads(a), [str(a)])])
    return code == 0, "exit %s, kept %s" % (code, rows[0]["kept"])


@probe("fleet.batch.unnamed-input", "broken", "fleet.identity",
       "the test's own script is a file of the command and not in `inputs`; it changed since the kept pass and now fails")
def unnamed(t):
    f = Fleet(t)
    a, script = t.work / "a.txt", t.work / "test.py"
    a.write_text("ok")
    script.write_text("raise SystemExit(0)")
    assert f.batch([case("a", [PY, str(script)], [str(a)])])[0] == 0
    script.write_text("raise SystemExit(1)")
    code, _, rows = f.batch([case("a", [PY, str(script)], [str(a)])])
    return code == 0, "exit %s, kept %s" % (code, rows[0]["kept"])


@probe("fleet.batch.other-folder", "broken", "fleet.identity", "the same cases with --cwd of another tree, where the test fails")
def other_folder(t):
    f = Fleet(t)
    for name, text in (("one", "ok"), ("two", "bad"), ("here", "ok")):
        (t.work / name).mkdir()
        (t.work / name / "a.txt").write_text(text)
    cases = [case("a", reads("a.txt"), ["a.txt"])]
    assert f.batch(cases, "--cwd", str(t.work / "one"), cwd=t.work / "here")[0] == 0
    code, _, rows = f.batch(cases, "--cwd", str(t.work / "two"), cwd=t.work / "here")
    return code == 0, "exit %s, kept %s" % (code, rows[0]["kept"])


@probe("fleet.batch.other-machine", "broken", "fleet.identity", "the same cases and results file asked for another machine: a pass on one is no pass on the other")
def other_machine(t):
    f = Fleet(t)
    a = t.work / "a.txt"
    a.write_text("ok")
    assert f.batch([case("a", reads(a), [str(a)])], resource="linux")[0] == 0
    code, _, rows = f.batch([case("a", reads(a), [str(a)])], resource="tablet")
    return bool(rows[0]["kept"]), "exit %s, kept %s" % (code, rows[0]["kept"])


@probe("fleet.batch.other-settings", "broken", "fleet.identity", "a variable the test reads (GALAXY_RENDERER) differs from the kept pass's")
def other_settings(t):
    f = Fleet(t)
    a = t.work / "a.txt"
    a.write_text("ok")
    command = [PY, "-c", "import os, sys; sys.exit(os.environ.get('GALAXY_RENDERER') == 'vulkan')"]
    f.env["GALAXY_RENDERER"] = "d3d12"
    assert f.batch([case("a", command, [str(a)])])[0] == 0
    f.env["GALAXY_RENDERER"] = "vulkan"
    code, _, rows = f.batch([case("a", command, [str(a)])])
    return code == 0, "exit %s, kept %s" % (code, rows[0]["kept"])


@probe("fleet.batch.one-fails", "broken", "fleet.py batch", "two cases, the first fails")
def batch_fails(t):
    f = Fleet(t)
    code, _, rows = f.batch([case("a", [PY, "-c", "raise SystemExit(1)"], []), case("b", [PY, "-c", "pass"], [])])
    return code == 0 or len(rows) != 2, "exit %s, %s" % (code, [(r["id"], r["exit"]) for r in rows])


@probe("fleet.batch.empty", "broken", "fleet.py batch", "a batch with no case")
def batch_empty(t):
    f = Fleet(t)
    path = t.work / "cases.json"
    path.write_text("[]")
    code, _ = f.call("batch", "--agent", "4", "--resources", "quiet", "--task-id", "b", "--cases", str(path), "--results", str(t.work / "r.json"))
    return code == 0, "exit %s" % code


# Many at once ----------------------------------------------------------------------------------------------------------------------

WORK = r'''
import os, sys, time, random
log, name = sys.argv[1], sys.argv[2]
def say(what):
    h = os.open(log, os.O_WRONLY | os.O_APPEND | os.O_CREAT)
    os.write(h, ("%d %s %s\n" % (time.time_ns(), name, what)).encode()); os.close(h)
say("in"); time.sleep(0.15); say("out")
'''


def overlaps(log):
    inside, worst, ended = set(), [], 0
    for line in log.read_text().splitlines():
        _, name, what = line.split()
        if what == "in":
            if inside:
                worst.append((name, sorted(inside)))
            inside.add(name)
        else:
            inside.discard(name)
            ended += 1
    return worst, ended


@probe("fleet.stress.one-owner", "broken", "leases.Request", "12 jobs at once for a machine with two lock folders: two inside together")
def stress(t):
    f = Fleet(t)
    work, log = t.work / "work.py", t.work / "log"
    work.write_text(WORK)
    ps = [f.start([PY, str(work), str(log), "j%d" % i], resource="tablet") for i in range(12)]
    codes = [p.wait(timeout=120) for p in ps]
    worst, ended = overlaps(log)
    assert ended == 12 and not any(codes), (ended, codes)
    return bool(worst) or bool(f.locks()), "12 ended, overlaps %s, locks %s" % (worst, f.locks())


@probe("fleet.stress.beside-the-gate", "broken", "leases.Request + gate.take_gate_lock",
       "6 jobs of fleet.py and 6 takers of gate.py's own lock code at once on gate.lock: two inside together")
def stress_gate(t):
    f = Fleet(t)
    t.need("tools/gate/gate.py")
    work, log = t.work / "work.py", t.work / "log"
    work.write_text(WORK)
    taker = t.work / "taker.py"
    taker.write_text(r'''
import os, sys, runpy
sys.path.insert(0, sys.argv[1])
import gate, lockholder
lock, work, log, name = sys.argv[2:6]
assert gate.take_gate_lock(lock, "gate %s %s" % (name, lockholder.named()), 2.0, None, "probe", poll=0.1) is None
sys.argv = [work, log, name]
runpy.run_path(work)
import shutil; shutil.rmtree(lock)
''')
    (f.root / "plan").mkdir(exist_ok=True)
    env = dict(f.env, NEBULA_SELF_TEST="1")
    ps = []
    for i in range(6):
        ps.append(f.start([PY, str(work), str(log), "f%d" % i], resource="gpu"))
        ps.append(subprocess.Popen([PY, "-X", "utf8", "-I", str(taker), str(t.tree / "tools" / "gate"), str(f.root / "plan" / "gate.lock"), str(work), str(log), "g%d" % i],
                                   stdout=subprocess.DEVNULL, stderr=subprocess.PIPE, text=True, env=env))
    codes = [p.wait(timeout=150) for p in ps]
    errors = [p.stderr.read()[-300:] for p in ps if p.stderr is not None and p.returncode]
    worst, ended = overlaps(log)
    assert ended == 12 and not any(codes), (ended, codes, errors)
    return bool(worst), "12 ended, overlaps %s" % worst


# Races, made to happen ----------------------------------------------------------------------------------------------------------------


def dead_pid():
    p = subprocess.Popen([PY, "-c", "pass"])
    p.wait()
    return p.pid


@probe("gate.lock.two-newcomers", "broken", "gate.take_gate_lock",
       "a dead holder, and two gates that come at once: while the second judges the dead holder, the first takes the lock over. Both then hold it")
def two_newcomers(t):
    gate = t.module("tools/gate/gate.py")
    lock, dead = t.work / "gate.lock", dead_pid()
    lock.mkdir()
    (lock / "holder.txt").write_text("old run pid %d\n" % dead)
    got = []

    def first_comes(pid):
        if pid == dead and not got:
            got.append("busy")
            with contextlib.redirect_stdout(io.StringIO()):
                got[0] = gate.take_gate_lock(str(lock), "first pid %d" % os.getpid(), 0.0, None, "probe", alive=lambda p: p == os.getpid())
            return False
        return pid == os.getpid()
    with contextlib.redirect_stdout(io.StringIO()):
        second = gate.take_gate_lock(str(lock), "second pid %d" % os.getpid(), 0.0, None, "probe", alive=first_comes)
    return got == [None] and second is None, "the first got it: %s; the second got it: %s; the folder says %s" % (
        got == [None], second is None, (lock / "holder.txt").read_text().strip()[:30])


@probe("fleet.lock.recover-beside-a-taker", "broken", "leases.recover",
       "the dead holder's lock passes to A while B recovers it; B moves A's lock aside, and before it is put back C takes the free name")
def recover_race(t):
    t.need("tools/fleet/leases.py")
    leases = t.module("tools/fleet/leases.py")
    lock = t.work / "plan" / "tablet.lock"
    info = lambda token: {"token": token, "pid": os.getpid()}
    assert leases.make(lock, "dead pid %d" % dead_pid(), info("dead"))
    held = leases.read(lock)
    assert leases.free(lock, "dead")[0] and leases.make(lock, "A pid %d" % os.getpid(), info("A"))
    real, took = leases.read, []

    def read(path):
        said = real(path)
        if ".gone-" in str(path) and not took:
            took.append(leases.make(lock, "C pid %d" % os.getpid(), info("C")))
        return said
    leases.read = read
    try:
        leases.recover("tablet", lock, held)
    finally:
        leases.read = real
    now = leases.read(lock)
    return took == [True] and now.info.get("token") == "C", "C took it: %s; the folder is %s's; A was never told" % (took, now.info.get("token"))


@probe("gate.alive.refused", "broken", "measure_wait.process_alive", "the system refuses to open a running process: it must not be called ended")
def refused(t):
    if os.name != "nt":
        raise AssertionError("Windows only")
    wait = t.module("tools/gate/measure_wait.py")
    gate = t.module("tools/gate/gate.py")
    import ctypes
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    out = subprocess.run(["tasklist", "/fo", "csv", "/nh"], capture_output=True, text=True, errors="replace").stdout
    pids = [int(l.split('","')[1]) for l in out.splitlines() if l.startswith('"')]
    shut = []
    for pid in pids:
        h = k32.OpenProcess(0x1000, 0, pid)
        if h:
            k32.CloseHandle(ctypes.c_void_p(h))
        elif ctypes.get_last_error() == 5:
            shut.append(pid)
    if not shut:
        raise AssertionError("no process here refuses to be opened")
    wrong = [p for p in shut if not wait.process_alive(p)]
    return bool(wrong), "%d running processes refuse to be opened; measure_wait calls %d of them ended, gate.py calls %d ended" % (
        len(shut), len(wrong), sum(not gate.process_alive(p) for p in shut))


# The queue's order --------------------------------------------------------------------------------------------------------------------


def places_of(t, leases):
    return leases.Places(t.work / "plan", t.work / "orchestrator", t.work / "state")


def asking(leases, places, resources, task, **more):
    return leases.Request(places, resources, "4", task, say=lambda *a: None, sleep=lambda s: time.sleep(min(s, 0.05)), **more)


@probe("fleet.queue.quiet-holder-wants-card", "good", "leases.Request.acquire",
       "a job holds the quiet machine alone and a game it starts asks for the card, behind another job's request for the card: one of the two must get it")
def quiet_holder(t):
    import threading
    leases = t.module("tools/fleet/leases.py")
    places = places_of(t, leases)
    timed = asking(leases, places, ["quiet"], "timed", kind="check", estimate=5)
    assert timed.acquire(wait=5)
    other, inner, got = asking(leases, places, ["gpu"], "other", kind="check", estimate=1), asking(leases, places, ["gpu"], "inner", kind="check", estimate=20), {}

    def run(name, request):
        got[name] = request.acquire(wait=6)
        if got[name]:
            request.release()
    threads = [threading.Thread(target=run, args=a) for a in (("other", other), ("inner", inner))]
    for thread in threads:
        thread.start()
    for thread in threads:
        thread.join(30)
    timed.release()
    return bool(got.get("inner")), "in 6 s: the other job %s, the game of the quiet machine's own holder %s; %s" % (got.get("other"), got.get("inner"), inner.blocked[:110])


@probe("fleet.queue.negative-estimate", "broken", "leases.Request.enter", "--estimate -600: a job that says it takes less than no time stands before all that asked 20 minutes earlier")
def negative(t):
    leases = t.module("tools/fleet/leases.py")
    places = places_of(t, leases)
    first = asking(leases, places, ["tablet"], "first", estimate=30, clock=lambda: time.time() - 600)
    first.enter()
    try:
        late = asking(leases, places, ["tablet"], "late", estimate=-600)
    except (ValueError, SystemExit) as error:
        first.leave()
        return False, "refused: %s" % error
    late.enter()
    ahead = late.first()
    late.leave()
    first.leave()
    return ahead, "the later one is first: %s" % ahead


@probe("fleet.queue.long-is-served", "good", "leases.Request.enter", "a long job waits while a new short job comes every 30 s: after its allowance it is before all that come later")
def long_served(t):
    leases = t.module("tools/fleet/leases.py")
    places, now = places_of(t, leases), [1_800_000_000.0]
    long = asking(leases, places, ["tablet"], "long", kind="long", estimate=3600, clock=lambda: now[0])
    long.enter()
    passed = 0
    for _ in range(400):
        now[0] += 30
        short = asking(leases, places, ["tablet"], "short", kind="check", estimate=20, clock=lambda: now[0])
        short.enter()
        ahead = short.first()
        short.leave()
        if not ahead:
            break
        passed += 1
    served = long.first()
    long.leave()
    return served and passed * 30 <= 2700 + 1200, "%d short jobs passed it, %.0f minutes" % (passed, passed * 0.5)


# The proof of the narrow choice ----------------------------------------------------------------------------------------------------------


def trial(t, narrow, whole):
    """The verdict shadow.py files for one planted fault, of which the narrow cycle and the whole one say what is given. No build: route.py's cycle,
    ninja and git are stood in for."""
    import types
    shadow = t.module("tools/fleet/shadow.py")
    tree, build = t.work / "tree", t.work / "build"
    (tree / "runtime").mkdir(parents=True)
    (tree / "runtime" / "a.cpp").write_text("int a = 1;\n")
    build.mkdir()
    (build / shadow.route.SCRATCH).write_text("{}")
    sound = {"build_exit": 0, "seconds": {}, "ran": 2, "chosen": ["a_tests", "b_tests"], "failed": {}, "missed": [], "everything": False, "unstable": []}
    answers = [sound, dict(sound, **narrow), dict(sound, **whole)]

    def run(command, **more):
        if "--out" in command:
            place = pathlib.Path(command[command.index("--out") + 1])
            place.mkdir(parents=True, exist_ok=True)
            said = answers.pop(0)
            (place / "cycle.json").write_text(json.dumps(said))
            (place / "ctest-tests.txt").write_text("\n".join(said["chosen"]) + "\n")
        return types.SimpleNamespace(returncode=0, stdout="", stderr="")
    shadow.subprocess = types.SimpleNamespace(run=run)
    shadow.measure_wait = types.SimpleNamespace(wait=lambda *a, **k: None)
    shadow.population = lambda *a: {"code": ["runtime/a.cpp"], "header": [], "data": []}
    shadow.route.Build = lambda folder: types.SimpleNamespace(tree=str(tree), folder=str(folder), tests={}, names={}, ninja="ninja", read_at_run=lambda *a: (0, 0, ()), environment=lambda s: {})
    shadow.route.load_state = lambda folder: {}
    shadow.route.run_tests = lambda *a, **k: {}
    out, argv = t.work / "out.jsonl", sys.argv
    sys.argv = ["shadow.py", "--build", str(build), "--trials", "1", "--kinds", "code", "--out", str(out)]
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            shadow.main()
    finally:
        sys.argv = argv
    row = json.loads(out.read_text().splitlines()[0])
    return row["verdict"]


@probe("shadow.miss", "broken", "shadow.py", "the whole set finds a red test that the narrow choice left out")
def shadow_miss(t):
    said = trial(t, {"chosen": ["a_tests"], "ran": 1}, {"failed": {"b_tests": "fail"}, "missed": ["b_tests"]})
    return said != "MISS", said


@probe("shadow.miss-unsaid", "broken", "shadow.py",
       "the narrow run chose a_tests and is green, the whole run is red with b_tests, and by then b_tests is among the chosen (the narrow run's build has told the graph more)")
def shadow_unsaid(t):
    said = trial(t, {"chosen": ["a_tests"], "ran": 1}, {"failed": {"b_tests": "fail"}})
    return said != "MISS", said
