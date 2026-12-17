"""replay_locks.py: the recorded requests for one machine, played again under other rules of who goes next. A simulation, never a timing.

    python -X utf8 -I tools/fleet/replay_locks.py LOCK-HISTORY.tsv [--resource gpu] [--startup 35] [--json OUT]

Read from the record: when each request was made (its grant less its estimated wait) and how long it held the machine. Both are kept as they
were. What a replay cannot know: an agent that had waited less would have asked again sooner, so waits are comparable and the end of the day
is not. A holder the record does not name (a gate run, a lock taken by hand) is shown as `unexplained`: time a request waited while no
recorded job held the machine.

Rules: recorded; first-come; classes (leases.CLASSES, the class from the job's own length, which its owner knows roughly); classes-wrong
(every third job names the wrong class); batch (a job of more than QUANTUM seconds gives the machine up between its cases, as fleet.py
batch does: each later piece asks as `normal`); batch+start (the same where a cut costs a start of the game, `--startup` seconds, that the
whole job did not pay).
"""
import argparse
import csv
import datetime
import json
import pathlib
import statistics
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "gate")]
import leases  # noqa: E402
from fleet import percentile  # noqa: E402

QUANTUM = 90.0


class Job:
    def __init__(self, n, asked, held, agent, task, waited):
        self.n, self.asked, self.held, self.agent, self.task, self.waited = n, asked, held, agent, task, waited


def read(path, resource):
    out = []
    with open(path, encoding="utf-8", newline="") as f:
        for row in csv.DictReader(f, delimiter="\t"):
            if row["resource"] != resource:
                continue
            got = datetime.datetime.strptime(row["acquired_UTC"], "%Y-%m-%dT%H:%M:%SZ").replace(tzinfo=datetime.timezone.utc).timestamp()
            waited = float(row["estimated_wait_s"])
            out.append(Job(len(out), got - waited, float(row["held_s"]), row["old_agent"], row["task"], waited))
    return sorted(out, key=lambda j: (j.asked, j.n))


def kind(job, wrong=False):
    """The class a job's owner would name: from its length; `wrong`: the neighbouring class."""
    name = "check" if job.held <= QUANTUM else "normal" if job.held <= 600 else "long"
    return {"check": "normal", "normal": "long", "long": "check"}[name] if wrong else name


def play(jobs, place, pieces=lambda job: [job.held]):
    """The waits of the jobs when the machine goes to the smallest `place(job, asked)` among those asked for: {n: (first wait, total time
    from the ask to the last piece's end, seconds waited in all)}, and when the last job ended."""
    coming = [(j.asked, j, pieces(j), 0) for j in jobs]
    coming.sort(key=lambda c: (c[0], c[1].n))
    waiting, now, out = [], 0.0, {}
    while coming or waiting:
        if not waiting:
            now = max(now, coming[0][0])
        while coming and coming[0][0] <= now:
            asked, job, left, _ = coming.pop(0)
            waiting.append((place(job, asked), job.n, asked, job, left))
        waiting.sort(key=lambda w: w[:2])
        _, _, asked, job, left = waiting.pop(0)
        first, _, total = out.get(job.n, (now - job.asked, 0, 0.0))
        total += now - asked
        now += left[0]
        out[job.n] = (first, now - job.asked, total)
        if left[1:]:
            coming.append((now, job, left[1:], 0))
            coming.sort(key=lambda c: (c[0], c[1].n))
    return out, now


def split(job, startup):
    """The job's cases as pieces: what it held, cut at QUANTUM, each later piece with a start of its own."""
    if job.held <= QUANTUM:
        return [job.held]
    n = int(-(-job.held // QUANTUM))
    return [job.held / n + (startup if i else 0.0) for i in range(n)]


def unexplained(jobs):
    """{n: seconds the job waited while no recorded job held the machine}."""
    spans = sorted((j.asked + j.waited, j.asked + j.waited + j.held) for j in jobs)
    out = {}
    for j in jobs:
        a, b = j.asked, j.asked + j.waited
        covered, at = 0.0, a
        for s, e in spans:
            s, e = max(s, at), min(e, b)
            if e > s:
                covered, at = covered + e - s, e
        out[j.n] = max(0.0, j.waited - covered)
    return out


def figures(waits):
    return {"n": len(waits), "p50": round(statistics.median(waits), 1), "p95": round(percentile(waits, 95), 1), "max": round(max(waits), 1),
            "over_120_s": sum(w > 120 for w in waits)}


def overtaken(jobs):
    """How many requests the recorded order served after one that asked later."""
    return sum(any(k.asked > j.asked and k.asked + k.waited < j.asked + j.waited - 1 for k in jobs) for j in jobs)


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("history")
    p.add_argument("--resource", default="gpu")
    p.add_argument("--startup", type=float, default=35.0)
    p.add_argument("--json", default="")
    args = p.parse_args()
    jobs = read(args.history, args.resource)

    def allowance(job, asked, wrong=False):
        return asked + leases.CLASSES[kind(job, wrong) if asked == job.asked else "normal"]
    rules = {
        "first-come": (lambda j, asked: asked, None),
        "classes": (allowance, None),
        "classes-wrong": (lambda j, asked: allowance(j, asked, j.n % 3 == 0), None),
        "batch": (allowance, lambda j: split(j, 0.0)),
        "batch+start": (allowance, lambda j: split(j, args.startup)),
    }
    short = [j.n for j in jobs if j.held <= QUANTUM]
    longest = [j.n for j in jobs if j.held > 600]
    lost = unexplained(jobs)
    out = {"jobs": len(jobs), "held_s": sum(j.held for j in jobs), "served_after_a_later_request": overtaken(jobs),
           "unexplained_wait_s": round(sum(lost.values()), 1), "waited_s": round(sum(j.waited for j in jobs), 1), "rules": {}}
    waited = {"recorded": {j.n: (j.waited, j.waited + j.held, j.waited) for j in jobs}}
    ends = {"recorded": max(j.asked + j.waited + j.held for j in jobs)}
    for name, (place, pieces) in rules.items():
        waited[name], ends[name] = play(jobs, place, pieces or (lambda j: [j.held]))
    for name, w in waited.items():
        out["rules"][name] = {"all": figures([v[0] for v in w.values()]), "held up to 90 s": figures([w[n][0] for n in short]),
                              "held over 600 s: ask to end": figures([w[n][1] for n in longest])}
    print("%d requests, %.0f s held. %d were served after a request made later. Of %.0f s waited, %.0f s passed with no recorded holder."
          % (out["jobs"], out["held_s"], out["served_after_a_later_request"], out["waited_s"], out["unexplained_wait_s"]))
    print("rule\tgroup\tn\tp50_s\tp95_s\tmax_s\tover_120_s")
    for name, groups in out["rules"].items():
        for group, f in groups.items():
            print("%s\t%s\t%d\t%.1f\t%.1f\t%.1f\t%d" % (name, group, f["n"], f["p50"], f["p95"], f["max"], f["over_120_s"]))
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
