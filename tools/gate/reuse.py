"""reuse.py: a landing that is run again keeps the passes of the identical tree (mend M-039, the owner's order of 11-30: a retry
plays only what it must), without the game.

A pass is taken from an earlier run only where everything is the same: git's tree hash of a clean tree, the run's level and the
options that decide what a check plays, the computer and its graphics driver, the build tools, the tablet's system build, the disc
images and the live lists that decide what a row refuses (facts()). A changed tree takes nothing: no list of "files a check cannot
see" is used. One fact that cannot be read: nothing is taken.

Taken is only a row that plainly passed in the run that played it: no row of a quarantined check, none with a record (a flake, a
known failure, a note), none still pending, none that was itself taken from another run. Always played (NEVER): the repository
checks, the Windows build and the game data (every other check plays them), the tablet's preparing and removing, harness/self (it
has its own proof, from Icarus), the speed measures (a move keeps their figures). A check that is played again takes with it what
it reads (the gate's own needs, as --only does) and whatever reads it (split()). A timing check keeps its earlier pass like any
other, and its row names the run that gave it.
"""
import datetime
import fnmatch
import hashlib
import json
import os
import pathlib
import platform
import subprocess
import sys

NEVER = ("repo/*", "build/windows", "data/*", "tablet/prepare", "tablet/remove", "harness/self", "measure/*", "speed/*", "github*")
# Steps of the tablet's part: never kept, and played only when a check that needs them is.
HELPERS = ("tablet/prepare", "tablet/remove")
# The picture declarations' check reads the other picture checks' runs; with no declared change its verdict is the tree's alone.
DECLARED, NOTHING_DECLARED = "pictures/declared", "no declared change"
MAX_HOURS = 24.0
LEVELS = ("main", "land")


def never(name):
    return any(fnmatch.fnmatchcase(name, p) for p in NEVER)


def plain_pass(row):
    """Whether a row of a result is a pass that another run of the identical tree may keep."""
    return (row.get("state") == "pass" and row.get("passed") is True and not row.get("records") and "quarantine" not in row
            and not row.get("pending") and not row.get("reused") and not never(str(row.get("check", ""))))


def earlier_passes(work, tree, facts, now=None, max_hours=MAX_HOURS):
    """{check: (row, run's name)} of the newest plain pass each check has in a run in `work` of this very tree and these very facts. A check
    that did not pass when it was played since has none: the newest play decides. {} without a tree or facts."""
    if not tree or not facts:
        return {}
    now = now or datetime.datetime.now()
    runs = []
    for path in pathlib.Path(work).glob("*/result.json"):
        try:
            run = json.loads(path.read_text(encoding="utf-8"))
            if not isinstance(run, dict) or run.get("tree") != tree or run.get("reuse_facts") != facts:
                continue
            if run.get("dirty") is not False or run.get("mode") not in LEVELS or run.get("only"):
                continue
            started = datetime.datetime.fromisoformat(run["started"])
            if not datetime.timedelta(0) <= now - started <= datetime.timedelta(hours=max_hours):
                continue
            runs.append((started, str(run["run"]), [r for r in run["checks"] if isinstance(r, dict)]))
        except (OSError, ValueError, KeyError, TypeError):
            continue
    found, red = {}, set()
    for _, name, rows in sorted(runs, key=lambda r: r[0], reverse=True):
        for row in rows:
            if row.get("check") in found or row.get("check") in red:
                continue
            if plain_pass(row):
                found[row["check"]] = (row, name)
            elif row.get("state") in ("fail", "worse", "tool", "env", "flake", "main", "stress") and not row.get("reused"):
                red.add(row.get("check"))
    return found


