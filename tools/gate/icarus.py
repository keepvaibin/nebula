"""icarus.py: the Icarus lane (mend M-024): a batch's tree is proved on the second PC, beside the main gate (mend M-032).

    python -X utf8 -I tools/gate/icarus.py check REF [--steps all|self]     prove one commit's tree by hand (it lands nothing)

The main gate of a landing (gate.py --main --move --icarus HOST, as `gate.py land`'s runner starts it) calls Lane.precheck on its
commit in a thread beside its own checks (gate.IcarusBeside); main moves only when both have passed. On
Icarus, for that exact commit: the Windows build, the Windows unit tests (the engine's and the game's), harness/self, and in WSL
the Linux build and unit tests plain, under address,undefined and under thread, and then, with nothing beside it, those three sets'
processor-time test (linux/timing, mend M-037) (tools/gate/icarus_remote.py, icarus_linux.sh). A
plan with no build but with the tools' self-tests runs harness/self alone; a plan with neither runs nothing there.

What a run there says:
  a step failed        the batch fails with `KIND fail icarus/<step>`, the logs' folder named; main does not move;
  every step passed    the proof is filed under the tree's hash;
  anything else        (Icarus away, busy, the lock held, a step the machine could not run, no end within the limit, a fault of this
                       lane) one line says it and the landing is judged by the main gate alone. The lane never blocks it.

harness/self goes with a build only where the landing takes it (a full plan, or the group `tools`) or the files changed are not known
(mend M-043, the owner's order of 11-29 and 11-30: maximum landing speed without losing accuracy). Any other landing with a build does not
wait for the whole set: of its self-tests, those that read a changed file outside tools/ (SELF_SEES) run there, each as a step
`seen/<script>`; no file of the table changed: none. Such a step is never a proof of harness/self.

A main gate that did not pass stops the run there. harness/self is the one check a main gate takes from Icarus (mend M-033, the
owner's order of 11-29): where a verdict of the identical tree (git's tree hash, clean) is filed, a pass there is the check's pass
(its row reads `proved on Icarus: ...`) and a fail there is the check's fail. When none is ready, the gate waits for the lane beside
it, and asks Icarus for harness/self alone when that gave none (Lane.self_verdict: a busy Icarus is waited for up to BUSY_MINUTES).
This PC runs the check only when Icarus gives no verdict (away, busy for too long, a machine or flaky result there), and never beside
a pace measure (gate.harness_self). Every other check runs on this PC.

The lane holds D:/NebulaWork/plan/icarus.lock (a folder with holder.txt), beside the gate's lock. It never takes gate.lock or
tablet.lock, and plays no picture, tablet or pacing check. NEBULA_ICARUS=off switches it off.

A writer's build (tools/gate/icarus_writer.py, mend M-036) takes the same lock. The lane goes first: it leaves its mark
(wanted_path), the writer stops its run there and frees the lock; a writer's run that nobody holds the lock for is ended there.
"""
import argparse
import base64
import datetime
import json
import os
import pathlib
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import landing  # noqa: E402
import lockholder  # noqa: E402
import scope  # noqa: E402

HOST = "icarus"
ROOT = pathlib.Path("D:/NebulaWork/build/icarus")       # runs/<time>-<commit>: the logs; proofs/<tree>.json
PROOFS = ROOT / "proofs"
LOCK = landing.PLAN_DIR / "icarus.lock"

WINDOWS_STEPS = ("build/windows", "unit/windows", "unit/game")
LINUX_STEPS = ("linux/plain", "linux/asan", "linux/thread")
TIMING_STEP = "linux/timing"                    # the Linux sets' processor-time test, run there with nothing beside it (mend M-037)
SELF_STEP = "harness/self"
ALL_STEPS = WINDOWS_STEPS + LINUX_STEPS + (TIMING_STEP, SELF_STEP)
LEAVES_OUT = (SELF_STEP,)       # the checks of the main gate a proof of the identical tree stands for. Nothing else.
PASS, FAIL = "pass", "fail"

