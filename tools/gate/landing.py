"""landing.py: the landing queue and its batches (package T4, docs/plan/04-GATE-AND-MAIN.md), without the game.

    gate.py land BRANCH [BRANCH ...]     put the branches in the queue and wait until each is landed, failed or does not apply
    gate.py land --queue                 run what waits in the queue, take nothing new

The queue is a file, D:/NebulaWork/plan/landing-queue.tsv: time, branch, agent, state, commit, run folder, note, also; it is
changed only under a lock folder beside it. `also` is what the caller asked for with `gate.py land --also NAMES`: checks, by
the names the gate gives them, that run in this landing besides what the changed files need (a repair's check); a batch runs
the union of the `also` of its branches. A file of seven columns (before `also`) is read as it is. A state is `waiting`, `running`, `landed`, `failed`, `conflict` or
`superseded` (a waiting row of a step that a batch landed afterwards: after each run, and before `land --queue` takes rows,
the runner closes each row `native/<ID>` that waits and was added before the row `batch/<ID>` which is `landed`, with a note
naming that branch and its commit; `land --queue` never runs such a row, mend M-028). A caller
puts its branches in the queue and, when no queue runner is alive (the runner lock folder), becomes the runner; otherwise it
waits until its branches reach an end state. The runner:

  1. takes every waiting branch in queue order;
  2. in the work folder the gate owns (D:/NebulaWork/MarioGalaxyRecomp/Nebula-landing) starts a temporary branch at
     origin/main and replays each branch's own commits on top, in order (history stays a straight line). A branch that does
     not apply cleanly is taken out as `conflict`, with the names of the files (it is not judged; the others go on);
  3. picks the checks from the union of the batch's changed files (tools/gate/scope.py); the tip is first proved on the second
     PC when it is there and free (`precheck`, tools/gate/icarus.py; a step that fails there fails the batch and nothing more
     runs); then runs the checks once on the tip
     (`gate.py --main --move --scope ...` of the landing tree: the run's own move of main, with the pictures' approval and
     GitHub's rule, is the landing);
  4. VERDICT pass: every branch is `landed` with its new commit. VERDICT fail with one branch: it is `failed`. With several:
     the batch is halved until it is known which fail (below); those are `failed` with their own KIND lines, the rest are
     landed. VERDICT not-judged (a tool or the machine, not the change): nothing lands, every branch goes back to `waiting`,
     the run ends and the tool or machine lines are printed.

A refusal the run itself attributes to the machine (mend M-053): the verdict is not-judged, it has KIND lines that count and
every one of them is of the kind `env`. Such a run is played once more at once, on the identical tree (the landing tree still
holds the very commit, with no change to a tracked file), where the identical-tree rule keeps what it keeps (reuse.py). Only
one: a second refusal stands, also for the caller that runs the branches once itself (the queue's note carries the mark).
Never after a fail or a worse, a tool fault, or a run with no line that attributes it.

A refused branch never shares a run (mend M-053): a branch whose failure is stored (the same failure three times' store,
cleared when it lands) is taken out of the others' batch and run alone, after them.

A caller whose branches another caller's runner took into its run and left not judged (that run judged nothing, or the runner
broke) has not had a run of its own: it runs them once itself, as the runner, before it ends (mend M-006). Not judged by its
own run, it ends not judged, as before.

Halving. The failing set S is known to hold a fault; U is what has not been told apart from it. Half of S is run alone (the
first half, rounded down). Passing, it lands at once and the other half is the failing set (when that is one branch, it is
named without a run: the others passed and landed, and the run that held it failed). Failing, that half is the failing set
and the other half joins U. When S is one branch it is named failed; when S is empty U is run once together and landed, or
becomes S. A batch of three with the fault in the first or the last branch takes three runs; in the middle, four (one run for
each branch that must be proved).

Batches of written steps (mend M-018, `plan.py batch`). A branch named batch/<ID> is the step tool's own: its tip is the step's
state commit `Plan: step <ID> landed`, whose message says `Own-base: <sha>` (only the commits after it are replayed: the step's
own, never those of a step under it) and, when the step needs other branches of its batch, `Needs-branch: <names>`. The runner
puts a needed branch first. A branch whose needed branch is neither on the run's temporary branch nor landed is held (`conflict`,
"held: it needs ...", not judged), so a step never lands without the steps it needs, also while a batch is halved. A state commit
of a batch branch that does not apply because a row beside its own changed is made again on steps.tsv as the run has it (the row
of its own step, the same message). The same failure three times is counted under native/<ID>.

For each caller the last lines are the KIND lines of the runs that decided its branches and one VERDICT line; the exit code is
0 landed, 1 fail, 2 not judged (a branch that does not apply or a tool or machine fault), 3 the same failure three times
(tools/plan/failures.py: the signature of a failed branch is its first failing check and that check's first error line; a tool
or machine fault never counts toward it).
"""
import ctypes
import datetime
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "plan"))
import failures  # noqa: E402
import kinds  # noqa: E402
import lockholder  # noqa: E402
import scope  # noqa: E402

PLAN_DIR = pathlib.Path("D:/NebulaWork/plan")
QUEUE = PLAN_DIR / "landing-queue.tsv"
RUNNER_LOCK = PLAN_DIR / "landing-runner.lock"
FAILURES = PLAN_DIR / "landing-failures.tsv"
LANDING_TREE = pathlib.Path("D:/NebulaWork/MarioGalaxyRecomp/Nebula-landing")
TEMP_BRANCH = "land/tmp"
MAIN_REF = "origin/main"
GIT = next((p for p in ("C:/Program Files/Git/cmd/git.exe",) if os.path.exists(p)), "git")

COLUMNS = ("time", "branch", "agent", "state", "commit", "run folder", "note", "also")
WAITING, RUNNING, LANDED, FAILED, CONFLICT = "waiting", "running", "landed", "failed", "conflict"
SUPERSEDED = "superseded"    # a waiting row of a step that a batch landed afterwards (Queue.close_superseded)
STATES = (WAITING, RUNNING, LANDED, FAILED, CONFLICT, SUPERSEDED)
ENDED = (LANDED, FAILED, CONFLICT, SUPERSEDED)
NOT_JUDGED = "not judged"
EXIT_LANDED, EXIT_FAIL, EXIT_NOT_JUDGED, EXIT_SAME_THREE = 0, 1, 2, 3


