"""fleet.py: runs one job with the machines it needs, and keeps a record of where its time went.

    fleet.py run --agent N --resources gpu[ quiet] --task-id ID [--class check] [--estimate S] [--limit S] [--stall S] -- COMMAND
    fleet.py run --agent N --resources linux --on linux --task-id ID -- SHELL TEXT        the command runs on that machine
    fleet.py batch --agent N --resources gpu --task-id ID --cases CASES.json --results RESULTS.json      one request for each case
    fleet.py status [--json]          who holds what, who waits, when each is expected to start
    fleet.py stats [--since HOURS]    queue wait and work by machine and class, from the records
    fleet.py recover RESOURCE [--checked WHY]     frees a lock whose holder is proven gone; --checked: you looked and say what you saw

The lock is asked for as late as possible: build, copy and stage first, judge after. A run ends with the command's own code, or 75 (the
machine was not free within --wait), 124 (--limit), 125 (--stall: no output and no change of --progress for that long), 126 (it could not
be started or recorded), 70 (a lock could not be freed), 71 (a job on another machine could not be shown to have ended: its lock stands),
72 (the command ended with 0 and left programs running, which were ended).

A batch gives the machine up after every case, so a short job never waits for a whole batch: its first case asks as `long`, the later ones as
`normal` (tools/fleet/replay_locks.py shows why). CASES.json: a list of {"id", "command": [...], "estimate_s", "limit_s", "stall_s",
"inputs": [files]}. A case is kept from an earlier RESULTS.json only when it ended with 0 and its command and the content of every input
are the same; a case that failed, was lost or names no input is played again. The batch ends with 0 only when every case did.

A `gpu` run stands aside for an interactive session (tools/gate/interactive.py: the owner's reservation, or a Nebula game on the player's
desktop that nobody scheduled): none is granted the card while one holds it (leases.py), and a run already holding it has its processes
suspended until the session ends, never ended; that time is not the run's (its limit and stall clocks wait; attempt.json spans.yielded_s).

Each run has its own folder, STATE/attempts/<time>-aN-<task>-<process>: attempt.json (asked, granted, started, first output, ended, freed)
and output.log. A folder is never used twice.
"""
import argparse
import glob
import hashlib
import json
import os
import pathlib
import re
import signal
import statistics
import subprocess
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
for folder in (HERE, HERE.parent / "gate"):
    if str(folder) not in sys.path:
        sys.path.insert(0, str(folder))
import background  # noqa: E402
import hosts  # noqa: E402
import interactive  # noqa: E402
import leases  # noqa: E402
import winproc  # noqa: E402
import yielding  # noqa: E402

BUSY, LIMIT, STALL, NO_START, NOT_FREED, LOST, LEFT, STOPPED = 75, 124, 125, 126, 70, 71, 72, 130
SETTLE = 15.0       # what the run started may take this long to end after it
# Tools that take the same lock themselves: a lease around one waits for itself until its limit.
OWN_LOCK = {"gpu": ("gate.py", "run_overhaul_gpu_verify.py", "orchestrator.py", "--gate-lock"),
            "tablet": ("--device-lock", "orchestrator.py", "hw_runner.py"),
            "icarus": ("icarus.py", "icarus_writer.py", "icarus_offload.py", "fast_pipeline.py"),
            "linux": ("orchestrator.py", "hw_runner.py"), "macos": ("orchestrator.py", "hw_runner.py"),
            "ipad": ("orchestrator.py", "hw_runner.py"), "quiet": ("measure.py", "pace.py"), "build": ()}


def own_lock(resources, command):
    if command and pathlib.PurePath(command[0]).name.lower() in ("cmd", "cmd.exe") and not any(re.match(r"/[a-z]*[ckCK]", part) for part in command[1:]):
        return "cmd.exe without /c does nothing and ends with 0 (Git Bash turns /c into a path: write //c)"
    names = [pathlib.PurePath(part).name for part in command]
    for resource in resources:
        for tool in OWN_LOCK[resource]:
            if tool in names or any(part.startswith(tool + "=") for part in command):
                return "%s takes the lock of `%s` itself: run it without fleet.py" % (tool, resource)
    return ""


class Record:
    """attempt.json, written whole at each step. A record that cannot be written never keeps a lock held."""

    def __init__(self, folder, facts):
        self.folder, self.facts, self.trouble = folder, dict(facts, spans={}), ""

    def write(self):
        aside = self.folder / "attempt.json.part"
        with open(aside, "w", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(self.facts, indent=1) + "\n")
            f.flush()
            os.fsync(f.fileno())
        os.replace(aside, self.folder / "attempt.json")

    def mark(self, name, must=False, **more):
        self.facts["spans"].setdefault(name, time.time())
        self.facts.update(more)
        try:
            self.write()
        except OSError as error:
            self.trouble = self.trouble or "the record could not be written: %s" % error
            if must:
                raise