# What harness/self's self-tests read outside tools/, found by tracing the whole set's file reads and by reading the tests (mend M-043):
# (a path pattern as scope.tsv has them, the scripts that judge such a file). A new self-test that reads a file outside tools/ adds its
# line here. Not listed, on purpose: the plan's tables a step's landing writes (ledger.tsv, steps.tsv, decisions.tsv and the strictness
# log, which the step tool and the gate read at every landing), the files the code checks read (the gate's repo/code reads them in
# every landing) and a file a test only copies.
SEEN_STEP = "seen/"
SELF_SEES = (
    ("native/**", ("clock_domains_test", "plan_refs_test")),
    ("runtime/**", ("clock_domains_test", "plan_refs_test")),
    ("platform/**", ("clock_domains_test", "plan_refs_test")),
    ("crates/**", ("plan_refs_test",)),
    ("tests/**", ("plan_refs_test",)),
    ("native/CMakeLists.txt", ("cmake_copy_guard_test", "pgo_test")),
    ("native/include/**", ("events_page_test", "harness_sdk_macros_test", "harness_wait_test")),
    ("native/petari/include/Game/**", ("events_page_test",)),
    ("native/petari/src/**", ("events_page_test",)),
    ("native/host/host_main.cpp", ("plan_cards_test", "replays_software_test")),
    ("docs/modding/reference/events.md", ("events_page_test",)),
    ("docs/using-nebula/command-line-arguments.md", ("replays_software_test",)),
    ("runtime/include/**", ("harness_wait_test",)),
    ("runtime/include/galaxy/launch_args.h", ("plan_cards_test", "replays_software_test")),
    ("runtime/include/galaxy/render/rt/rt_nrd_abi.h", ("pinned_tools_test",)),
    ("runtime/include/galaxy/store_version.inc", ("gate_data_test", "harness_kind_test", "harness_store_test")),
    ("runtime/src/**", ("rules_doc_test",)),
    ("runtime/src/render/**", ("replays_software_test",)),
    ("runtime/src/render/temporal_upscaler.cpp", ("fsr3_build_test",)),
    ("runtime/src/render/vk/temporal_upscaler_vk.cpp", ("fsr3_build_test",)),
    ("platform/linux/**", ("fsr3_build_test", "mod_support_package_test")),
    ("platform/apple/**", ("mod_support_package_test",)),
    ("platform/android/app/src/main/AndroidManifest.xml", ("mod_support_package_test",)),
    ("platform/android/build_apk.ps1", ("rules_doc_test", "scope_test")),
    ("platform/sdl/CMakeLists.txt", ("scope_test",)),
    ("installer/**", ("linux_install_test", "linux_launch_test", "mod_support_package_test", "sign_release_test")),
    (".github/**", ("ci_unit_parts_test", "preflight_test", "fsr3_build_test", "nasm_build_test",
                    "gate_candidate_test", "gate_github_test", "github_after_test", "github_first_test",
                    "github_rule_test", "pinned_downloads_test", "pinned_tools_test", "release_finish_test", "release_graph_test",
                    "release_guard_test", "release_workflow_test", "strictness_test")),
    ("cmake/unit_tests.cmake", ("icarus_test",)),
    ("tests/android/suite.json", ("long_pieces_test",)),
    ("tests/engine/suite.json", ("plan_commands_test", "strictness_test")),
    ("tests/measure/**", ("measure_test", "pair_test")),
    ("tests/mods/**", ("harness_mod_tests_parallel_test",)),
    ("tests/pace/**", ("frametimeline_test", "gate_line_test", "pace_test")),
    ("tests/replays/rate-stops.txt", ("replays_rates_test",)),
    ("docs/plan/.gitattributes", ("plan_batch_test",)),
    ("docs/plan/04-GATE-AND-MAIN.md", ("rules_doc_test", "small_faults_test")),
    ("docs/plan/native/step-checks.tsv", ("plan_cards_test", "plan_names_test", "plan_rerun_test", "plan_test", "replays_rates_test")),
    ("docs/plan/native/**.md", ("plan_cards_test", "plan_refs_test", "plan_rerun_test", "plan_test")),
)


