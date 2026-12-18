"""leases.py: one owner for each test machine, in one fair order, with a holder every older tool can read.

Four tools take these locks, each in its own way, and before this module they did not agree:
  gate.py, the harness, icarus.py   make the folder, write holder.txt (`... since T pid N`), and for gate.lock keep a queue beside it
  orchestrator.py run-with-lock     makes the folder, writes holder.json and `holder`, knows no queue and never sees a dead holder
  icarus_offload.py                 makes a folder of its own, writes holder.json, and takes a lock with no holder.json after 5 s
So a lease here
  stands in the gate's queue (the same folder, the same file names) and takes a lock only when it is first there;
  appears whole: the folder is made aside with holder.txt, holder.json and `holder` in it and renamed into place, so no reader meets a
  lock without its holder, and it goes the same way;
  takes every folder a machine is known by (the tablet and Icarus have two);
  is recovered only when its process is gone, nothing that process started still runs, and a job it had on another machine is gone there.
A holder that cannot be read, or that names no process, is waited for and never recovered.

Order: a waiter's place is the time it asked plus its class's allowance (CLASSES). Short work passes long work, and long work, once its
allowance is over, passes whatever is asked later: nothing waits for ever. The allowance is written into the queue file's time, so
gate.py's own waiters read the same order. A landing's gate (rank 0) still goes first.

The graphics card is the interactive session's while one holds it (tools/gate/interactive.py: the owner's reservation, or a Nebula game
on the player's desktop that nobody scheduled): no `gpu` lock is granted then, whatever the queue says. The place in the queue is kept.
"""
import datetime
import json
import os
import pathlib
import re
import shutil
import time

import hosts
import interactive
import lockholder
import winproc

# Every lock is taken in this order.
ORDER = ("gpu", "quiet", "build", "linux", "tablet", "macos", "ipad", "icarus")
SHORT = 60.0        # seconds: what may use a machine that the first waiter cannot use yet
REMOTE = ("linux", "macos", "ipad", "icarus")
CLASSES = {"blocker": 0.0, "check": 30.0, "normal": 600.0, "long": 2700.0}
RANK = 1                # gate.queue_rank: 0 is a landing's gate
POLL = 0.25
PROBE_EVERY = 30.0      # how often a waiter asks another machine about a dead holder's job
MOVE_SECONDS = 10.0     # a folder someone reads cannot be renamed on Windows: tried again for this long
OWNER_EVERY = 2.0       # how often a gpu waiter asks whether an interactive session holds the card
GAMES = ("nebula.exe", "nebulatest.exe", "nebulavk.exe", "nebulad11.exe")


class Places:
    """Where the locks are. A test gives its own folders; nothing here names a live path but `live()`."""

    def __init__(self, plan, orchestrator, state):
        self.plan, self.orchestrator, self.state = (pathlib.Path(p) for p in (plan, orchestrator, state))

    @classmethod
    def live(cls):
        root = os.environ.get("NEBULA_FLEET_TEST_ROOT")
        if root:
            root = pathlib.Path(root)
            return cls(root / "plan", root / "orchestrator", root / "state")
        if os.environ.get("NEBULA_SELF_TEST") == "1":
            raise RuntimeError("a self-test names its own folders (NEBULA_FLEET_TEST_ROOT)")
        return cls("D:/NebulaWork/plan", "D:/NebulaWork/v2-overhaul/orchestrator", "D:/NebulaWork/v2-overhaul/builds/w8-fleet")

    def locks(self, resource):
        """The lock folders of a machine: the first has the queue."""
        old = self.orchestrator / "locks"
        return {"gpu": [self.plan / "gate.lock"],
                "quiet": [self.plan / "measure.lock"],
                "build": [self.plan / "build.lock"],
                "linux": [old / "linux.lock"],
                "tablet": [self.plan / "tablet.lock", old / "tablet.lock"],
                "macos": [old / "macos.lock"],
                "ipad": [old / "ipad.lock"],
                "icarus": [self.plan / "icarus.lock", self.plan / "icarus-offload.lock"]}[resource]