def process_alive(pid):
    """Whether a process of this id runs (Windows: OpenProcess and its exit code; elsewhere signal 0)."""
    if os.name != "nt":
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except PermissionError:
            return True
        return True
    kernel = ctypes.windll.kernel32
    handle = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return ctypes.GetLastError() == 5  # access denied: it runs, as another user
    try:
        code = ctypes.c_ulong()
        return bool(kernel.GetExitCodeProcess(handle, ctypes.byref(code))) and code.value == 259  # STILL_ACTIVE
    finally:
        kernel.CloseHandle(handle)


def stamp(clock=time.time):
    return datetime.datetime.fromtimestamp(clock()).isoformat(timespec="seconds")


def cell(text):
    return str(text).replace("\t", " ").replace("\r", " ").replace("\n", " ")


PLANT_PREFIX = "plant/"      # a planted fault (docs/plan/native/TOOL-MEND-PLANTS.md): judged by hand, never landed
PLANT_REFUSAL = "a branch named plant/... is a planted fault and never lands (docs/plan/native/TOOL-MEND-PLANTS.md)"


BATCH_PREFIX = "batch/"      # a branch the step tool made for one step of a batch (`plan.py batch`, mend M-018)
OWN_BASE = "Own-base:"
NEEDS_BRANCH = "Needs-branch:"
STEPS_FILE = "docs/plan/native/steps.tsv"
STATE_SUBJECT = re.compile(r"^Plan: step (\S+) landed$")


def store_key(branch):
    """The name a branch's failures are counted under: a batch branch is its step's (native/<ID>)."""
    return "native/" + branch[len(BATCH_PREFIX):] if branch.startswith(BATCH_PREFIX) else branch


def batch_words(repo, tree, branch, sha):
    """(own base, [needed branches]) as the tip of a batch branch says them; ("", []) for any other branch."""
    base, needs = "", []
    if branch.startswith(BATCH_PREFIX):
        for line in repo.out(tree, "log", "-1", "--format=%B", sha).splitlines():
            if line.startswith(OWN_BASE):
                base = line[len(OWN_BASE):].strip()
            elif line.startswith(NEEDS_BRANCH):
                needs += line[len(NEEDS_BRANCH):].split()
    return base, needs


def needs_first(names, needs):
    """`names` with every branch of `names` that another needs before it; else in the order given."""
    out, seen = [], set()

    def put(name):
        if name not in seen:
            seen.add(name)
            for needed in needs.get(name, []):
                if needed in names:
                    put(needed)
            out.append(name)
    for name in names:
        put(name)
    return out


def replay_state(repo, tree, commit):
    """A batch branch's state commit that did not apply: its one change, the row of its step in steps.tsv, is made on the file as
    it stands and committed with the commit's own message. True when that was done."""
    m = STATE_SUBJECT.match(repo.out(tree, "log", "-1", "--format=%s", commit))
    if not m or repo.out(tree, "show", "--name-only", "--format=", commit).split() != [STEPS_FILE]:
        return False

    def mine(line):
        cells = line.split("\t")
        return len(cells) > 1 and cells[1] == m.group(1)
    theirs = [line for line in repo.out(tree, "show", "%s:%s" % (commit, STEPS_FILE)).splitlines() if mine(line)]
    path = pathlib.Path(tree) / STEPS_FILE
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
    except OSError:
        return False
    at = [i for i, line in enumerate(lines) if mine(line)]
    if len(theirs) != 1 or len(at) != 1:
        return False
    lines[at[0]] = theirs[0]
    path.write_text("".join(line + "\n" for line in lines), encoding="utf-8", newline="\n")
    return repo.ok(tree, "add", STEPS_FILE) and repo.ok(tree, "commit", "--allow-empty", "-C", commit)


def plant_branches(names):
    """The names among `names` that are planted-fault branches."""
    return [n for n in names if str(n).startswith(PLANT_PREFIX)]


def also_names(*texts):
    """The check names of comma-separated texts, each once, in the order given."""
    out = []
    for text in texts:
        for name in str(text or "").split(","):
            name = name.strip()
            if name and name not in out:
                out.append(name)
    return out


def also_text(*texts):
    return ",".join(also_names(*texts))


# `gate.py land --github first` travels in the queue's `also` cell as this word (the queue file keeps its columns): the batch it
# is in is run with the group `github-first`, so the move waits for GitHub's `must` jobs. It names no check.
GITHUB_FIRST = "@github-first"
# `gate.py land --section` travels the same way: the batch it is in is the section's full check (scope.section_plan: the main level's
# whole set); a batch without it is a step's landing (scope.step_plan). It names no check.
SECTION_CHECK = "@section"
# Checks no landing plays though a step asks for them by name (the planner's order of 11-30): speed/anchor is the long run's, every
# night, and a drift there opens a repair that is placed first. The landing's speed bar is measure/step/pc.
NIGHTLY_ONLY = ("speed/anchor",)
# What the runner says of a section's check it left out (no changed file is render or game code): the step tool then does not count
# that check as done (tools/plan/plan.py section_after_pass).
SECTION_LEFT_OUT = "the section's full check: no full picture tour"
WORDS = (GITHUB_FIRST, SECTION_CHECK)


def called_by_runner(pid, lock_path=RUNNER_LOCK, alive=process_alive):
    """Whether `pid` is the holder of the landing runner's lock and runs: the mark `gate.py --main --move` must carry (the runner's
    own call; main moves only through gate.py land). A pid that is not the holder, or no pid, is not the runner."""
    if not pid:
        return False
    holder = FolderLock(lock_path, alive).holder()[1]
    return holder == pid and bool(alive(pid))


# The lock folders ------------------------------------------------------------------------------------------------------