def seen_steps(paths):
    """The steps `seen/<script>` for the changed files: every script of a row of SELF_SEES one of them matches."""
    found = set()
    for pattern, scripts in SELF_SEES:
        if any(scope.path_matches(path, pattern) for path in paths):
            found.update(scripts)
    return tuple(SEEN_STEP + name for name in sorted(found))

SSH = "C:/Windows/System32/OpenSSH/ssh.exe"
SCP = "C:/Windows/System32/OpenSSH/scp.exe"
SSH_OPTIONS = ("-o", "BatchMode=yes", "-o", "ConnectTimeout=10", "-o", "ServerAliveInterval=15", "-o", "ServerAliveCountMax=4")
MIRROR = "C:/NebulaWork/mirror/nebula.git"
MIRROR_RECEIVE = "C:/NebulaWork/mirror/receive-pack.cmd"
MIRROR_REF = "refs/heads/from-pc/icarus"         # the lane's own ref: never a branch of the repository's name
REMOTE_TREE = "C:/NebulaWork/MarioGalaxyRecomp/Nebula"
REMOTE_ICARUS = "C:/NebulaWork/icarus"
SESSION_RUN = REMOTE_ICARUS + "/session-run.ps1"     # starts a script in the signed-in session (made when Icarus was set up)
TASK = "NebulaLane"
OTHER_TASKS = ("NebulaRun",)                      # a run started there by hand: Icarus is busy
LIMIT_MINUTES = 45.0                             # a cold build of everything took 30 minutes there (11-29)
POLL_SECONDS = 60
BUSY_MINUTES = 30.0                              # how long a main gate that needs harness/self's verdict waits for a busy Icarus
NONE = "none"                                    # self_verdict: Icarus gave no verdict
WRITER_MARK = "icarus writer"                    # how a writer's holder line in icarus.lock begins
WRITER_TASK = "NebulaWriter"                     # a writer's task there
WRITER_STOP = REMOTE_ICARUS + "/writer.stop"     # a writer's run there ends when this file appears
YIELD_SECONDS = 300.0                            # the longest the lane waits for a writer to stop and free the lock
YIELD_POLL = 2.0


class NotJudged(Exception):
    """The run there says nothing of the change: Icarus is away or busy, or the machine or this lane failed."""


class Busy(NotJudged):
    """Icarus is there and runs something else (the lock, or a task there): it is free again later. A writer waits for it."""


def wanted_path(lock):
    """The file beside the lock by which the lane asks a writer for it: `... pid N since S ...`."""
    return pathlib.Path(str(lock) + ".wanted")


def release(lock, sleep=time.sleep):
    """Frees a lock this process took, again until it is gone: Windows does not remove a file the other side is reading just then."""
    for _ in range(50):
        text, pid = lock.holder()
        if pid == lock.pid:
            lock.free()
        elif text or not lock.path.exists():
            return
        else:
            sleep(0.2)                  # no holder line: another's folder just made (its line follows), or ours half removed
            if not lock.holder()[0]:
                try:
                    lock.path.rmdir()
                except OSError:
                    pass
            continue
        sleep(0.02)


def end_writer_script():
    """PowerShell for Icarus: a writer's task that runs there is asked to end (its stop file), waited for, and stopped; one line
    `writer still runs` when it will not."""
    return "\n".join((
        "if ((Get-ScheduledTask -TaskName %(task)s -ErrorAction SilentlyContinue).State -eq 'Running') {",
        "  Set-Content -LiteralPath '%(stop)s' -Value 'stop'",
        "  foreach ($i in 1..60) { if ((Get-ScheduledTask -TaskName %(task)s).State -ne 'Running') { break }; Start-Sleep 2 }",
        "  if ((Get-ScheduledTask -TaskName %(task)s).State -eq 'Running') {",
        "    Stop-ScheduledTask -TaskName %(task)s; Start-Sleep 5; 'writer still runs'",
        "  } else { 'writer ended' }",
        "}")) % {"task": WRITER_TASK, "stop": WRITER_STOP}


