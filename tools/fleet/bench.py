#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""bench.py: how long the edit loop takes, in independent trials of one kind, for timings.tsv.

    bench.py --build FOLDER --kind plan|source|header|shader|whole|judge --trials 20 --out TIMINGS.tsv [--results FOLDER] [--seed 1]

plan: which tests a file needs, nothing run. source, header, shader: another file by chance each time gets a comment at its end, and the trial lasts from there to
the verdict of `route.py cycle`. whole: the same with every test. judge: `verdict.py harness` on one finished run each time. A run that waits for a speed measure is not a trial.
The files are put back and built again at the end. Run it on a tree of its own.
"""
import argparse
import pathlib
import random
import statistics
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import route  # noqa: E402
import measure_wait  # noqa: E402
import shadow  # noqa: E402

KINDS = {"source": (".cpp", ".c", ".cc"), "header": (".h", ".hpp", ".inl"), "shader": (".hlsl", ".hlsli")}


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--build", required=True)
    p.add_argument("--kind", required=True, choices=["plan", "source", "header", "shader", "whole", "judge"])
    p.add_argument("--trials", type=int, default=20)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--jobs", type=int, default=12)
    p.add_argument("--results")
    p.add_argument("--out", required=True)
    args = p.parse_args()
    here, python = pathlib.Path(__file__).resolve().parent, [sys.executable, "-X", "utf8", "-I"]
    build, rng, rows, changed = route.Build(args.build), random.Random(args.seed), [], []
    if args.kind == "judge":
        files = sorted(str(f) for f in pathlib.Path(args.results).rglob("result.json"))
    else:
        found = shadow.population(build, route.load_state(args.build).get("held", {}))
        files = [f for group in found.values() for f in group if f.endswith(KINDS.get(args.kind, KINDS["source"] + KINDS["header"]))]
    try:
        for name in rng.sample(files, min(args.trials, len(files))):
            measure_wait.wait()
            path = pathlib.Path(build.tree, name)
            if args.kind in ("source", "header", "shader", "whole"):
                changed.append((path, path.read_bytes()))
                path.write_bytes(changed[-1][1] + b"// %d\n" % time.time_ns())
            command = {"plan": [here / "route.py", "plan", "--build", args.build, "--files", name], "judge": [here / "verdict.py", "harness", name]}.get(
                args.kind, [here / "route.py", "cycle", "--build", args.build, "--files", name, "--jobs", args.jobs, *(["--full"] if args.kind == "whole" else [])])
            began = time.perf_counter()
            r = subprocess.run([*python, *map(str, command)], capture_output=True, text=True, encoding="utf-8")
            rows.append((time.perf_counter() - began, name, r.returncode, r.stdout.strip().splitlines()[-1] if r.stdout.strip() else r.stderr[-200:]))
            print("%6.2f s  %s  %s" % (rows[-1][0], name, rows[-1][3][:150]), flush=True)
    finally:
        for path, before in reversed(changed):
            path.write_bytes(before)
    if changed:
        subprocess.run([*python, str(here / "route.py"), "cycle", "--build", args.build, "--files", "docs/none.md"], capture_output=True)
    with open(args.out, "a", encoding="utf-8", newline="\n") as f:
        for seconds, name, code, said in rows:
            f.write("%s\t%s\t%.3f\t%d\t%s\t%s\n" % (time.strftime("%Y-%m-%d %H:%M"), args.kind, seconds, code, name, said.replace("\t", " ")))
    v = sorted(r[0] for r in rows)
    print("bench: %s: n=%d, p50 %.2f s, p95 %.2f s, worst %.2f s" % (args.kind, len(v), statistics.median(v), v[min(len(v) - 1, int(len(v) * .95))], v[-1]))
    return 0


if __name__ == "__main__":
    sys.exit(main())