class FolderLock:
    """A lock folder with a holder.txt naming a process (`pid N` anywhere in the line, tools/gate/lockholder.py): a holder whose process
    ended loses it, with one printed line naming its pid."""

    def __init__(self, path, alive=process_alive, pid=None, clock=time.time, sleep=time.sleep, started=lockholder.process_started):
        self.path = pathlib.Path(path)
        self.alive, self.pid, self.clock, self.sleep = alive, os.getpid() if pid is None else pid, clock, sleep
        self.started = started

    def holder(self):
        text = ""
        try:
            text = (self.path / "holder.txt").read_text(encoding="utf-8").strip()
        except OSError:
            pass
        return text, lockholder.parse(text)[0]

    def try_take(self, what=""):
        """True when taken: the folder made (a held lock whose holder has ended is taken over)."""
        for _ in range(3):
            try:
                self.path.parent.mkdir(parents=True, exist_ok=True)
                self.path.mkdir()
            except FileExistsError:
                text, pid = self.holder()
                old = lockholder.gone(text, self.alive, self.started)
                if old is not None and old != self.pid:
                    print("landing: the lock %s was held by pid %d, which has ended: taken over (%s)" % (self.path, old, text), flush=True)
                    shutil.rmtree(self.path, ignore_errors=True)
                    continue
                return False
            who = lockholder.named(self.pid) if self.pid == os.getpid() else "pid %d" % self.pid
            (self.path / "holder.txt").write_text("%s %s %s\n" % (what or "landing", who, stamp(self.clock)), encoding="utf-8")
            return True
        return False

    def take(self, what="", timeout=60.0):
        """Waits up to `timeout` seconds for the lock; False when it was not had."""
        end = self.clock() + timeout
        while not self.try_take(what):
            if self.clock() >= end:
                return False
            self.sleep(0.05)
        return True

    def free(self):
        _, pid = self.holder()
        if pid in (None, self.pid):
            shutil.rmtree(self.path, ignore_errors=True)


# The queue --------------------------------------------------------------------------------------------------------------


class Queue:
    """landing-queue.tsv: one row per branch, changed only under the lock folder beside it (<file>.lock)."""

    def __init__(self, path=QUEUE, alive=process_alive, clock=time.time, sleep=time.sleep):
        self.path = pathlib.Path(path)
        self.lock = FolderLock(str(self.path) + ".lock", alive, clock=clock, sleep=sleep)
        self.clock = clock

    def read(self):
        text = None
        for _ in range(20):
            try:
                text = self.path.read_text(encoding="utf-8")
                break
            except FileNotFoundError:
                return []
            except PermissionError:      # Windows: the file is being replaced
                time.sleep(0.05)
        if text is None:
            raise RuntimeError("the queue %s cannot be read" % self.path)
        rows = []
        for line in text.splitlines()[1:]:
            cells = line.split("\t")
            if len(cells) == len(COLUMNS) - 1:       # a file written before the column `also`
                cells.append("")
            if len(cells) == len(COLUMNS):
                rows.append(dict(zip(COLUMNS, cells)))
        return rows

    def _write(self, rows):
        self.path.parent.mkdir(parents=True, exist_ok=True)
        text = "\t".join(COLUMNS) + "\n" + "".join("\t".join(cell(r.get(c, "")) for c in COLUMNS) + "\n" for r in rows)
        tmp = self.path.with_name(self.path.name + ".tmp%d" % os.getpid())
        tmp.write_text(text, encoding="utf-8", newline="\n")
        for attempt in range(40):
            try:
                os.replace(tmp, self.path)
                return
            except PermissionError:      # Windows: a waiter has the file open for a moment
                if attempt == 39:
                    raise
                time.sleep(0.05)

    def change(self, fn):
        """Runs fn(rows) under the lock; the rows it returns are written. Returns what fn returned second, if it did."""
        if not self.lock.take("landing queue", timeout=60.0):
            raise RuntimeError("the queue's lock %s is held: %s" % (self.lock.path, self.lock.holder()[0]))
        try:
            rows = self.read()
            result = fn(rows)
            if isinstance(result, tuple):
                rows, extra = result
            else:
                rows, extra = result, None
            self._write(rows)
            return extra
        finally:
            self.lock.free()

    def row(self, branch):
        return next((r for r in self.read() if r["branch"] == branch), None)

    def add(self, branches, agent, commit_of, also=""):
        """Puts the branches in the queue as waiting, with the checks the caller asked for besides the changed files' (`also`,
        comma-separated names). A branch already waiting or running stays as it is (its caller attaches to it; a waiting one
        takes the caller's `also` in as well); one that ended, or went back to waiting not judged, starts again."""
        def fn(rows):
            for b in branches:
                new = dict(zip(COLUMNS, (stamp(self.clock), b, agent, WAITING, commit_of(b) or "", "", "", also_text(also))))
                old = next((r for r in rows if r["branch"] == b), None)
                if old is None:
                    rows.append(new)
                elif old["state"] == RUNNING or (old["state"] == WAITING and not old["note"].startswith(NOT_JUDGED)):
                    if old["state"] == WAITING:
                        old["also"] = also_text(old.get("also", ""), also)
                    continue
                else:
                    rows[rows.index(old)] = new
            return rows
        self.change(fn)

    def claim(self, skip=(), retry=False):
        """Every waiting branch not in `skip`, in queue order, now `running`: the rows as they were. A branch that went back to
        waiting after a run that judged nothing is taken only when `retry` is True (gate.py land --queue) or names it (its own
        caller again): a tool fault of one branch does not hold up the landing of another's."""
        def again(branch):
            return retry is True or (not isinstance(retry, bool) and branch in retry)

        def fn(rows):
            taken = [dict(r) for r in rows if r["state"] == WAITING and r["branch"] not in skip
                     and (again(r["branch"]) or not r["note"].startswith(NOT_JUDGED))]
            names = {r["branch"] for r in taken}
            for r in rows:
                if r["branch"] in names:
                    r["state"] = RUNNING
            return rows, taken
        return self.change(fn)

    def finish(self, branch, state, commit=None, run_folder="", note=""):
        def fn(rows):
            for r in rows:
                if r["branch"] == branch:
                    r["state"] = state
                    if commit:
                        r["commit"] = commit
                    r["run folder"], r["note"] = str(run_folder or ""), note
            return rows
        self.change(fn)

    def requeue(self, branches, note, run_folder=""):
        """Back to waiting, with the note (it starts `not judged`) and the run's folder: nothing was decided."""
        def fn(rows):
            for r in rows:
                if r["branch"] in branches and r["state"] == RUNNING:
                    r["state"], r["note"], r["run folder"] = WAITING, NOT_JUDGED + ": " + note, str(run_folder or "")
            return rows
        self.change(fn)

    def close_superseded(self):
        """A batch that landed closes every earlier open row of its step (mend M-028): a row `native/<ID>` that waits and was
        added before the row `batch/<ID>` which is `landed` becomes `superseded`. Returns [(branch, note)] of the rows closed."""
        def fn(rows):
            landed = {store_key(r["branch"]): r for r in rows if r["state"] == LANDED and r["branch"].startswith(BATCH_PREFIX)}
            closed = []
            for r in rows:
                batch = landed.get(r["branch"])
                if batch is None or r["state"] != WAITING or r["time"] >= batch["time"]:
                    continue
                note = "superseded by %s, landed %s" % (batch["branch"], batch["commit"][:9])
                r["state"], r["note"] = SUPERSEDED, note + (" (was waiting: %s)" % r["note"] if r["note"] else "")
                closed.append((r["branch"], r["note"]))
            return rows, closed
        return self.change(fn)

    def recover(self):
        """A `running` row with no runner alive (the runner was stopped) waits again."""
        def fn(rows):
            for r in rows:
                if r["state"] == RUNNING:
                    r["state"], r["note"] = WAITING, ""
            return rows
        self.change(fn)