def host_of(args):
    """The lane's host for a `gate.py land`, "" for no lane: --icarus when given, else NEBULA_ICARUS, else HOST for the machine's own
    queue outside a self-test. `off` is no lane."""
    given = getattr(args, "icarus", None)
    if given is None:
        given = os.environ.get("NEBULA_ICARUS")
    if given is None:
        if os.environ.get("NEBULA_SELF_TEST") == "1" or str(args.queue_file) != str(landing.QUEUE):
            return ""
        given = HOST
    return "" if given == "off" else given


# The proofs -------------------------------------------------------------------------------------------------------------


def load_proof(folder, tree):
    """The proof filed for `tree` in `folder`: a run that ended, of that very tree. None for anything else."""
    path = pathlib.Path(folder) / ("%s.json" % tree)
    try:
        if not path.is_file():
            return None
        proof = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return None
    if not isinstance(proof, dict) or proof.get("complete") is not True or proof.get("tree") != tree or not tree:
        return None
    return proof if isinstance(proof.get("checks"), dict) else None


def proved(args, dirty, tree, check):
    """What the main gate's row of `check` says when Icarus proved it, else None (the gate runs the check). Only a check of
    LEAVES_OUT, only for a clean tree whose hash the proof holds, and only in a landing (a run that moves main) or in a run that names
    a folder of proofs (--icarus-proofs)."""
    folder = getattr(args, "icarus_proofs", None)
    if folder is None:
        if not getattr(args, "move", False) or os.environ.get("NEBULA_SELF_TEST") == "1":
            return None
        folder = PROOFS
    if not folder or dirty or check not in LEAVES_OUT:
        return None
    proof = load_proof(folder, tree)
    row = proof["checks"].get(check) if proof else None
    if not isinstance(row, dict) or row.get("state") != PASS:
        return None
    return passed_line(tree, row, proof.get("run", ""))


def passed_line(tree, row, run):
    return "proved on Icarus: tree %s, %s in %.0f s there; logs %s" % (tree[:12], row.get("detail", ""), row.get("seconds", 0.0), run)


def failed_line(tree, row, run):
    return "failed on Icarus: tree %s: %s; logs %s" % (tree[:12], " ".join(str(row.get("detail", "")).split()), run)


def failed(args, dirty, tree, check):
    """What the main gate's row of `check` says when the filed verdict of this very tree is a fail there, else None. Read as proved()
    reads. For a run that cannot ask Icarus again (no lane beside it): the check does not run here to overrule the fail."""
    folder = getattr(args, "icarus_proofs", None)
    if folder is None:
        if not getattr(args, "move", False) or os.environ.get("NEBULA_SELF_TEST") == "1":
            return None
        folder = PROOFS
    if not folder or dirty or check not in LEAVES_OUT:
        return None
    proof = load_proof(folder, tree)
    row = proof["checks"].get(check) if proof else None
    if not isinstance(row, dict) or row.get("state") != FAIL:
        return None
    return failed_line(tree, row, proof.get("run", ""))


def steps_for(plan):
    """What runs on Icarus before a main gate of this plan."""
    if plan.full or "build" in plan.groups:
        if plan.full or "tools" in plan.groups or not plan.why:      # no list of changed files: they may be anything
            return ALL_STEPS
        return tuple(s for s in ALL_STEPS if s != SELF_STEP) + seen_steps(plan.why)
    return (SELF_STEP,) if "tools" in plan.groups else ()


# The lane ---------------------------------------------------------------------------------------------------------------