def new_folder(places, agent, task):
    name = "%s-a%s-%s-%d" % (time.strftime("%Y%m%d-%H%M%S", time.gmtime()), agent,
                             "".join(c if c.isalnum() or c in "-_." else "_" for c in task)[:40], os.getpid())
    for n in range(100):
        folder = places.state / "attempts" / (name + ("-%d" % n if n else ""))
        try:
            folder.mkdir(parents=True)
            return folder
        except FileExistsError:
            continue
    raise OSError("no new folder for the run")


def newest(patterns):
    """Something that changes when a file of `patterns` does."""
    seen = []
    for pattern in patterns:
        for path in glob.glob(pattern, recursive=True):
            try:
                s = os.stat(path)
                seen.append((path, s.st_size, s.st_mtime_ns))
            except OSError:
                pass
    return tuple(sorted(seen))


def stand_aside(job, why, owner, stopped, every=0.5, say_=None):
    """Suspends the run's processes while `owner()` says an interactive session holds the card, then resumes each as often as it was
    suspended. Returns the seconds it stood still. Nothing is ended."""
    tell = say_ or say
    tell("fleet: the run stands still: the graphics card is kept for %s" % why)
    began, done = time.monotonic(), {}
    try:
        while owner() and job.child.poll() is None and not stopped.is_set():
            for pid, _ in job.running():
                if done.get(pid, 0) < yielding.AGAIN_AT_MOST and not yielding.suspended(pid) and yielding.suspend(pid):
                    done[pid] = done.get(pid, 0) + 1
            time.sleep(every)
    finally:
        for pid, times in done.items():
            for _ in range(times):
                yielding.resume(pid)
    seconds = time.monotonic() - began
    tell("fleet: the run goes on after %.0f s" % seconds)
    return seconds


def watch(job, log, record, limit, stall, progress, echo, stopped, poll=0.1, owner=None, aside=stand_aside):
    """Follows the run to its end: (outcome, detail). Its output goes on to `echo`. `owner`: for a run holding the card, why an interactive
    session holds it now ("" when none); while one does, `aside` holds the run still and the time is not counted against it."""
    began = changed = looked = owner_looked = time.monotonic()
    at, state = 0, newest(progress)

    def pass_on():
        nonlocal at
        with open(log, "rb") as f:
            f.seek(at)
            new = f.read()
        if new:
            at += len(new)
            record.facts["spans"].setdefault("first_output", time.time())
            echo.write(new.decode("utf-8", errors="replace"))
            echo.flush()
        return bool(new)
    while True:
        ended = job.child.poll() is not None
        now = time.monotonic()
        if pass_on():
            changed = now
        if ended:
            return "ended", ""
        if stopped.is_set():
            return "stopped", "ended from outside"
        if owner is not None and now - owner_looked >= 1.0:
            owner_looked = now
            why = owner()
            if why:
                seconds = aside(job, why, owner, stopped)
                began, changed, looked, owner_looked = began + seconds, changed + seconds, looked + seconds, time.monotonic()
                spans = record.facts["spans"]
                spans["yielded_s"] = round(spans.get("yielded_s", 0.0) + seconds, 3)
                continue
        if now - began >= limit:
            return "limit", "still running after %.0f s" % limit
        if stall and now - looked >= min(1.0, stall / 4):
            looked, seen = now, newest(progress)
            if seen != state:
                state, changed = seen, now
            if now - changed >= stall:
                return "stall", "no output and no progress for %.0f s" % stall
        time.sleep(poll)


def settle(job, seconds):
    """Waits for what the run started to end, then ends it: a card handed on before the last game has let go of it would be shared.
    Returns what had to be ended."""
    end = time.monotonic() + seconds
    while job.running() and time.monotonic() < end:
        time.sleep(0.05)
    return job.stop()


def say(text):
    print(text, file=sys.stderr, flush=True)