def split(selected, needs, passes):
    """(the checks to play, the checks whose earlier pass stands) of the checks `selected`, by the gate's `needs` {check: needs}.
    Played: what has no pass or is NEVER taken; then, until nothing changes, whatever reads a check that is played again (a NEVER
    check, which every run plays, drags nothing) and whatever a played check reads."""
    selected = set(selected)
    play = {n for n in selected if (n not in passes or never(n)) and n not in HELPERS}
    while True:
        more = set()
        for name in selected - play:
            if name == DECLARED and passes[name][0].get("detail") == NOTHING_DECLARED:
                continue
            if any(d in play and not never(d) for d in needs.get(name, ())):
                more.add(name)
        for name in play:
            more |= {d for d in needs.get(name, ()) if d in selected and d not in play}
        if not more:
            return play, selected - play - set(HELPERS)
        play |= more


def taken_rows(reused, passes, tree):
    """The rows a run files for the checks it does not play: the earlier row, named by its run."""
    out = []
    for name in sorted(reused):
        row, run = passes[name]
        out.append(dict(row, seconds=0.0, reused=run, detail="reused from run %s (identical tree %s): %s" % (run, tree[:12], row.get("detail", "")),
                        log=row.get("log")))
    return out


def note(rows):
    """The verdict's line: which passes were taken, from which run."""
    by_run = {}
    for row in rows:
        by_run.setdefault(row["reused"], []).append(row["check"])
    return ["reused %d passes of the identical tree from run %s: %s" % (len(names), run, ", ".join(names))
            for run, names in sorted(by_run.items())]


# The facts ----------------------------------------------------------------------------------------------------------------


def said(command, timeout=60):
    """A program's output, stripped; raises when it cannot be read."""
    r = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout,
                       stdin=subprocess.DEVNULL)
    text = (r.stdout or "").strip()
    if r.returncode != 0 or not text:
        raise OSError("%s: exit %d" % (command[0], r.returncode))
    return text


def tools_of_this_pc(ask=said, environ=os.environ):
    """The build tools and the graphics driver a run of this computer is made with."""
    sdk = pathlib.Path(environ.get("ANDROID_HOME") or pathlib.Path(environ.get("LOCALAPPDATA", "")) / "Android" / "Sdk")
    folders = {}
    for part in ("ndk", "build-tools", "platforms"):
        folders[part] = sorted(p.name for p in (sdk / part).iterdir())
    vswhere = pathlib.Path(environ.get("ProgramFiles(x86)", "C:/Program Files (x86)")) / "Microsoft Visual Studio/Installer/vswhere.exe"
    llvm = pathlib.Path(environ.get("ProgramFiles", "C:/Program Files")) / "LLVM/bin/clang.exe"
    return {"computer": platform.node(), "system": platform.version(), "python": sys.version,
            "graphics": ask(["nvidia-smi", "--query-gpu=name,driver_version", "--format=csv,noheader"]),
            "msvc": ask([str(vswhere), "-latest", "-property", "installationVersion"]),
            "clang": ask([str(llvm), "--version"]).splitlines()[0],
            "cmake": ask(["cmake", "--version"]).splitlines()[0], "ninja": ask(["ninja", "--version"]),
            "rust": ask(["rustc", "--version"]), "android": folders}


def digest(path):
    """The file's hash, "none" where there is no file."""
    try:
        return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()
    except FileNotFoundError:
        return "none"


def facts(options, discs, lists, tablet=None, machine=tools_of_this_pc, say=print):
    """What must be equal besides the tree: `options` (what decides what a check plays), the disc images in `discs` (name, size,
    time), the live lists `lists` (files that decide what a row refuses), the computer (`machine`) and, with `tablet` (a function
    giving the tablet's system build), the tablet. None, said, when one cannot be read: then nothing is taken."""
    try:
        out = {"format": 1, "options": options, "machine": machine(),
               "discs": [[p.name, p.stat().st_size, p.stat().st_mtime_ns] for p in sorted(pathlib.Path(discs).iterdir()) if p.is_file()],
               "lists": {pathlib.Path(p).name: digest(p) for p in lists}}
        if tablet is not None:
            out["tablet"] = tablet()
        return json.loads(json.dumps(out))      # as a result file holds it
    except Exception as error:  # noqa: BLE001 - what cannot be read gives no reuse, never a failed run
        say("gate.py: reuse: no earlier pass is taken: a fact of this run cannot be read (%s: %s)" % (type(error).__name__, error))
        return None