class Lane:
    """One use of Icarus for a tip: `remote.run(repo tree, commit, tree hash, steps, run folder, say)` gives the result
    ({"commit", "tree", "complete", "checks": {step: {"state", "detail", "seconds", "log"}}}) or raises NotJudged."""

    def __init__(self, remote, root=ROOT, lock=LOCK, say=print, clock=time.time, sleep=time.sleep):
        self.remote, self.say, self.clock, self.sleep = remote, say, clock, sleep
        self.root, self.lock = pathlib.Path(root), pathlib.Path(lock)
        # What the last run said, for self_verdict: the tree it ran, its steps' rows and its logs' folder; else why there is none.
        self.ran, self.rows, self.folder = "", {}, ""
        self.why, self.busy = "", False

    def precheck(self, repo_tree, tip, plan, names):
        """None: the main gate runs. A landing.Result of verdict fail: a step failed on Icarus."""
        steps = steps_for(plan)
        if not steps:
            return None
        try:
            outcome = self.prove(repo_tree, tip, steps, names)
        except NotJudged as why:
            self.why, self.busy = str(why), isinstance(why, Busy)
            self.say("gate.py: Icarus: %s: nothing is proved there, the main gate runs every check" % why)
            return None
        except Exception as error:  # noqa: BLE001 - a fault of this lane never blocks a landing
            self.why = "the lane broke: %s: %s" % (type(error).__name__, error)
            self.say("gate.py: Icarus: %s: nothing is proved there, the main gate runs every check" % self.why)
            return None
        return outcome

    def verdict_of(self, tree):
        """(PASS or FAIL, its line) for harness/self of `tree`, from this lane's own run of that tree or the proof filed for it, else
        None. A fail of this lane's run counts at once; a pass only from the proof of a run that ended whole."""
        row = self.rows.get(SELF_STEP) if self.ran == tree else None
        if row and row.get("state") == FAIL:
            return FAIL, failed_line(tree, row, self.folder)
        proof = load_proof(self.root / "proofs", tree)
        row = proof["checks"].get(SELF_STEP) if proof else None
        if isinstance(row, dict) and row.get("state") == PASS:
            return PASS, passed_line(tree, row, proof.get("run", ""))
        if isinstance(row, dict) and row.get("state") == FAIL:
            return FAIL, failed_line(tree, row, proof.get("run", ""))
        return None

    def self_verdict(self, repo_tree, tip, tree, names, stopped=lambda: False, busy_minutes=BUSY_MINUTES, sleep=time.sleep):
        """harness/self's verdict on `tree` (the tree of commit `tip`), asked of Icarus when none is ready: (PASS, line), (FAIL, line),
        or (NONE, why) when Icarus gives none. Called after precheck has ended. A busy Icarus is asked again every minute for
        `busy_minutes`; one that gave no run before is asked once more; a run that gave harness/self another state (env, a flake,
        no whole run) is not repeated."""
        deadline, asked = self.clock() + 60.0 * busy_minutes, False
        while True:
            found = self.verdict_of(tree)
            if found:
                return found
            row = self.rows.get(SELF_STEP) if self.ran == tree else None
            if row:
                return NONE, "harness/self there: %s, %s" % (row.get("state"), " ".join(str(row.get("detail", "")).split()))
            if stopped():
                return NONE, "the run was stopped"
            if self.busy:
                if self.clock() >= deadline:
                    return NONE, "Icarus stayed busy for %g minutes: %s" % (busy_minutes, self.why)
                sleep(POLL_SECONDS)
            elif asked:
                return NONE, self.why or "the run there gave no verdict of this tree"
            else:
                asked = True
            try:
                self.prove(repo_tree, tip, (SELF_STEP,), names)
                self.why, self.busy = "", False
            except NotJudged as why:
                self.why, self.busy = str(why), isinstance(why, Busy)
            except Exception as error:  # noqa: BLE001 - a fault of this lane is no verdict
                self.why, self.busy = "the lane broke: %s: %s" % (type(error).__name__, error), False
    def take_from_writer(self, lock, what):
        """A writer holds the lock: the lane's mark asks it to stop; True when the lock was had within YIELD_SECONDS."""
        if not lock.holder()[0].startswith(WRITER_MARK):
            return False
        mark = wanted_path(self.lock)
        mark.write_text("%s %s\n" % (what, lockholder.named(os.getpid())), encoding="utf-8")
        self.say("gate.py: Icarus: a writer's build holds the lock (%s): the lane asks for it" % lock.holder()[0])
        try:
            end = self.clock() + YIELD_SECONDS
            while self.clock() < end:
                self.sleep(YIELD_POLL)
                if lock.try_take(what):
                    return True
                text = lock.holder()[0]
                if text and not text.startswith(WRITER_MARK):
                    break
            return False
        finally:
            mark.unlink(missing_ok=True)

    def prove(self, repo_tree, tip, steps, names):
        r = subprocess.run([landing.GIT, "-C", str(repo_tree), "rev-parse", "%s^{commit}" % tip, "%s^{tree}" % tip],
                           capture_output=True, text=True)
        if r.returncode != 0:
            raise NotJudged("%s is no commit of %s" % (tip, repo_tree))
        commit, tree = r.stdout.split()
        before = load_proof(self.root / "proofs", tree)
        if before and all(before["checks"].get(s, {}).get("state") == PASS for s in steps):
            self.say("gate.py: Icarus: tree %s is proved on Icarus already (logs %s)" % (tree[:12], before.get("run", "")))
            return None
        lock = landing.FolderLock(self.lock)
        what = "icarus lane: %s %s" % (", ".join(names), commit[:9])
        if not lock.try_take(what) and not self.take_from_writer(lock, what):
            raise Busy("busy: the lock %s is held: %s" % (self.lock, lock.holder()[0]))
        started = self.clock()
        try:
            folder = self.root / "runs" / ("%s-%s" % (datetime.datetime.now().strftime("%Y%m%d-%H%M%S"), commit[:9]))
            folder.mkdir(parents=True, exist_ok=True)
            self.say("gate.py: Icarus: %s on tree %s (commit %s) beside the main gate; logs %s" % (
                ", ".join(steps), tree[:12], commit[:9], folder))
            result = self.remote.run(repo_tree, commit, tree, steps, folder, self.say)
        finally:
            release(lock)
        if result.get("tree") != tree or result.get("commit") != commit:
            raise NotJudged("the result is of another commit or tree (%s, %s)" % (result.get("commit"), result.get("tree")))
        minutes = (self.clock() - started) / 60.0
        checks = result.get("checks", {})
        self.ran, self.rows, self.folder = tree, checks, str(folder)
        for s in steps:
            row = checks.get(s)
            self.say("gate.py: Icarus: %-14s %-5s %6.0f s  %s" % (s, row["state"], row.get("seconds", 0.0), row.get("detail", ""))
                     if row else "gate.py: Icarus: %-14s not run" % s)
        if result.get("complete") is True:
            proofs = self.root / "proofs"
            proofs.mkdir(parents=True, exist_ok=True)
            (proofs / ("%s.json" % tree)).write_text(json.dumps(dict(result, run=str(folder), minutes=round(minutes, 1)), indent=1) + "\n",
                                                     encoding="utf-8")
        failed = [(s, checks[s]) for s in steps if checks.get(s, {}).get("state") == FAIL]
        if failed:
            lines = ["KIND fail icarus/%s - :: %s" % (s, " ".join(str(row.get("detail", "")).split())) for s, row in failed]
            (folder / "verdict.json").write_text(json.dumps({"verdict": "fail", "lines": lines}, indent=1) + "\n", encoding="utf-8")
            self.say("gate.py: Icarus refused tree %s after %.1f minutes (%s): main does not move; the logs are in %s" % (
                tree[:12], minutes, ", ".join(s for s, _ in failed), folder))
            return landing.Result("fail", lines, [("icarus/" + s, "fail", " ".join(str(row.get("detail", "")).split()))
                                                  for s, row in failed], folder)
        short = [s for s in steps if checks.get(s, {}).get("state") != PASS]
        if result.get("complete") is not True or short:
            raise NotJudged("not proved whole after %.1f minutes (%s)" % (minutes, ", ".join(short) or "the run did not end"))
        self.say("gate.py: Icarus: tree %s is proved on Icarus (%d steps, %.1f minutes)" % (tree[:12], len(steps), minutes))
        return None