def play(args, asked, record, folder, command, env, echo, stopped):
    """The run itself, its machines held: (exit code, whether the lock must stand)."""
    outcome, detail, job = "not-started", "", None
    try:
        job = winproc.Job()
        with open(folder / "output.log", "wb") as out:
            job.start(background.wrap(command, env), stdout=out, stderr=out, env=env, stdin=subprocess.DEVNULL,
                      cwd=args.cwd or None)
        record.mark("started", outcome="running", child=job.child.pid)
        outcome, detail = watch(job, folder / "output.log", record, args.limit, args.stall, args.progress, echo, stopped,
                                owner=asked.owner if "gpu" in asked.resources else None)
    except OSError as error:
        detail = "%s: %s" % (type(error).__name__, error)
        say("fleet: the run could not be made: " + detail)
    own = job.child.poll() if job is not None and job.child is not None else None
    code = {"ended": own, "limit": LIMIT, "stall": STALL, "stopped": STOPPED}.get(outcome, NO_START)
    record.mark("ended", outcome=outcome, exit=own, detail=detail)
    if job is not None:
        if outcome in ("limit", "stall"):
            record.facts["left_running"] = ["%s %d" % (n, p) for p, n in job.running()]
            say("fleet: %s: %s" % (outcome, detail))
        ended = settle(job, SETTLE if outcome == "ended" else 0.0) if job.child is not None else []
        if ended and outcome == "ended":
            record.facts["outlived"] = ["%s %d" % (n, p) for p, n in ended]
            say("fleet: ended what the run left behind: %s" % ", ".join(record.facts["outlived"]))
            code = code or LEFT
        job.close()
    stands = False
    if args.on and (outcome != "ended" or own == 255):
        now = hosts.state(args.on, asked.token)
        if now == "running":
            now = hosts.end(args.on, asked.token)
        record.facts["remote_state"] = now
        stands = now != "gone"
    record.mark("down")
    return code, stands


def run(args, places, echo=sys.stdout, judge=leases.why_not_gone):
    command = args.command[1:] if args.command[:1] == ["--"] else list(args.command)
    if not command:
        say("fleet: no command after --")
        return NO_START
    mine = set(filter(None, os.environ.get("NEBULA_FLEET_RESOURCES", "").split(",")))
    why = own_lock(args.resources, command) or background.loud(command)
    if mine & set(args.resources):
        why = why or "this run already holds %s" % ", ".join(sorted(mine & set(args.resources)))
    if why:
        say("fleet: refused: " + why)
        return NO_START
    if args.kind == "check" and args.limit > max(120.0, 3 * args.estimate):
        args.limit = max(120.0, 3 * args.estimate)          # a check that takes many times what it said is no check
    asked = leases.Request(places, args.resources, args.agent, args.task_id, args.kind, args.estimate, args.limit, say=say, judge=judge)
    if args.on:
        asked.remote = [{"host": args.on, "token": asked.token}]
        command = hosts.command(args.on, asked.token, " ".join(command))
    elif set(args.resources) & set(leases.REMOTE):
        say("fleet: without --on a job left on the other machine cannot be found again")
    try:
        folder = new_folder(places, args.agent, args.task_id)
        args.folder = str(folder)
        record = Record(folder, {"schema": "nebula-attempt/1", "attempt": folder.name, "agent": args.agent, "task": args.task_id,
                                 "class": asked.kind, "resources": asked.resources, "on": args.on, "command": args.command, "token": asked.token,
                                 "estimate_s": args.estimate, "limit_s": args.limit, "outcome": "waiting", "exit": None})
        record.mark("asked", must=True)
    except OSError as error:
        say("fleet: not started, its record cannot be written: %s" % error)
        return NO_START
    stopped, old = threading.Event(), {}
    for name in ("SIGINT", "SIGTERM", "SIGBREAK"):
        if hasattr(signal, name) and threading.current_thread() is threading.main_thread():
            old[name] = signal.signal(getattr(signal, name), lambda *_: stopped.set())

    def sleep(seconds):
        if stopped.wait(seconds):
            raise KeyboardInterrupt
    asked.sleep = sleep
    env = dict(os.environ, NEBULA_FLEET_TOKEN=asked.token, NEBULA_FLEET_ATTEMPT=str(folder),
               NEBULA_FLEET_RESOURCES=",".join(sorted(mine | set(asked.resources))), WAVE7_LOCK_AGENT=str(args.agent),
               W7_RUN_LOCK=str(folder / "harness.lock"))
    code, stands = NO_START, False
    try:
        if asked.acquire(args.wait):
            record.mark("granted")
            code, stands = play(args, asked, record, folder, command, env, echo, stopped)
        else:
            record.mark("ended", outcome="busy", detail=asked.blocked)
            say("fleet: not free within %g s: %s" % (args.wait, asked.blocked))
            code = BUSY
    except KeyboardInterrupt:
        record.mark("ended", outcome="cancelled")
        code = STOPPED
    except OSError as error:
        record.mark("ended", outcome="not-started", detail=str(error))
        say("fleet: %s: %s" % (type(error).__name__, error))
    finally:
        if stands:
            say("fleet: the job on %s cannot be shown to have ended (%s): its lock stands until a waiter or `recover` finds it gone"
                % (args.on, record.facts.get("remote_state")))
            record.mark("kept", outcome="lost")
            code = LOST
        elif asked.held:
            problems = asked.release()
            record.mark("freed", **({"release_problems": problems} if problems else {}))
            if problems:
                say("fleet: " + "; ".join(problems))
                code = NOT_FREED
        for name, handler in old.items():
            signal.signal(getattr(signal, name), handler)
    if record.trouble:
        say("fleet: " + record.trouble)
    return code