def ended(row):
    """Whether a caller's branch is done with: landed, failed or conflict, or waiting after a run that judged nothing."""
    return row is not None and (row["state"] in ENDED or (row["state"] == WAITING and row["note"].startswith(NOT_JUDGED)))


# Git ----------------------------------------------------------------------------------------------------------------------


class Repo:
    def __init__(self, git=GIT):
        self.git = git

    def run(self, tree, *args):
        return subprocess.run([self.git, "-C", str(tree), *args], capture_output=True, text=True)

    def out(self, tree, *args):
        r = self.run(tree, *args)
        return r.stdout.strip() if r.returncode == 0 else ""

    def ok(self, tree, *args):
        return self.run(tree, *args).returncode == 0


def resolve_branch(repo, tree, branch):
    """The commit a branch names: the repository's own branch (the work folders share it), else origin's."""
    for ref in ("refs/heads/" + branch, "refs/remotes/origin/" + branch):
        sha = repo.out(tree, "rev-parse", "--verify", "-q", ref + "^{commit}")
        if sha:
            return sha
    return ""


def ensure_tree(repo, source, tree, ref=MAIN_REF):
    """The gate's own work folder: made with `git worktree add` from `source` on first use. None, or why not."""
    tree = pathlib.Path(tree)
    if (tree / ".git").exists():
        return None
    r = repo.run(source, "worktree", "add", "--detach", str(tree), ref)
    return None if r.returncode == 0 else "git worktree add %s: %s" % (tree, (r.stderr or r.stdout).strip()[-300:])


class Prepared:
    """The temporary branch of a batch: `tip`, the branches replayed in order (`order`, each one's last commit in `tips`),
    those taken out (`conflicts` {branch: why}), those already on main (`empty`), and the changed files."""

    def __init__(self):
        self.tip, self.base = "", ""
        self.order, self.tips, self.conflicts, self.empty = [], {}, {}, []


def add_what_merges_hold(repo, tree, branch, base, before, sha):
    """The replay takes a branch's commits one by one and leaves out its merge commits, and with them whatever only a merge
    holds (a conflict's resolution, a change made while merging). The tree of the branch merged onto `before` is what main
    should hold: where the replayed one differs, one commit makes it that. '' when the two agree, or why they cannot be
    compared."""
    r = repo.run(tree, "merge-tree", "--write-tree", "--no-messages", "--name-only", "--merge-base=" + base, before, sha)
    if r.returncode != 0:
        files = r.stdout.split("\n")[1:]
        return "it has merge commits and does not merge on main: %s" % (", ".join(f for f in files if f) or r.stderr.strip()[-200:])
    want = r.stdout.split()[0]
    if want == repo.out(tree, "rev-parse", "HEAD^{tree}"):
        return ""
    made = repo.run(tree, "commit-tree", want, "-p", "HEAD", "-m", "%s: what its merge commits hold" % branch)
    if made.returncode != 0 or not repo.ok(tree, "reset", "--hard", "-q", made.stdout.strip()):
        return "what its merge commits hold could not be committed: %s" % made.stderr.strip()[-200:]
    return ""