# Icarus over SSH ----------------------------------------------------------------------------------------------------------


def push_command(commit, host=HOST, git=landing.GIT):
    """The push to Icarus's mirror: to the lane's own ref, forced (the last run's commit is not its parent)."""
    return [git, "push", "-q", "--force", "--receive-pack=%s" % MIRROR_RECEIVE, "%s:%s" % (host, MIRROR),
            "%s:%s" % (commit, MIRROR_REF)]


def lane_script(commit, steps, out):
    """The script session-run.ps1 starts there: the commit checked out in Icarus's own work folder, then that tree's own runner."""
    return "\r\n".join((
        "$ErrorActionPreference = 'Continue'",
        "$tree = '%s'" % REMOTE_TREE,
        "git -C $tree fetch -q origin %s" % MIRROR_REF.replace("refs/heads/", ""),
        "if ($LASTEXITCODE) { 'lane: git fetch failed'; exit 2 }",
        "git -C $tree checkout -q -f --detach %s" % commit,
        "if ($LASTEXITCODE) { 'lane: git checkout failed'; exit 2 }",
        "python -X utf8 -I \"$tree/tools/gate/icarus_remote.py\" --tree $tree --commit %s --steps %s --out %s" % (
            commit, ",".join(steps), out),
        "exit $LASTEXITCODE", ""))