def identity(case, args):
    """What a case is: its command, the machine and the folder it runs in, the settings it can read and the content of its inputs. "" (never
    kept) when it names no input, one cannot be read, or its command names a file that is not among them."""
    folder = pathlib.Path(args.cwd or ".")
    inputs = {str((folder / name).resolve()) for name in case.get("inputs", [])}
    named = {str((folder / a).resolve()) for a in case["command"][1:] if a and len(a) < 300 and (folder / a).is_file()}
    if not inputs or named - inputs:
        return ""
    settings = {k: v for k, v in os.environ.items() if k.upper().startswith(("NEBULA_", "GALAXY_", "LUMA_"))}
    h = hashlib.sha256(json.dumps([case["command"], sorted(args.resources), args.on, str(folder.resolve()), sorted(settings.items())]).encode())
    for name in sorted(inputs):
        try:
            with open(name, "rb") as f:
                h.update(("\0%s\0" % name).encode() + hashlib.file_digest(f, "sha256").digest())
        except OSError:
            return ""
    return h.hexdigest()


def batch(args, places, echo=sys.stdout):
    cases = json.loads(pathlib.Path(args.cases).read_text(encoding="utf-8"))
    ids = [c["id"] for c in cases]
    if not cases or len(set(ids)) != len(ids):
        say("fleet: a batch has at least one case and each has its own id")
        return NO_START
    results, kept = pathlib.Path(args.results), {}
    if results.exists():
        for row in json.loads(results.read_text(encoding="utf-8"))["cases"]:
            if row["exit"] == 0 and row["identity"]:
                kept[row["id"]] = row
    out, first = [], True
    for case in cases:
        who = identity(case, args)
        if who and kept.get(case["id"], {}).get("identity") == who:
            out.append(dict(kept[case["id"]], kept=True))
        else:
            one = argparse.Namespace(agent=args.agent, resources=args.resources, task_id="%s.%s" % (args.task_id, case["id"]),
                                     kind="long" if first else "normal", estimate=case["estimate_s"], limit=case["limit_s"],
                                     stall=case.get("stall_s", 0.0), progress=case.get("progress", []), wait=None, on=args.on, cwd=args.cwd,
                                     command=list(case["command"]), folder=None)
            code = run(one, places, echo)
            first = False
            # What a case read while it ran must still be what was named when it began.
            out.append({"id": case["id"], "exit": code, "identity": who if who == identity(case, args) else "", "attempt": one.folder, "kept": False})
            if code == STOPPED:
                break
        aside = results.with_suffix(".part")
        aside.write_text(json.dumps({"schema": "nebula-batch/1", "asked": ids, "cases": out}, indent=1) + "\n", encoding="utf-8", newline="\n")
        os.replace(aside, results)
    bad = [r["id"] for r in out if r["exit"] != 0] + ids[len(out):]
    say("fleet: batch %s: %d of %d cases ended with 0, %d kept from before%s" % (
        args.task_id, len(ids) - len(bad), len(ids), sum(r["kept"] for r in out), "; not: " + ", ".join(bad[:8]) if bad else ""))
    return 1 if bad else 0


def status(places, as_json):
    rows = leases.board(places)
    if as_json:
        print(json.dumps(rows, indent=1))
        return 0
    for row in rows:
        h = row["held"]
        print("%-7s %s" % (row["resource"], "free" if h is None else "held %s s, %s left%s%s: %s" % (
            "?" if h["seconds"] is None else "%.0f" % h["seconds"], "?" if h["expected_s"] is None else "%.0f s" % h["expected_s"],
            ", OVER ITS LIMIT" if h["over_limit"] else "", ", its process is gone" if h["alive"] is False else "", h["by"])))
        for w in row["waiting"]:
            print("        waits %.0f s (%s), starts in %s: %s" % (w["waited_s"], w["class"],
                                                                 "?" if w["starts_in_s"] is None else "%.0f s" % w["starts_in_s"], w["who"]))
    session = interactive.owner_session(places.plan)
    print("session %s" % ("gpu kept for " + session if session else "none: scheduled gpu work may run"))
    return 0


