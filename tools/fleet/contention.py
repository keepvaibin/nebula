#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""contention.py: very small jobs on the real locks of this PC, with faults, while the other agents work.

    contention.py --fleet FLEET.PY --out RESULTS.jsonl [--lanes gpu linux ..] [--rounds 7]

Each lane gets three jobs at once in every round (two of them short, one that asks for two machines in the other order each time). Each job
makes a file that must not be there yet, stands for --hold seconds, and takes it away: a second owner is seen by the file. Among them, on each lane: an owner
whose fleet.py is killed (on a lane of another machine its lock must stand until a person has looked there, so this program then
frees it by `recover --checked`), a job that says nothing and is ended as stalled, a job that fails, a waiter that is killed. Each must end as it should,
and the next job must get the machine. Nothing here starts a game, a build or a connection: the machines of the other lanes are not touched.
"""
import argparse
import json
import pathlib
import subprocess
import sys
import threading
import time

REMOTE = ("linux", "macos", "ipad", "icarus")
JOB = """import os,sys,time
p,hold,how=sys.argv[1],float(sys.argv[2]),sys.argv[3]
paths=p.split('|')
for q in paths:
    os.close(os.open(q,os.O_CREAT|os.O_EXCL))
print('in',flush=True)
time.sleep(hold if how!='silent' else 120)
for q in paths: os.remove(q)
sys.exit(3 if how=='fails' else 0)
"""


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--fleet", required=True)
    p.add_argument("--out", required=True)
    p.add_argument("--agent", default="1")
    p.add_argument("--lanes", nargs="+", default=["gpu", "linux", "tablet", "macos", "ipad"])
    p.add_argument("--rounds", type=int, default=7)
    p.add_argument("--hold", type=float, default=0.1)
    args = p.parse_args()
    out = pathlib.Path(args.out)
    marks = out.with_suffix("")
    marks.mkdir(parents=True, exist_ok=True)
    attempts = pathlib.Path(args.fleet).resolve().parents[1] / "attempts"
    lanes, run_id, writing, bad = args.lanes, time.strftime("%H%M%S"), threading.Lock(), []

    def job(name, lane_list, how="", more=(), stop=None):
        """One request from a process of its own. `stop`: 'held' or 'waiting', the state in which its fleet.py is killed."""
        task = "contend-%s-%s" % (run_id, name)
        where = "|".join(str(marks / ("in-" + lane)) for lane in lane_list)
        began = time.time()
        with open(marks / (name + ".log"), "wb") as log:
            run = subprocess.Popen([sys.executable, "-I", args.fleet, "run", "--agent", args.agent, "--resources", *lane_list, "--task-id", task, "--class", "check", "--estimate", "2",
                                    *more, "--", sys.executable, "-I", "-c", JOB, where, str(args.hold if stop != "held" else 120), how or "ends"], stdout=log, stderr=subprocess.STDOUT)
        killed = None
        while run.poll() is None:
            if stop and killed is None:
                inside = all(pathlib.Path(w).exists() for w in where.split("|")) and "in" in (marks / (name + ".log")).read_text(errors="replace").splitlines()
                if inside if stop == "held" else time.time() - began > 0.6:
                    run.kill()          # a process this program started
                    killed = time.time()
                    run.wait()
                    if inside:
                        for w in where.split("|"):
                            pathlib.Path(w).unlink(missing_ok=True)
            time.sleep(0.01)
        found = sorted(attempts.glob("*%s*/attempt.json" % task))
        record = json.loads(found[-1].read_text(encoding="utf-8")) if found else {}
        spans = record.get("spans", {})
        row = {"name": name, "lanes": lane_list, "how": how or "ends", "stop": stop, "exit": run.returncode, "outcome": record.get("outcome"), "asked": began,
               "granted": spans.get("granted"), "freed": spans.get("freed"), "killed": killed, "ended": time.time()}
        if stop == "held" and killed and lane_list[0] in REMOTE:
            time.sleep(4)
            said = subprocess.run([sys.executable, "-I", args.fleet, "status"], capture_output=True, text=True).stdout
            if task not in said:
                bad.append("%s: the lock of a killed owner went, though nobody looked at the machine" % name)
            subprocess.run([sys.executable, "-I", args.fleet, "recover", lane_list[0], "--checked", "contention.py: its job ran on this PC and was ended"], capture_output=True)
            row["killed"] = time.time()
        row["wait_s"] = round(spans["granted"] - began, 3) if spans.get("granted") else None
        want = {"": 0, "fails": 3, "silent": 125}[how]
        if not stop and run.returncode != want:
            bad.append("%s ended with %s, not %s" % (name, run.returncode, want))
        with writing, open(out, "a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(row) + "\n")
        return row

    def lane_rounds(n, lane):
        other = lanes[(n + 1) % len(lanes)]
        for r in range(args.rounds):
            jobs = [("%s-%d-a" % (lane, r), [lane]), ("%s-%d-b" % (lane, r), [lane]),
                    ("%s-%d-two" % (lane, r), [lane, other] if r % 2 else [other, lane])]
            tries = [threading.Thread(target=job, args=j) for j in jobs]
            if r == 1:
                tries.append(threading.Thread(target=job, args=("%s-crash" % lane, [lane]), kwargs={"stop": "held"}))
            if r == 2:
                tries.append(threading.Thread(target=job, args=("%s-silent" % lane, [lane], "silent", ("--stall", "3"))))
            if r == 3:
                tries += [threading.Thread(target=job, args=("%s-fails" % lane, [lane], "fails")),
                          threading.Thread(target=job, args=("%s-leaves" % lane, [lane]), kwargs={"stop": "waiting"})]
            for t in tries:
                t.start()
            for t in tries:
                t.join()
    threads = [threading.Thread(target=lane_rounds, args=(n, lane)) for n, lane in enumerate(lanes)]
    for t in threads:
        t.start()
    for t in threads:
        t.join()
    rows = [json.loads(line) for line in out.read_text(encoding="utf-8").splitlines()]
    for lane in lanes:
        mine = [r for r in rows if lane in r["lanes"] and r["wait_s"] is not None]
        waits = sorted(r["wait_s"] for r in mine)
        held = sorted((r["granted"], r["freed"] or r["killed"] or r["ended"], r["name"]) for r in mine)
        for (_, end, a), (start, _, b) in zip(held, held[1:]):
            if start < end - 0.02:
                bad.append("%s: %s was granted before %s had gone" % (lane, b, a))
        if waits:
            print("%-7s %3d grants, wait p50 %.2f p95 %.2f worst %.2f s" % (lane, len(waits), waits[len(waits) // 2], waits[min(len(waits) - 1, int(len(waits) * .95))], waits[-1]))
        crash = next((r for r in mine if r["name"] == lane + "-crash" and r["killed"]), None)
        after = min((r["granted"] for r in mine if crash and r["granted"] > crash["killed"]), default=None)
        if crash and after:
            print("%-7s the next owner %.2f s after the owner was killed" % (lane, after - crash["killed"]))
    left = [str(m) for m in marks.glob("in-*")]
    bad += ["left behind: " + m for m in left]
    print("contention: %d requests, %s" % (len(rows), "every one ended as it should, never two owners" if not bad else "WRONG:\n  " + "\n  ".join(bad)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