def stamp(now=None):
    return datetime.datetime.fromtimestamp(time.time() if now is None else now, datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%S.%fZ")


def plain(text):
    """A task's words without anything a holder line's readers would take for a process number."""
    return re.sub(r"\b(pid|since)\b", r"\1_", re.sub(r"[^\w .,:/=+-]", "_", text or "-"))[:120]


# The holder --------------------------------------------------------------------------------------------------------------------


class Held:
    """What a lock folder says of its holder. `pid` None: no process is named. `whole` False: nothing could be read."""

    def __init__(self, text, pid, since, info, whole):
        self.text, self.pid, self.since, self.info, self.whole = text, pid, since, info, whole


def read(lock):
    """The Held of a lock folder, None when it is free."""
    lock = pathlib.Path(lock)
    if not lock.is_dir():
        return None
    text, info = "", {}
    try:
        text = lockholder.read_shared(lock / "holder.txt").decode("utf-8", "replace").strip()
    except OSError:
        pass
    try:
        info = json.loads(lockholder.read_shared(lock / "holder.json").decode("utf-8"))
        info = info if isinstance(info, dict) else {}
    except (OSError, ValueError):
        pass
    if not lock.is_dir():
        return None
    pid, since = lockholder.parse(text)
    if pid is None and isinstance(info.get("pid"), int) and info["pid"] > 0:
        pid, since = info["pid"], info.get("since") if isinstance(info.get("since"), int) else old_since(info)
    if not text and info:
        text = "agent-%s %s pid %s" % (info.get("agent", "?"), plain(str(info.get("task_id") or info.get("label") or "")), info.get("pid"))
    return Held(text or "unreadable holder", pid, since, info, bool(text or info))


def when(text):
    """orchestrator.py's time of taking a lock, in seconds; None when it is none."""
    try:
        return datetime.datetime.strptime(text, "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc).timestamp()
    except (TypeError, ValueError):
        return None


def old_since(info):
    """orchestrator.py writes when the lock was taken, not when its process began: a process that began later is another one."""
    taken, begun = when(info.get("acquired_at")), winproc.started(info["pid"])
    return int(taken) if taken is not None and begun is not None and begun > taken + 2 else None


def why_not_gone(resource, held, alive=winproc.alive, started=winproc.started, below=winproc.descendants, rows=None, ask=hosts.state):
    """"" when the holder is proven gone with all it ran, else the reason its lock stands."""
    if not held.whole:
        return "its holder cannot be read"
    if held.pid is None:
        return "it names no process (taken by hand)"
    if alive(held.pid):
        begun = started(held.pid)
        if held.since is None or begun is None or abs(begun - held.since) <= 2:
            return "process %d runs" % held.pid
    rows = winproc.processes() if rows is None else rows
    left = below(held.pid, held.since, rows) if rows is not None else None
    if left is None:
        return "the processes could not be listed"
    left = [(p, n) for p, n in left if n.lower() not in winproc.SHARED]
    if left:
        return "process %d is gone and what it started still runs: %s" % (held.pid, ", ".join("%s %d" % (n, p) for p, n in left[:4]))
    if resource in ("gpu", "quiet"):
        pids = {p for p, _, _ in rows}
        for p, above, name in rows:
            begun = started(p)
            if name.lower() in GAMES and above not in pids and (held.since is None or begun is None or begun >= held.since - 1):
                return "process %d is gone and a game with no parent still runs: %s %d" % (held.pid, name, p)
    for job in held.info.get("remote") or []:
        said = ask(job["host"], job["token"])
        if said != "gone":
            return "process %d is gone and its job on %s is %s" % (held.pid, job["host"], said)
    if resource in REMOTE and "remote" not in held.info and held.info.get("token"):
        return "process %d is gone and its work on %s has no token to ask for; free it with `recover --checked WHY`" % (held.pid, resource)
    return ""


# The folders --------------------------------------------------------------------------------------------------------------------


def _move(source, target, seconds=MOVE_SECONDS, sleep=time.sleep):
    """Renames a folder. False when the target is there or the source is not; tried again while a reader has a file of it open."""
    end = time.monotonic() + seconds
    while True:
        try:
            os.rename(source, target)
            return True
        except (FileExistsError, FileNotFoundError):
            return False
        except PermissionError:
            if pathlib.Path(target).exists() or not pathlib.Path(source).exists():
                return False
            if time.monotonic() >= end:
                raise
            sleep(0.02)


def _drop(path, seconds=MOVE_SECONDS, sleep=time.sleep):
    """Removes a queue file. A reader that has it open stops that on Windows, and a place left behind by a live process would hold up
    everyone after it: tried again for `seconds`, then an error."""
    end = time.monotonic() + seconds
    while True:
        try:
            pathlib.Path(path).unlink(missing_ok=True)
            return
        except PermissionError:
            if time.monotonic() >= end:
                raise
            sleep(0.02)


def make(lock, text, info):
    """Takes a lock folder, whole from its first moment. False when another holds it."""
    lock = pathlib.Path(lock)
    lock.parent.mkdir(parents=True, exist_ok=True)
    if lock.exists():
        return False
    aside = lock.with_name("%s.taking-%s" % (lock.name, info["token"]))
    try:
        aside.mkdir()
        for name, body in (("holder.txt", text + "\n"), ("holder", text + "\n"), ("holder.json", json.dumps(info, indent=1) + "\n")):
            with open(aside / name, "w", encoding="utf-8", newline="\n") as f:
                f.write(body)
                f.flush()
                os.fsync(f.fileno())
        if os.name != "nt" and lock.exists():   # rename puts a folder over an empty one there
            return False
        return _move(aside, lock)
    finally:
        shutil.rmtree(aside, ignore_errors=True)


def free(lock, token):
    """Frees a lock folder this token holds: (freed, why not)."""
    lock = pathlib.Path(lock)
    held = read(lock)
    if held is None:
        return False, "%s was no longer there" % lock.name
    if held.info.get("token") != token:
        return False, "%s is another's: %s" % (lock.name, held.text)
    away = lock.with_name("%s.freed-%s" % (lock.name, token))
    try:
        if not _move(lock, away):
            return False, "%s could not be moved away" % lock.name
    except OSError as error:
        return False, "%s could not be moved away: %s" % (lock.name, error)
    shutil.rmtree(away, ignore_errors=True)
    return True, ""


def recover(resource, lock, held):
    """Takes away the lock of a holder that is proven gone (why_not_gone gave ""). Read again, moved and read once more, with every other
    recovery kept out: another program's lock is never moved. One that a tool without lockholder.alone put there in between gets it back."""
    lock = pathlib.Path(lock)
    away = lock.with_name("%s.gone-%d-%d" % (lock.name, os.getpid(), time.time_ns()))
    same = lambda now: now is not None and now.text == held.text and now.info.get("token") == held.info.get("token")  # noqa: E731
    with lockholder.alone(lock):
        if not same(read(lock)) or not _move(lock, away):
            return False
        if not same(read(away)):
            _move(away, lock)
            return False
    shutil.rmtree(away, ignore_errors=True)
    return True


# The queue ----------------------------------------------------------------------------------------------------------------------


def queue_folder(lock):
    return pathlib.Path(str(lock) + ".queue")


class Waiter:
    def __init__(self, rank, at, pid, path):
        self.rank, self.at, self.pid, self.path = rank, at, pid, path

    def key(self):
        return self.rank, self.at, self.pid

    def about(self):
        """(the holder line, the waiter's own facts) of its file."""
        try:
            lines = lockholder.read_shared(self.path).decode("utf-8", "replace").splitlines()
        except OSError:
            return "", {}
        try:
            return lines[0], json.loads(lines[1]) if len(lines) > 1 else {}
        except (ValueError, IndexError):
            return lines[0] if lines else "", {}


def waiters(lock, alive=winproc.alive):
    """The lock's waiters in order, gate.py's and this module's. One whose process has ended is removed, as gate.py does."""
    out = []
    try:
        files = list(queue_folder(lock).glob("*.txt"))
    except OSError:
        return out
    for f in files:
        parts = f.stem.split("-")
        if len(parts) != 3 or not all(p.isdigit() for p in parts):
            continue
        rank, at, pid = (int(p) for p in parts)
        if not alive(pid):
            try:
                f.unlink(missing_ok=True)
            except OSError:
                pass        # someone reads it; it counts for nothing
            continue
        out.append(Waiter(rank, at, pid, f))
    return sorted(out, key=Waiter.key)


class Request:
    """One ask for some machines: its place in each queue, then its locks."""

    def __init__(self, places, resources, agent, task, kind="normal", estimate=60.0, limit=1800.0, clock=time.time, sleep=time.sleep,
                 say=print, judge=why_not_gone, owner=None):
        if not 0 <= float(estimate) < float("inf"):
            raise ValueError("an estimate is the seconds a job expects to take, not %s" % estimate)
        unknown = [r for r in resources if r not in ORDER]
        if unknown:
            raise ValueError("no such machine: %s (%s)" % (", ".join(unknown), ", ".join(ORDER)))
        self.places, self.resources = places, sorted(set(resources), key=ORDER.index)
        if kind == "check" and float(estimate) > SHORT:
            kind = "normal"
            say("fleet: a check takes 60 s at the most: this one asks as `normal`. Cut it into cases (`fleet.py batch`)")
        self.agent, self.task, self.kind, self.estimate, self.limit = agent, plain(task), kind, float(estimate), float(limit)
        self.clock, self.sleep, self.say, self.judge = clock, sleep, say, judge
        # Why the card is an interactive session's now ("" when none holds it): tools/gate/interactive.py for this plan folder.
        self.owner = owner if owner is not None else (lambda: interactive.owner_session(self.places.plan))
        self.owner_seen, self.owner_why = None, ""
        self.asked = clock()
        self.pid = os.getpid()
        self.token = "fleet-a%s-%d-%d-%s" % (agent, self.pid, time.time_ns(), os.urandom(4).hex())
        self.remote = []
        self.held, self.files = [], []
        self.granted = self.freed = None
        self.probed = {}
        self.above = None           # the processes this one was started by
        self.blocked = ""

    def line(self):
        return "agent-%s %s token=%s %s" % (self.agent, self.task, self.token, lockholder.named(self.pid))

    def info(self, resource):
        pid, since = lockholder.parse(self.line())
        out = {"resource": resource, "agent": self.agent, "task_id": self.task, "label": self.task, "token": self.token, "pid": pid,
               "since": since, "class": self.kind, "estimate_s": self.estimate, "limit_s": self.limit, "asked": self.asked,
               "acquired_at": stamp(self.clock())[:19] + "Z", "taken": self.clock(), "tool": "fleet"}
        if self.remote:
            out["remote"] = self.remote
        return out

    def enter(self):
        """One place, the same in every queue, later by twice what the job expects to take (20 minutes at the most): the shorter goes first,
        and none is passed for ever. One place in all: two requests for the same two machines then meet in the same order at both."""
        at = int((self.asked + CLASSES[self.kind] + 2 * min(self.estimate, 600.0)) * 1000)
        body = self.line() + "\n" + json.dumps({"class": self.kind, "estimate_s": self.estimate, "asked": self.asked, "agent": self.agent,
                                                "task": self.task, "resources": self.resources}) + "\n"
        folders = [(r, queue_folder(self.places.locks(r)[0])) for r in self.resources]
        while True:
            made = []
            try:
                for resource, folder in folders:
                    folder.mkdir(parents=True, exist_ok=True)
                    path = folder / ("%d-%d-%d.txt" % (RANK, at, self.pid))
                    with open(path, "x", encoding="utf-8", newline="\n") as f:
                        f.write(body)
                    made.append((resource, path))
            except FileExistsError:
                for _, path in made:
                    _drop(path)
                at += 1
                continue
            except OSError:
                for _, path in made:
                    _drop(path)
                raise
            self.files = made
            return

    def leave(self):
        files, self.files = self.files, []
        for _, path in files:
            try:
                _drop(path)
            except OSError as error:
                self.say("fleet: a place in the queue could not be given up, it holds up others until this process ends: %s" % error)

    def stuck(self, waiter, here):
        """Whether a waiter before us asks for a second machine too, which another holds for at least as long as we need this one. Such a
        one cannot use this machine now, and a short job may. It is held up by one short job at the most: once its other machine is free,
        nobody passes it."""
        if self.estimate > SHORT:
            return False
        facts = waiter.about()[1]
        for other in facts.get("resources") or ():
            if other == here or other not in ORDER or other in self.resources:
                continue
            held = next((h for h in (read(lock) for lock in self.places.locks(other)) if h is not None), None)
            if held is None:
                continue
            taken, estimate = held.info.get("taken"), held.info.get("estimate_s")
            left = taken + estimate - self.clock() if taken and estimate else 0
            if left <= 0 or left >= self.estimate:
                return True
        return False

    def first(self):
        """Whether this is the first waiter at every machine it asks for; else `blocked` says who is before it."""
        for resource, path in self.files:
            order = waiters(self.places.locks(resource)[0])
            while order and order[0].path.name != path.name and self.stuck(order[0], resource):
                order.pop(0)
            if not order or order[0].path.name != path.name:
                self.blocked = "%s: %s is first" % (resource, order[0].about()[0] if order else "nobody (its place was lost)")
                return False
        return True

    def measured(self):
        """Whether another has the quiet machine: a game or a compile that starts now would wait for it with its machine in its hand, or spoil its figures. One that
        was started by the measure itself does not wait for it."""
        mine = [r for r in ("gpu", "build") if r in self.resources]
        if not mine or "quiet" in self.resources:
            return False
        if self.above is None:
            self.above = winproc.above(self.pid)
        for lock in self.places.locks("quiet"):
            held = read(lock)
            if held is not None and held.pid not in self.above:
                self.blocked = "%s: free, and kept so while the quiet machine is held by %s" % (mine[0], held.text)
                self.try_recover("quiet", lock, held)
                return True
        return False

    def kept_for_session(self):
        """Whether an interactive session holds the card this request asks for: then nothing is taken (`blocked` says whose it is)."""
        if "gpu" not in self.resources:
            return False
        now = self.clock()
        if self.owner_seen is None or now - self.owner_seen >= OWNER_EVERY:
            self.owner_seen, self.owner_why = now, self.owner()
        if self.owner_why:
            self.blocked = "gpu: kept for %s; scheduled work waits until it ends" % self.owner_why
            return True
        return False

    def take(self):
        """Every lock folder of every machine, or none."""
        for resource in self.resources:
            for lock in self.places.locks(resource):
                if not make(lock, self.line(), self.info(resource)):
                    held = read(lock)
                    self.blocked = "%s: held by %s" % (resource, held.text if held else "someone just now")
                    self.give_back()
                    if held is not None:
                        self.try_recover(resource, lock, held)
                    return False
                self.held.append((resource, lock))
        return True

    def try_recover(self, resource, lock, held):
        key = (str(lock), held.text)
        if self.clock() < self.probed.get(key, 0):
            return
        why = self.judge(resource, held)
        if why:
            self.probed[key] = self.clock() + (PROBE_EVERY if held.info.get("remote") else 2.0)
            self.blocked += " (%s)" % why
        elif recover(resource, lock, held):
            self.say("fleet: %s was held by a run that is gone: freed (%s)" % (resource, held.text))

    def give_back(self):
        """Frees what is held. The problems, empty when every lock went."""
        problems = []
        for resource, lock in reversed(self.held):
            ok, why = free(lock, self.token)
            if not ok:
                problems.append("%s: %s" % (resource, why))
        self.held = []
        return problems

    def acquire(self, wait=None):
        """True when every machine is this request's; False when `wait` seconds passed. The places in the queues are given up either way."""
        said = 0.0
        try:
            while True:
                # While another measures we stand in nobody's way: the measure's own game asks for the card too, and gate.py looks at the
                # first place alone. Our place is the same when we come back.
                if self.measured():
                    self.leave()
                elif not self.files or not all(path.exists() for _, path in self.files):     # the last: removed by hand or by a tool
                    self.leave()
                    self.enter()
                if self.files and not self.kept_for_session() and self.first() and self.take():
                    self.granted = self.clock()
                    return True
                now = self.clock()
                if wait is not None and now - self.asked >= wait:
                    return False
                if now - self.asked > 5 and now >= said:
                    self.say("fleet: waited %.0f s: %s" % (now - self.asked, self.blocked))
                    said = now + 60
                self.sleep(POLL)
        except BaseException:
            self.give_back()
            raise
        finally:
            self.leave()

    def release(self):
        problems = self.give_back()
        self.freed = self.clock()
        return problems


# What is going on --------------------------------------------------------------------------------------------------------------


def board(places, now=None):
    """Each machine: its holder, how long it has it, who waits in which order and when each is expected to start."""
    now = time.time() if now is None else now
    out = []
    for resource in ORDER:
        locks = places.locks(resource)
        held = next(((lock, h) for lock in locks for h in [read(lock)] if h is not None), None)
        row = {"resource": resource, "held": None, "waiting": []}
        at = now
        if held is not None:
            h = held[1]
            taken, estimate, limit = (h.info.get(k) for k in ("taken", "estimate_s", "limit_s"))
            taken = taken or when(h.info.get("acquired_at"))
            left = max(0.0, taken + estimate - now) if taken and estimate is not None else None
            row["held"] = {"by": h.text, "lock": str(held[0]), "seconds": round(now - taken, 1) if taken else None,
                           "expected_s": None if left is None else round(left, 1), "over_limit": bool(taken and limit and now > taken + limit),
                           "alive": None if h.pid is None else winproc.alive(h.pid)}
            at = None if left is None else now + left
        for w in waiters(locks[0]):
            text, facts = w.about()
            row["waiting"].append({"who": text, "class": facts.get("class", "gate"), "estimate_s": facts.get("estimate_s"),
                                   "waited_s": round(now - facts.get("asked", w.at / 1000.0), 1),
                                   "starts_in_s": None if at is None else round(at - now, 1)})
            at = None if at is None or facts.get("estimate_s") is None else at + facts["estimate_s"]
        out.append(row)
    return out