def percentile(values, p):
    """The nearest-rank percentile."""
    ordered = sorted(values)
    return ordered[max(0, -(-len(ordered) * p // 100) - 1)]


def stats(places, hours):
    groups, since = {}, time.time() - hours * 3600
    for path in sorted((places.state / "attempts").glob("*/attempt.json")):
        try:
            a = json.loads(path.read_text(encoding="utf-8"))
        except (OSError, ValueError):
            continue
        s = a.get("spans", {})
        if s.get("asked", 0) >= since and "granted" in s and "freed" in s:
            groups.setdefault(("+".join(a["resources"]), a["class"]), []).append((s["granted"] - s["asked"], s["freed"] - s["granted"]))
    print("machine\tclass\tn\twait_p50_s\twait_p95_s\twait_max_s\theld_p50_s\theld_max_s")
    for (machine, kind), rows in sorted(groups.items()):
        wait, held = [r[0] for r in rows], [r[1] for r in rows]
        print("%s\t%s\t%d\t%.2f\t%.2f\t%.2f\t%.2f\t%.2f" % (machine, kind, len(rows), statistics.median(wait), percentile(wait, 95), max(wait),
                                                         statistics.median(held), max(held)))
    return 0


def recover(places, resource, checked):
    code = 0
    for lock in places.locks(resource):
        held = leases.read(lock)
        if held is None:
            print("%s: free" % lock)
            continue
        why = leases.why_not_gone(resource, held)
        if why and checked and held.pid is not None and not winproc.alive(held.pid):
            print("%s: %s; freed on your word: %s" % (lock, why, checked))
            why = ""
        if why:
            print("%s: stands: %s (%s)" % (lock, why, held.text))
            code = 1
        elif leases.recover(resource, lock, held):
            print("%s: freed, its holder is gone (%s)" % (lock, held.text))
        else:
            print("%s: changed hands just now" % lock)
            code = 1
    return code


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="what", required=True)
    r = sub.add_parser("run")
    r.add_argument("--agent", type=int, required=True)
    r.add_argument("--resources", nargs="+", required=True, choices=leases.ORDER)
    r.add_argument("--task-id", required=True)
    r.add_argument("--class", dest="kind", choices=tuple(leases.CLASSES), default="normal")
    r.add_argument("--estimate", type=float, default=60.0)
    r.add_argument("--limit", type=float, default=1800.0)
    r.add_argument("--stall", type=float, default=0.0)
    r.add_argument("--progress", action="append", default=[], help="a file pattern whose change is progress, beside the output")
    r.add_argument("--wait", "--timeout", type=float, default=None, help="the longest wait for the machine; none: as long as it takes")
    r.add_argument("--on", choices=("linux", "macos", "ipad", "icarus"), default=None)
    r.add_argument("--cwd", default="")
    r.add_argument("command", nargs=argparse.REMAINDER)
    b = sub.add_parser("batch")
    b.add_argument("--agent", type=int, required=True)
    b.add_argument("--resources", nargs="+", required=True, choices=leases.ORDER)
    b.add_argument("--task-id", required=True)
    b.add_argument("--cases", required=True)
    b.add_argument("--results", required=True)
    b.add_argument("--on", choices=("linux", "macos", "ipad", "icarus"), default=None)
    b.add_argument("--cwd", default="")
    s = sub.add_parser("status")
    s.add_argument("--json", action="store_true")
    t = sub.add_parser("stats")
    t.add_argument("--since", type=float, default=24.0)
    c = sub.add_parser("recover")
    c.add_argument("resource", choices=leases.ORDER)
    c.add_argument("--checked", default="")
    args = p.parse_args(argv)
    places = leases.Places.live()
    if args.what == "run":
        return run(args, places)
    if args.what == "batch":
        return batch(args, places)
    if args.what == "status":
        return status(places, args.json)
    if args.what == "stats":
        return stats(places, args.since)
    return recover(places, args.resource, args.checked)


if __name__ == "__main__":
    for stream in (sys.stdout, sys.stderr):
        if hasattr(stream, "reconfigure"):
            stream.reconfigure(encoding="utf-8", errors="replace")
    sys.exit(main())