class Ssh:
    """Icarus as the lane reaches it. `run` here replaces subprocess.run in a test."""

    def __init__(self, host=HOST, limit=LIMIT_MINUTES, run=subprocess.run, clock=time.time, sleep=time.sleep, cancel=None):
        self.host, self.limit, self.process, self.clock, self.sleep = host, limit, run, clock, sleep
        self.cancel = cancel      # a threading.Event the main gate sets when it did not pass: the run there is stopped

    def call(self, command, timeout, env=None, cwd=None):
        """(exit code, output) of a program; 255 for one that did not answer in time."""
        try:
            r = self.process(command, capture_output=True, text=True, encoding="utf-8", errors="replace", timeout=timeout, env=env,
                             cwd=cwd, stdin=subprocess.DEVNULL)
        except subprocess.TimeoutExpired:
            return 255, "no answer in %d s" % timeout
        return r.returncode, ((r.stdout or "") + (r.stderr or "")).strip()

    def powershell(self, script, timeout=60):
        encoded = base64.b64encode(("$ProgressPreference='SilentlyContinue'\n" + script).encode("utf-16-le")).decode("ascii")
        return self.call([SSH, *SSH_OPTIONS, self.host, "powershell -NoProfile -NonInteractive -ExecutionPolicy Bypass "
                          "-EncodedCommand " + encoded], timeout)

    def session(self, arguments, timeout=60):
        return self.powershell("& '%s' %s\nexit $LASTEXITCODE" % (SESSION_RUN, arguments), timeout)

    def run(self, repo_tree, commit, tree_hash, steps, folder, say):
        names = ",".join("'%s'" % n for n in (TASK,) + OTHER_TASKS)
        code, text = self.powershell(
            "if (-not (Test-Path '%s')) { 'no session-run.ps1'; exit 4 }\n%s\n"
            "Get-ScheduledTask -TaskName %s -ErrorAction SilentlyContinue | Where-Object { $_.State -eq 'Running' } | "
            "ForEach-Object { 'running ' + $_.TaskName }\nexit 0" % (SESSION_RUN, end_writer_script(), names), 200)
        if "writer still runs" in text:
            raise Busy("busy: a writer's run there does not end")
        if code != 0:
            raise NotJudged("away: %s" % (text.splitlines() or ["ssh exited %d" % code])[-1])
        if "running " in text:
            raise Busy("busy: %s" % ", ".join(l for l in text.splitlines() if l.startswith("running ")))
        env = dict(os.environ, GIT_SSH=SSH, GIT_TERMINAL_PROMPT="0")
        code, text = self.call(push_command(commit, self.host), 900, env=env, cwd=str(repo_tree))
        if code != 0:
            raise NotJudged("the commit could not be pushed to Icarus's mirror: %s" % (text.splitlines() or [str(code)])[-1])
        remote = "%s/lane/%s" % (REMOTE_ICARUS, folder.name)
        script = folder / "lane.ps1"
        script.write_text(lane_script(commit, steps, remote + "/out"), encoding="ascii", newline="")
        code, text = self.powershell("New-Item -ItemType Directory -Force '%s' | Out-Null" % remote)
        if code == 0:
            code, text = self.call([SCP, "-q", *SSH_OPTIONS, str(script), "%s:%s/lane.ps1" % (self.host, remote)], 60)
        log = "%s/session.log" % remote
        if code == 0:
            code, text = self.session("-Script '%s/lane.ps1' -Log '%s' -Name %s" % (remote, log, TASK), 120)
        if code != 0:
            raise NotJudged("the run could not be started there: %s" % (text.splitlines() or [str(code)])[-1])
        deadline = self.clock() + 60.0 * self.limit
        silent, ended = 0, False
        while not ended:
            code, text = self.session("-Status -Log '%s' -Name %s -Wait %d" % (log, TASK, POLL_SECONDS), POLL_SECONDS + 60)
            if "session-run: ended" in text:
                ended = True
            elif "session-run: still running" in text:
                silent = 0
            else:
                silent += 1
                if silent >= 5:
                    raise NotJudged("away: no answer five times while the run went on there")
                self.sleep(POLL_SECONDS)
            if not ended and self.cancel is not None and self.cancel.is_set():
                self.powershell("Stop-ScheduledTask -TaskName %s" % TASK)
                raise NotJudged("stopped: the main gate failed, so the run there is not waited for")
            if not ended and self.clock() >= deadline:
                self.powershell("Stop-ScheduledTask -TaskName %s" % TASK)
                say("gate.py: Icarus: no end in %g minutes: the lane's task there is stopped" % self.limit)
                break
        code, text = self.call([SCP, "-q", "-r", *SSH_OPTIONS, "%s:%s/." % (self.host, remote), str(folder)], 600)
        try:
            return json.loads((folder / "out" / "result.json").read_text(encoding="utf-8"))
        except (OSError, ValueError):
            tail = ""
            try:
                tail = (folder / "session.log").read_text(encoding="utf-8-sig", errors="replace").strip().splitlines()[-1]
            except (OSError, IndexError):
                pass
            raise NotJudged("no result came back (%s)" % (tail or text or "the run wrote none"))


def main(argv=None):
    p = argparse.ArgumentParser(prog="icarus.py", description=__doc__.split("\n")[0])
    p.add_argument("command", choices=("check",))
    p.add_argument("ref", help="the commit whose tree is proved")
    p.add_argument("--steps", choices=("all", "self"), default="all")
    p.add_argument("--tree", default=str(HERE.parent.parent), help="the work folder the commit is pushed from")
    p.add_argument("--root", default=str(ROOT))
    p.add_argument("--lock", default=str(LOCK))
    p.add_argument("--limit", type=float, default=LIMIT_MINUTES)
    a = p.parse_args(argv)
    sys.stdout.reconfigure(line_buffering=True)
    lane = Lane(Ssh(limit=a.limit), root=a.root, lock=a.lock)
    try:
        result = lane.prove(a.tree, a.ref, ALL_STEPS if a.steps == "all" else (SELF_STEP,), [a.ref])
    except NotJudged as why:
        print("icarus.py: not judged: %s" % why)
        return 2
    for line in result.lines if result else []:
        print(line)
    print("VERDICT %s" % ("fail" if result else "pass"))
    return 1 if result else 0


if __name__ == "__main__":
    sys.exit(main())