def prepare(repo, tree, branches, main_ref=MAIN_REF, temp=TEMP_BRANCH, resolve=None, fetch=True, landed=None):
    """Starts the temporary branch at main and replays each branch's own commits on top, in order. A branch that does not
    apply is undone and left out (the files are named); a branch with no commit of its own is already on main. A branch with
    merge commits lands the tree it has merged (add_what_merges_hold). A batch branch's
    own commits are those after its `Own-base`; one that needs a branch which is not on the temporary branch and for which
    `landed(name)` is not true is left out as held."""
    tree = pathlib.Path(tree)
    out = Prepared()
    resolve = resolve or (lambda b: resolve_branch(repo, tree, b))
    repo.run(tree, "cherry-pick", "--abort")
    repo.run(tree, "reset", "--hard", "-q")
    repo.run(tree, "clean", "-fdq")
    if fetch:
        repo.run(tree, "fetch", "-q", "origin", "main")
    r = repo.run(tree, "checkout", "-q", "-f", "-B", temp, main_ref)
    if r.returncode != 0:
        raise RuntimeError("git checkout %s at %s: %s" % (temp, main_ref, (r.stderr or r.stdout).strip()[-300:]))
    out.base = repo.out(tree, "rev-parse", "HEAD")
    shas = {b: resolve(b) for b in branches}
    words = {b: batch_words(repo, tree, b, shas[b]) if shas[b] else ("", []) for b in branches}
    for b in needs_first(list(branches), {b: w[1] for b, w in words.items()}):
        sha = shas[b]
        if not sha:
            out.conflicts[b] = "the branch %s is not in the repository" % b
            continue
        own, needs = words[b]
        missing = [n for n in needs if n not in out.order and n not in out.empty and not (landed and landed(n))]
        if missing:
            out.conflicts[b] = "held: it needs %s, which did not land" % ", ".join(missing)
            continue
        base = own or repo.out(tree, "merge-base", main_ref, sha)
        commits = repo.out(tree, "rev-list", "--reverse", "--no-merges", "%s..%s" % (base, sha)).split() if base else []
        if not base:
            out.conflicts[b] = "the branch has no merge base with %s" % main_ref
            continue
        merges = repo.out(tree, "rev-list", "--merges", "%s..%s" % (base, sha)).split()
        if not commits and not merges:
            out.empty.append(b)
            continue
        before = repo.out(tree, "rev-parse", "HEAD")
        bad = ""
        for c in commits:
            r = repo.run(tree, "cherry-pick", "--allow-empty", "--keep-redundant-commits", c)
            if (r.returncode != 0 and b.startswith(BATCH_PREFIX)
                    and repo.out(tree, "diff", "--name-only", "--diff-filter=U").split() == [STEPS_FILE]):
                repo.run(tree, "cherry-pick", "--abort")
                if replay_state(repo, tree, c):
                    continue
            if r.returncode != 0:
                files = repo.out(tree, "diff", "--name-only", "--diff-filter=U").split()
                bad = "does not apply on %s: %s" % (main_ref, ", ".join(files) if files else (r.stderr or r.stdout).strip()[-200:])
                repo.run(tree, "cherry-pick", "--abort")
                repo.run(tree, "reset", "--hard", "-q", before)
                break
        if merges and not bad:
            bad = add_what_merges_hold(repo, tree, b, base, before, sha)
            if bad:
                repo.run(tree, "reset", "--hard", "-q", before)
        if bad:
            out.conflicts[b] = bad
            continue
        if not commits and repo.out(tree, "rev-parse", "HEAD") == before:
            out.empty.append(b)
            continue
        out.order.append(b)
        out.tips[b] = repo.out(tree, "rev-parse", "HEAD")
    out.tip = repo.out(tree, "rev-parse", "HEAD")
    return out


# What a run says ------------------------------------------------------------------------------------------------------------


class Result:
    """One run of the checks on a tip. `verdict`: pass, fail or not-judged. `lines`: its KIND lines. `failures`:
    [(check, kind, first error line)] of what did not pass. `moved`: the commit main moved to ('' when it did not).
    `why_kind`: when a pass did not move main, `main-moved` (main moved during the run: nothing was judged) or `github` (a
    red job of GitHub: the batch fails)."""

    def __init__(self, verdict, lines=(), failures_=(), run_folder="", moved="", why="", why_kind="", long_log=""):
        self.verdict, self.lines, self.failures = verdict, list(lines), list(failures_)
        self.run_folder, self.moved, self.why, self.why_kind = str(run_folder or ""), moved, why, why_kind
        self.long_log = long_log      # the log of the long run this move started ('' when none started)


RETRIED_MARK = "(after the one automatic retry)"     # in a queue row's note: the machine refused this branch twice running


ADVISORY_END = "advisory, blocks nothing"


def not_failure(message):
    """Whether a KIND line's message says its result does not count: a note (known, report only, the owed tablet, a first
    play that judged nothing), or the line of a
    GitHub job that is advisory and ended red twice (tools/gate/github_rule.py)."""
    if message.endswith(ADVISORY_END):
        return True
    return message.endswith("]") and any(message.rpartition(" [")[2].startswith(n) for n in (
        "known (", "report only", "owed", kinds.PLAYED_AGAIN, kinds.SLOW_ONCE))


def failures_of_lines(lines):
    """[(check, kind, message)] of the KIND lines that count as a failure of their kind: kind fail, worse, flake, tool, env or main, not
    the ones a note marks as not counting (known, report only, owed)."""
    out = []
    for line in lines:
        parsed = kinds.parse_kind_line(line)
        if parsed is None:
            continue
        kind, check, test, message = parsed
        if kind not in kinds.FAILS + kinds.NOT_JUDGED:
            continue
        if not_failure(message):
            continue
        out.append((check, kind, message.partition(" [")[0] if message.endswith("]") else message))
    return out


def machine_refusal(result):
    """[(check, kind, message)] of the lines of a run that the gate attributes to the machine and not to the tree: nothing was
    judged (not-judged, main not moved), at least one KIND line counts and every one of them is `env`, and so is every failure
    the result names. [] for every other run: a fail or a worse is the tree's, a tool fault is neither, and a run with no line
    cannot be attributed."""
    if result.verdict != "not-judged" or result.moved:
        return []
    found = failures_of_lines(result.lines)
    if not found or any(kind != "env" for _, kind, _ in found) or any(str(kind).lower() != "env" for _, kind, _ in result.failures):
        return []
    return found


class Outcome:
    def __init__(self, kind, included=(), result=None):
        self.kind, self.included, self.result = kind, list(included), result


# The landing --------------------------------------------------------------------------------------------------------------------


