#!/usr/bin/env python3
"""release_guard.py --repo OWNER/NAME --commit SHA [--report-only]: whether a release may be built from a commit.

A release is built only from a commit main holds (main moves only through the gate) whose newest whole Check run
(check.yml) on GitHub ended green: release.yml's first job runs this and every package job needs that job (P-023). Whole:
every job of tools/gate/github_jobs.tsv ran. The run of a landing's candidate (gate/**) is green with its Windows and
Android jobs left out, and main then moves to that same commit, so a green run alone says nothing of them (D-08). It asks
GitHub through the gh command (GH_TOKEN): the comparison of the commit with main, its Check runs, and their jobs.
Exit 0 when both hold; 1 with the reason otherwise. --report-only prints the answer and exits 0 (a dry run builds
packages from any branch)."""
import argparse
import json
import pathlib
import subprocess
import sys

JOBS = pathlib.Path(__file__).resolve().parent / "gate" / "github_jobs.tsv"


def gh(*args):
    r = subprocess.run(["gh", *args], capture_output=True, text=True)
    if r.returncode != 0:
        raise RuntimeError("gh %s: %s" % (args[0], (r.stderr or r.stdout).strip()[-300:]))
    return r.stdout


def jobs_wanted(path=JOBS):
    """{job: class} of github_jobs.tsv."""
    rows = [l.split("\t") for l in pathlib.Path(path).read_text(encoding="utf-8").splitlines() if l.strip() and not l.startswith("#")]
    if not rows or rows[0] != ["job", "class"] or any(len(r) != 2 for r in rows) or len(rows) < 2:
        raise ValueError("%s is not the list of GitHub's jobs" % path)
    return dict(rows[1:])


def not_whole(jobs, wanted):
    """What a run that ended green leaves open, [] when nothing: a wanted job it left out, or one that did not pass. An advisory job has to
    have run; its answer does not stop a release."""
    ended = {j.get("name"): j.get("conclusion") for j in jobs}
    out = []
    for name, kind in wanted.items():
        got = ended.get(name)
        if got in (None, "skipped"):
            out.append("%s did not run" % name)
        elif got != "success" and kind != "advisory":
            out.append("%s: %s" % (name, got))
    return out


def judge(repo, commit, ask=gh):
    """None when `commit` may be released, else why not. `ask(*args)` runs gh and returns its output."""
    try:
        status = json.loads(ask("api", "repos/%s/compare/%s...main" % (repo, commit)))["status"]
    except (RuntimeError, KeyError, ValueError) as e:
        return "GitHub could not compare %s with main: %s" % (commit[:9], e)
    # compare BASE...HEAD: "ahead" or "identical" when BASE (the commit) is an ancestor of HEAD (main).
    if status not in ("ahead", "identical"):
        return "main does not hold %s (compared with main: %s): a release is built from a commit on main" % (commit[:9], status)
    try:
        runs = json.loads(ask("api", "repos/%s/actions/workflows/check.yml/runs?head_sha=%s&per_page=100" % (repo, commit)))
    except (RuntimeError, ValueError) as e:
        return "GitHub could not list the Check runs of %s: %s" % (commit[:9], e)
    runs = sorted(runs.get("workflow_runs", []), key=lambda r: (r.get("created_at") or "", r.get("id") or 0), reverse=True)
    if not runs:
        return "%s has no Check run: a release is built from a commit whose Check run passed" % commit[:9]
    # The newest run that says anything of the whole commit decides. A cancelled run says nothing, and a green one that left jobs out only
    # that the rest passed.
    passed_over = []
    for run in runs:
        name = "run %s of %s" % (run.get("id"), run.get("head_branch"))
        state = "%s/%s" % (run.get("status"), run.get("conclusion"))
        if run.get("conclusion") == "cancelled":
            passed_over.append("%s: cancelled" % name)
            continue
        if state != "completed/success":
            return "the newest Check run of %s did not pass (%s: %s)" % (commit[:9], name, state)
        try:
            jobs = json.loads(ask("api", "repos/%s/actions/runs/%s/jobs?filter=latest&per_page=100" % (repo, run.get("id"))))["jobs"]
            open_jobs = not_whole(jobs, jobs_wanted())
        except (RuntimeError, KeyError, ValueError, OSError) as e:
            return "the jobs of the Check run of %s could not be read: %s" % (commit[:9], e)
        if not open_jobs:
            return None
        passed_over.append("%s: %s" % (name, ", ".join(open_jobs)))
    return "no whole Check run of %s passed (%s)" % (commit[:9], "; ".join(passed_over))


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    p.add_argument("--repo", required=True)
    p.add_argument("--commit", required=True)
    p.add_argument("--report-only", action="store_true")
    a = p.parse_args()
    why = judge(a.repo, a.commit)
    if why is None:
        print("release_guard: %s is on main and its whole Check run passed" % a.commit[:9])
        return 0
    print("release_guard: %s%s" % (why, " (a dry run: reported only)" if a.report_only else ""))
    return 0 if a.report_only else 1


if __name__ == "__main__":
    sys.exit(main())
