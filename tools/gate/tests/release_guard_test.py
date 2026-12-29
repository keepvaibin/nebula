"""release_guard_test.py: a release is built only from a commit main holds whose Check run passed (P-023).

python -X utf8 -I tools/gate/tests/release_guard_test.py

tools/release_guard.judge with GitHub's answers made up:
- a commit main holds (compare: ahead or identical) with a green Check run may be released;
- a commit main does not hold (behind, diverged) is refused, whatever its runs;
- a commit with no Check run, or only red, cancelled or unfinished ones, is refused; the newest run that is not cancelled
  decides, so a run started again counts and an old green one does not hide a new red one;
- a green run that left jobs out (a landing's candidate on gate/**, without Windows and Android) releases nothing, whether
  main's own run failed, still runs or is not there (D-08);
- a failed question to GitHub refuses, naming it.
And release.yml: only the source check (preflight, which compiles nothing) comes before the job that runs the guard, and every package job
needs that job.
Exit 0 when every case holds.
"""
import json
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(TREE / "tools"))
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


try:
    import release_guard
except ImportError:
    release_guard = None
check(release_guard is not None, "tools/release_guard.py exists")


WANTED = release_guard.jobs_wanted() if release_guard is not None else {}
LEFT_OUT = [n for n, k in WANTED.items() if k in ("nightly", "advisory")]   # what check.yml leaves out of a candidate's run


def asker(status, runs, fail=None, jobs=None):
    """`runs`: (status, conclusion[, branch]), the newest last. A run of a gate/ branch skips LEFT_OUT; `jobs` changes a job's answer."""
    def ask(*args):
        if fail and fail in args[1]:
            raise RuntimeError("HTTP 502")
        if "/compare/" in args[1]:
            return json.dumps({"status": status})
        if "/jobs" in args[1]:
            run = runs[int(args[1].split("/runs/")[1].split("/")[0])]
            gate = len(run) > 2 and run[2].startswith("gate/")
            ended = {n: "skipped" if gate and n in LEFT_OUT else "success" for n in WANTED}
            ended.update(jobs or {})
            return json.dumps({"jobs": [{"name": n, "conclusion": c} for n, c in ended.items() if c is not None]})
        # Given oldest first on purpose: the judge orders them.
        return json.dumps({"workflow_runs": [{"id": i, "created_at": "2026-12-01T00:%02d:00Z" % i, "status": r[0], "conclusion": r[1],
                                              "head_branch": r[2] if len(r) > 2 else "main"} for i, r in enumerate(runs)]})
    return ask


if release_guard is not None:
    judge = release_guard.judge
    green = [("completed", "success")]
    check(judge("o/r", "a" * 40, asker("ahead", green)) is None, "a commit main holds, green: released")
    check(judge("o/r", "a" * 40, asker("identical", green)) is None, "main's own commit, green: released")
    why = judge("o/r", "a" * 40, asker("behind", green))
    check(why is not None and "main does not hold" in why, "a commit main does not hold is refused: %s" % why)
    check(judge("o/r", "a" * 40, asker("diverged", green)) is not None, "a diverged commit is refused")
    why = judge("o/r", "a" * 40, asker("ahead", []))
    check(why is not None and "no Check run" in why, "no Check run is refused: %s" % why)
    why = judge("o/r", "a" * 40, asker("ahead", [("completed", "failure"), ("in_progress", None), ("completed", "cancelled")]))
    check(why is not None and "in_progress" in why, "red, unfinished, cancelled: refused: %s" % why)
    check(judge("o/r", "a" * 40, asker("ahead", [("completed", "cancelled")])) is not None, "only a cancelled run: refused")
    check(judge("o/r", "a" * 40, asker("ahead", [("completed", "failure"), ("completed", "success")])) is None, "a run started again, green: released")
    check(judge("o/r", "a" * 40, asker("ahead", [("completed", "success"), ("completed", "cancelled")])) is None, "a cancelled run after it changes nothing")
    why = judge("o/r", "a" * 40, asker("ahead", [("completed", "success"), ("completed", "failure")]))
    check(why is not None and "completed/failure" in why, "a newer red run is not hidden by an older green one: %s" % why)
    check(len(LEFT_OUT) == 12, "the jobs a candidate leaves out: %s" % LEFT_OUT)
    candidate = ("completed", "success", "gate/x")
    why = judge("o/r", "a" * 40, asker("identical", [candidate]))
    check(why is not None and "Windows game modules (avx2) did not run" in why, "a candidate's green run alone: refused: %s" % why)
    check(judge("o/r", "a" * 40, asker("identical", [candidate, ("completed", "failure")])) is not None, "a green candidate, main's run failed: refused")
    check(judge("o/r", "a" * 40, asker("identical", [("completed", "failure"), candidate])) is not None, "the same the other way round: refused")
    check(judge("o/r", "a" * 40, asker("identical", [candidate, ("in_progress", None)])) is not None, "a green candidate, main's run unfinished: refused")
    check(judge("o/r", "a" * 40, asker("identical", [candidate, ("completed", "success")])) is None, "a green candidate, main's whole run green: released")
    check(judge("o/r", "a" * 40, asker("identical", [("completed", "success"), candidate])) is None, "the order of the two does not matter")
    for job, answer in (("Windows game modules (avx2)", None), ("Windows game modules (x86-64-v2)", "failure"), ("Linux", "failure"), ("Android (arm64-v8a)", "cancelled"), ("Android start check (x86_64 emulator)", None)):
        why = judge("o/r", "a" * 40, asker("ahead", green, jobs={job: answer}))
        check(why is not None and job in why, "a job that is %s: refused: %s" % (answer or "not there", why))
    check(judge("o/r", "a" * 40, asker("ahead", green, jobs={"Android start check (x86_64 emulator)": "failure"})) is None, "an advisory job that failed stops nothing")
    why = judge("o/r", "a" * 40, asker("ahead", green, fail="/jobs"))
    check(why is not None and "could not be read" in why, "a failed question about the jobs refuses: %s" % why)
    why = judge("o/r", "a" * 40, asker("ahead", green, fail="/compare/"))
    check(why is not None and "could not compare" in why, "a failed comparison refuses: %s" % why)
    why = judge("o/r", "a" * 40, asker("ahead", green, fail="/runs?"))
    check(why is not None and "could not list" in why, "a failed run list refuses: %s" % why)

text = (TREE / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8")
jobs = text.split("\njobs:\n", 1)[1]
names = [l[2:-1] for l in jobs.splitlines() if l.startswith("  ") and not l.startswith("   ") and l.endswith(":")]
first = jobs.split("\n  release:\n")[1].split("\n  %s:\n" % names[1])[0]
check(names[0] == "release" and "tools/release_guard.py" in first, "release.yml's first job runs the guard: %s" % names[:2])
# Before the guard in that job: the source check alone (tools/preflight.py), which builds nothing.
check(0 <= first.find("tools/preflight.py") < first.find("tools/release_guard.py")
      and "build" not in "".join(re.findall(r"(?m)^        run: .*$", first.split("tools/release_guard.py")[0])),
      "the step before the guard is the source check alone")
for name in names[1:]:
    body = jobs.split("\n  %s:\n" % name, 1)[1]
    needs = next((l for l in body.splitlines() if l.startswith("    needs:")), "")
    check("release" in needs.replace("[", " ").replace("]", " ").replace(",", " ").split(),
          "the package job %s needs the guarded first job: %s" % (name, needs.strip()))

if failures:
    print("release_guard_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_guard_test.py: pass")