class Landing:
    """The runner and the callers. `checker.run(tree, tip, names, groups_text)` runs the checks on the tip and, on a pass,
    moves main (gate.py's GateChecker; the self-tests' fake): a Result. `faults(agent, step, kind, check, test, message,
    run_folder)` records a tool or machine fault at once."""

    had_retry = frozenset()    # branches whose one automatic retry (the machine's refusal) is used

    def __init__(self, queue, checker, repo=None, source=None, tree=LANDING_TREE, store=None, runner=None, faults=None,
                 say=print, sleep=time.sleep, clock=time.time, alive=process_alive, poll=5.0, main_ref=MAIN_REF, table=None,
                 precheck=None):
        self.queue, self.checker = queue, checker
        self.precheck = precheck      # precheck(tree, tip, plan, names): None, or the Result that fails the tip before the checker runs
        self.repo = repo or Repo()
        self.source = source
        self.tree = pathlib.Path(tree)
        self.store = store or failures.Store(FAILURES)
        self.runner = runner or FolderLock(RUNNER_LOCK, alive)
        self.faults, self.say, self.sleep, self.clock, self.poll = faults, say, sleep, clock, poll
        self.main_ref, self.table = main_ref, table
        self.runs = 0
        self.last = {}        # branch -> its Result of this process (the run that decided it)

    # --- the caller ---------------------------------------------------------------------------------------------------

    def commit_of(self, branch):
        return resolve_branch(self.repo, self.tree if (self.tree / ".git").exists() else self.source, branch)[:9]

    def land(self, branches, agent="1", wait_minutes=600.0, also=""):
        """Queues the branches and sees them to an end: the runner when none is alive, else a waiter. Returns the exit code
        and prints the caller's lines. `also`: checks (comma-separated names) this landing runs besides the changed files'."""
        planted = plant_branches(branches)
        if planted:
            self.say("gate.py: refused: %s: %s" % (", ".join(planted), PLANT_REFUSAL))
            self.say(kinds.verdict_line("not-judged"))
            return EXIT_NOT_JUDGED
        self.queue.add(branches, agent, self.commit_of, also)
        deadline = self.clock() + 60.0 * wait_minutes
        ran_here, again = False, set()
        while True:
            rows = {b: self.queue.row(b) for b in branches}
            if all(ended(r) for r in rows.values()) and not again:
                left = sorted(b for b, r in rows.items() if r is not None and r["state"] == WAITING and r["note"].startswith(NOT_JUDGED))
                if not left or ran_here:
                    break
                # Another caller's runner took them into its run and judged nothing: this caller has had no run of its own. It runs
                # them once itself (claim's `retry` names them), and ends with what that run says.
                again = set(left)
                self.say("gate.py: another caller's runner left %s not judged (%s): this caller runs %s once itself" % (
                    ", ".join(left), rows[left[0]]["note"], "it" if len(left) == 1 else "them"))
            if self.runner.try_take("landing runner"):
                try:
                    self.queue.recover()
                    ran_here = True
                    self.run_queue(retry=again or False)
                    again = set()
                finally:
                    self.runner.free()
                continue
            if self.clock() >= deadline:
                self.say("gate.py: the queue's runner (%s) has not reached %s in %g minutes" % (
                    self.runner.holder()[0], ", ".join(sorted(again) or [b for b, r in rows.items() if not ended(r)]), wait_minutes))
                return self.report(branches, give_up=True)
            if not getattr(self, "_said", False):
                self.say("gate.py: a queue runner is alive (%s); waiting for %s" % (self.runner.holder()[0], ", ".join(branches)))
                self._said = True
            self.sleep(self.poll)
        return self.report(branches)

    def run_only_queue(self):
        """`land --queue`: run what waits and take nothing new. The exit code is the worst of the branches it ran."""
        if not self.runner.try_take("landing runner"):
            # Nothing was judged here: the word and the code are those of a run that judged nothing, never a pass (D-48).
            self.say("gate.py: a queue runner is alive (%s): it runs what waits" % self.runner.holder()[0])
            self.say(kinds.verdict_line("not-judged"))
            return EXIT_NOT_JUDGED
        self.ran = []
        try:
            self.queue.recover()
            self.close_superseded()
            self.run_queue(retry=True)
        finally:
            self.runner.free()
        if not self.ran:
            self.say("gate.py: nothing waits in the queue")
            self.say(kinds.verdict_line("pass"))
            return EXIT_LANDED
        return self.report(self.ran)

    # --- the report ---------------------------------------------------------------------------------------------------

    def exit_of(self, rows):
        code = EXIT_LANDED
        for r in rows:
            if r is None:
                code = max(code, EXIT_NOT_JUDGED, key=_rank)
            elif r["state"] == FAILED:
                again = self.store.count(store_key(r["branch"])) >= failures.STOP_AFTER
                code = max(code, EXIT_SAME_THREE if again else EXIT_FAIL, key=_rank)
            elif r["state"] != LANDED:
                code = max(code, EXIT_NOT_JUDGED, key=_rank)
        return code

    def run_lines(self, row):
        """The KIND lines of the run that decided a branch (its verdict.json)."""
        folder = row["run folder"] if row else ""
        if folder:
            try:
                return list(json.loads((pathlib.Path(folder) / "verdict.json").read_text(encoding="utf-8")).get("lines", []))
            except (OSError, ValueError):
                pass
        return []

    def report(self, branches, give_up=False):
        """Prints the caller's lines (a status line for each branch, then the KIND lines of the runs that decided them, then
        VERDICT) and returns the exit code."""
        rows = [self.queue.row(b) for b in branches]
        code = self.exit_of(rows)
        status, kind_lines, seen, tool_env = [], [], set(), False
        for b, r in zip(branches, rows):
            if r is None:
                status.append("LAND %s unknown (it is not in the queue)" % b)
                continue
            detail = {LANDED: "main now has it as %s" % ((r["commit"] or "?")[:9]),
                      FAILED: r["note"], CONFLICT: r["note"], SUPERSEDED: r["note"],
                      WAITING: r["note"] or "still waiting", RUNNING: "still running"}[r["state"]]
            status.append("LAND %s %s %s" % (b, r["state"], detail))
            for line in self.run_lines(r):
                if line not in seen:
                    seen.add(line)
                    kind_lines.append(line)
            if r["state"] == WAITING and r["note"].startswith(NOT_JUDGED) and any(
                    k in ("tool", "env") for _, k, _ in failures_of_lines(self.run_lines(r))):
                tool_env = True
        for line in status:
            self.say(line)
        for b in branches:
            result = self.last.get(b)
            if result is not None and result.long_log:
                self.say("gate.py: a long run started after this move: its log is %s. It plays its parts one piece at a time (none longer "
                         "than 7 minutes) and gives way to every landing: a piece does not start while a branch waits or runs in the "
                         "queue." % result.long_log)
                break
        if code == EXIT_SAME_THREE:
            self.say(failures.STOP_TEXT)
        elif code == EXIT_NOT_JUDGED and tool_env:
            kinds_seen = {k for _, k, _ in failures_of_lines(kind_lines)}
            self.say(failures.TOOL_TEXT if "tool" in kinds_seen else failures.ENV_TEXT)
            self.say("The fault is in tool-faults.tsv. Say what it stopped you from doing: plan.py toolfault --last --could-not \"<one sentence>\"")
        elif code == EXIT_NOT_JUDGED and not give_up:
            self.say("Not judged: nothing here says the change is wrong. Fix what the line above says, then give the same landing command again.")
        for line in kind_lines:
            self.say(line)
        self.say(kinds.verdict_line({EXIT_LANDED: "pass", EXIT_FAIL: "fail", EXIT_SAME_THREE: "fail"}.get(code, "not-judged")))
        return code

    # --- the runner ---------------------------------------------------------------------------------------------------

    def run_queue(self, retry=False):
        skip = set()
        while True:
            rows = self.queue.claim(skip, retry)
            if not rows:
                return
            names = [r["branch"] for r in rows]
            self.had_retry = self.had_retry | {r["branch"] for r in rows if RETRIED_MARK in r["note"]}
            if hasattr(self, "ran"):
                self.ran += [n for n in names if n not in self.ran]
            agents = {r["branch"]: r["agent"] for r in rows}
            self.agents = getattr(self, "agents", {})
            self.agents.update(agents)
            self.alsos = getattr(self, "alsos", {})
            self.alsos.update({r["branch"]: r.get("also", "") for r in rows})
            for group in self.groups(names):
                try:
                    stop = self.batch(group)
                except Exception as error:  # noqa: BLE001 - a runner that breaks has judged nothing: the branches wait again
                    self.queue.requeue(set(group), "the runner broke: %s: %s" % (type(error).__name__, error))
                    stop = True
                self.close_superseded()      # a batch that landed leaves no earlier row of its steps waiting
                if stop:
                    skip.update(group)

    def groups(self, names):
        """The branches claimed, as the runs they make: those with no stored failure together, first; then each branch that was
        refused and has not landed since, alone (it never takes another down with it, and never holds up what is ready). A
        branch that needs one of the refused ones follows it by itself and is held when that one does not land."""
        if len(names) < 2:
            return [names]
        refused = [n for n in names if self.store.count(store_key(n)) > 0]
        if not refused:
            return [names]
        fresh = [n for n in names if n not in refused]
        tree = self.tree if (self.tree / ".git").exists() else self.source
        needs = {}
        for n in fresh:
            sha = resolve_branch(self.repo, tree, n) if tree is not None else ""
            needs[n] = batch_words(self.repo, tree, n, sha)[1] if sha else []
        held = set(refused)
        for n in needs_first(fresh, needs):
            if set(needs[n]) & held:
                held.add(n)
        together = [n for n in fresh if n not in held]
        alone = [[n] for n in names if n in held]
        self.say("gate.py: %s refused before and not landed since: run alone%s" % (
            ", ".join(refused), (", after %s" % ", ".join(together)) if together else ""))
        return ([together] if together else []) + alone

    def close_superseded(self):
        for branch, note in self.queue.close_superseded():
            self.say("gate.py: %s: %s" % (branch, note))

    def attempt(self, names):
        """One run on a temporary branch of `names`: conflicts and branches already on main are finished here. An Outcome:
        kind `pass` (main moved, the included are landed), `fail`, `nj` (nothing judged: the included wait again) or
        `none` (nothing left to run)."""
        tree = self.tree
        why = ensure_tree(self.repo, self.source, tree, self.main_ref) if self.source is not None else None
        if why:
            self.queue.requeue(set(names), why)
            return Outcome("nj", names, Result("not-judged", [], [("landing/tree", "tool", why)]))
        prep = prepare(self.repo, tree, names, self.main_ref,
                       landed=lambda b: (self.queue.row(b) or {}).get("state") == LANDED)
        for b, why in prep.conflicts.items():
            self.queue.finish(b, CONFLICT, note=why)
            self.say("gate.py: %s: %s" % (b, why))
        for b in prep.empty:
            self.queue.finish(b, LANDED, note="no commit of its own: main holds it already")
            self.store.clear(store_key(b))
            asked = [n for n in also_names(getattr(self, "alsos", {}).get(b, "")) if n not in WORDS]
            if asked:
                # Nothing was run for this branch (main holds it already), so what it asked for by --also was not run either.
                self.say("gate.py: %s: main holds it already, so no check ran: the checks asked for with --also were NOT run: %s. Put a "
                         "commit of its own on the branch (a documents-only change is enough) to run them." % (b, ", ".join(asked)))
        if not prep.order:
            return Outcome("none")
        paths, why = scope.changed_paths(self.repo.git, tree, self.main_ref, prep.tip)
        if why:
            plan = scope.Plan([], True, [], {})
        else:
            plan = scope.plan_for(paths, self.table or self.tip_table(tree))
        self.runs += 1
        also_all = also_names(*[getattr(self, "alsos", {}).get(b, "") for b in prep.order])
        first = GITHUB_FIRST in also_all
        section = SECTION_CHECK in also_all
        asked, left = scope.also_for(plan, [n for n in also_all if n not in WORDS and n not in NIGHTLY_ONLY])
        also = ",".join(asked)
        nightly = [n for n in also_all if n in NIGHTLY_ONLY]
        if nightly:
            self.say("gate.py: %s left out: no landing plays it; the long run does, every night, and a drift there opens a repair that "
                     "is placed first (the planner's order of 11-30)" % ", ".join(nightly))
        if left:
            self.say("gate.py: %s left out: no changed file is Android, render or pacing code (the owner's order of 11-29)" % ", ".join(left))
        if section and not scope.holds(plan, scope.GAME_CODE):
            self.say("gate.py: %s, debug layers or speed measure, since no changed file is render or game code (the owner's order of "
                     "11-29)" % SECTION_LEFT_OUT)
        plan = scope.section_plan(plan) if section else scope.step_plan(plan)
        if first:
            plan = scope.with_group(plan, scope.GITHUB_FIRST)
        self.say("gate.py: run %d on %s: %s%s (%s)" % (self.runs, ", ".join(prep.order), plan.text(),
                                                      " and, asked for by name: %s" % also if also else "", prep.tip[:9]) +
                 ("; GitHub first (asked for)" if first else ""))
        def once():
            found = self.precheck(tree, prep.tip, plan, list(prep.order)) if self.precheck else None     # the Icarus lane (mend M-024)
            if found is None:
                found = self.checker.run(tree, prep.tip, list(prep.order), plan.text(), **({"also": also} if also else {}))
            return found

        result = once()
        refused_by_machine = machine_refusal(result)
        if refused_by_machine and not self.had_retry & set(prep.order):
            if self.identical(tree, prep.tip):
                self.record_faults(prep.order, result)
                self.had_retry = self.had_retry | set(prep.order)
                self.runs += 1
                self.say("gate.py: the machine refused this run, not the tree (%s: %s): run %d is the one automatic retry on the "
                         "identical tree %s; the passes of that tree are kept as the identical-tree rule allows. A second refusal "
                         "stands." % (refused_by_machine[0][0], refused_by_machine[0][2], self.runs, prep.tip[:9]))
                result = once()
            else:
                self.say("gate.py: the machine refused this run, and the landing tree no longer holds %s as it was: no automatic "
                         "retry" % prep.tip[:9])
        for b in prep.order:
            self.last[b] = result
        if result.verdict == "not-judged" or (result.verdict == "pass" and not result.moved and result.why_kind not in ("github", "hook")):
            note = result.why or "; ".join("%s %s: %s" % (k, c, m) for c, k, m in result.failures[:2]) or "a tool or the machine"
            if self.had_retry & set(prep.order) and machine_refusal(result):
                note = "%s %s" % (RETRIED_MARK, note)
            self.queue.requeue(set(prep.order), note, result.run_folder)
            self.record_faults(prep.order, result)
            return Outcome("nj", prep.order, result)
        if result.verdict == "pass" and result.moved:
            for b in prep.order:
                self.queue.finish(b, LANDED, prep.tips[b], result.run_folder, "main moved to %s" % result.moved[:9])
                self.store.clear(store_key(b))
            return Outcome("pass", prep.order, result)
        if result.verdict == "pass":      # a red job of GitHub, or a repository rule at the push: the batch's checks passed, its landing did not
            result.failures = [("pre-push" if result.why_kind == "hook" else "github", "fail", result.why)]
        return Outcome("fail", prep.order, result)

    def identical(self, tree, tip):
        """Whether the landing tree still holds the commit `tip` as it was: it is its HEAD, and no tracked file differs."""
        return self.repo.out(tree, "rev-parse", "HEAD") == tip and self.repo.ok(tree, "diff", "--quiet", "HEAD")

    def tip_table(self, tree):
        """The scope table of the tree at the tip (a batch that changes the table is run by its own rows), else the tool's."""
        path = pathlib.Path(tree) / "tools" / "gate" / "scope.tsv"
        try:
            return scope.read_table(path if path.is_file() else scope.TABLE)
        except scope.ScopeError:
            return scope.read_table()

    def record_faults(self, names, result):
        if self.faults is None:
            return
        agent = getattr(self, "agents", {}).get(names[0], "1")
        first = store_key(names[0]) if names else ""
        step = first[len("native/"):] if first.startswith("native/") else ""
        for line in result.lines:
            parsed = kinds.parse_kind_line(line)
            if parsed and parsed[0] in ("tool", "env") and not not_failure(parsed[3]):
                kind, check, test, message = parsed
                self.faults(agent, step, kind.upper(), check, test if test != "-" else "", message.partition(" [")[0], result.run_folder)

    def fail(self, branch, result):
        """A branch named as at fault: its row, and its signature in the store of the same failure three times."""
        # A `worse` result (the speed measure) counts as a fail; its signature is the check and the worse figures' names, never
        # their values (kinds.worse_names), so the same figures worse three times are the same failure three times.
        found = [(c, m) for c, k, m in (result.failures or failures_of_lines(result.lines)) if str(k).lower() in kinds.FAILS]
        counted = [(c, "FAIL", kinds.worse_names(m) if m.startswith("worse: ") else m) for c, m in found]
        first = counted[0] if counted else ("landing", "FAIL", result.why or "the checks failed")
        note = "%s: %s" % ((found[0][0], found[0][1]) if found else (first[0], first[2]))
        self.queue.finish(branch, FAILED, run_folder=result.run_folder, note=note)
        outcome = self.store.record(store_key(branch), counted or [first])
        self.say("gate.py: %s failed: %s%s" % (branch, note, (" (the same failure %d times in a row)" % outcome.count) if outcome.counted else ""))
        self.last[branch] = result

    def batch(self, names):
        """Lands what can land of `names`, names what fails. True when the run judged nothing (a tool or machine fault): the
        runner then stops, and the branches that were not decided wait again."""
        try:
            first = self.attempt(names)
            if first.kind in ("pass", "none"):
                return False
            if first.kind == "nj":
                return True
            if len(first.included) == 1:
                self.fail(first.included[0], first.result)
                return False
            S, U, res = list(first.included), [], first.result
            while S or U:
                if not S:
                    o = self.attempt(U)
                    if o.kind == "nj":
                        return True
                    if o.kind in ("pass", "none"):
                        U = []
                    else:
                        S, U, res = list(o.included), [], o.result
                    continue
                if len(S) == 1:
                    self.fail(S[0], res)
                    S = []
                    continue
                half = len(S) // 2
                head, rest = S[:half], S[half:]
                o = self.attempt(head)
                if o.kind == "nj":
                    return True
                if o.kind in ("pass", "none"):
                    S = rest
                else:
                    S, U, res = list(o.included), rest + U, o.result
            return False
        finally:
            # A branch no run decided waits again (a tool fault ended the batch).
            for b in names:
                row = self.queue.row(b)
                if row and row["state"] == RUNNING:
                    self.queue.requeue({b}, "its batch ended before it was run")


def _rank(code):
    """The exit codes in the order of how much they say: 3 (stop), 1 (fail), 2 (not judged), 0 (landed)."""
    return {EXIT_SAME_THREE: 3, EXIT_FAIL: 2, EXIT_NOT_JUDGED: 1, EXIT_LANDED: 0}[code]
