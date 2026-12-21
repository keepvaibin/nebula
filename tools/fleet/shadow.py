#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""shadow.py: whether route.py's narrow choice finds what the whole unit set finds, on faults planted in the real sources.

    shadow.py --build FOLDER --trials 20 --seed 1 --out RESULTS.jsonl [--kinds code header data]

Each trial takes a file by chance among those some test is built from or reads, changes one thing in it (a comparison, a number, a truth
value; in a data file a line is lost), and then runs the narrow cycle and the whole set on the same build. A test that only the whole set found red,
also when it is played again alone, and green once the fault is taken back, is a MISS. The file is put back, byte for byte, also after an error.
Every trial starts from the same record of earlier runs, so that no choice is helped by the trial before. Run it on a tree of its own.
"""
import argparse
import json
import pathlib
import random
import re
import shutil
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import route  # noqa: E402
import measure_wait  # noqa: E402

SWAPS = [(re.compile(p), r) for p, r in (
    (r"(?<=[\w\)\]] )<(?= [\w\(])", ">="), (r"(?<=[\w\)\]] )>(?= [\w\(])", "<="), (r"==", "!="), (r"!=", "=="), (r"(?<= )\+(?= \w)", "-"), (r"(?<= )-(?= \w)", "+"),
    (r"&&", "||"), (r"\|\|", "&&"), (r"\btrue\b", "false"), (r"\bfalse\b", "true"), (r"(?<![\w.\"])(\d+)\.(\d+)f", r"\1.\g<2>9f"), (r"(?<![\w.\"x])([1-9]\d*)(?![\w.\"])", r"1\1"))]
# Rust too: a unit test may open a crate's source (galaxy_water_tests reads cook/fluid_embed.rs); the swaps read as Rust as well.
KINDS = {"code": (".c", ".cc", ".cpp", ".rs"), "header": (".h", ".hpp", ".inl"), "data": (".hlsl", ".hlsli", ".tsv", ".json", ".txt", ".xml", ".py")}
OURS = ("runtime/", "native/", "crates/", "platform/", "localization/", "tools/", "tests/", "installer/")


def population(build, kept, source="known"):
    """{kind: [files]} of the project's own. `known`: what some test is built from or reads, as route.py sees it: no file it is blind to can be
    drawn. `traced`: what unit tests opened under a tracer (reads.tsv). `all`: every tracked file, whatever anybody knows of it."""
    programs = {p for name in build.tests for p in build.read_at_run(name, kept)[2]}
    files = subprocess.run(["git", "-C", build.tree, "ls-files"], capture_output=True, text=True, check=True).stdout.splitlines()
    held = {p for name in build.tests for p in build.read_at_run(name, kept)[1]}
    out, traced = {k: [] for k in KINDS}, route.traced()
    for f in files:
        kind = next((k for k, ends in KINDS.items() if f.endswith(ends)), None)
        if kind and f.startswith(OURS) and not f.startswith("tools/fleet/"):
            if source != "known":
                if source == "all" or f.lower() in traced:
                    out[kind].append(f)
            elif build.made_by([f]) & programs or any(route.touches(f.lower(), p, build.tree) for p in held if kind == "data"):
                out[kind].append(f)
    return out


def changed(text, name, rng):
    """(the text with one thing changed, what) or None."""
    lines = text.split("\n")
    data = name.endswith((".tsv", ".json", ".txt", ".xml"))
    order = list(range(len(lines)))
    rng.shuffle(order)
    for n in order:
        line = lines[n]
        bare = line.strip()
        if not bare or bare.startswith(("//", "#", "*", "/*", "static_assert", '"""')):
            continue
        if data:
            return "\n".join(lines[:n] + lines[n + 1:]), "line %d lost: %s" % (n + 1, bare[:80])
        code = line.split("//")[0]
        swaps = [(m, r) for p, r in SWAPS for m in p.finditer(code) if code[:m.start()].count('"') % 2 == 0]
        if swaps:
            m, r = rng.choice(swaps)
            lines[n] = line[:m.start()] + m.expand(r) + line[m.end():]
            return "\n".join(lines), "line %d: %s -> %s" % (n + 1, bare[:70], lines[n].strip()[:70])
    return None


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("--build", required=True)
    p.add_argument("--trials", type=int, default=20)
    p.add_argument("--seed", type=int, default=1)
    p.add_argument("--jobs", type=int, default=10)
    p.add_argument("--out", required=True)
    p.add_argument("--kinds", nargs="+", default=["code", "header", "data"], choices=list(KINDS))
    p.add_argument("--from", dest="source", choices=["known", "traced", "all"], default="known", help="where the files are drawn from")
    p.add_argument("--without-traces", action="store_true", help="the narrow choice does not read reads.tsv: what it would miss without it")
    args = p.parse_args()
    folder, out = pathlib.Path(args.build), pathlib.Path(args.out)
    work = out.with_suffix("")
    work.mkdir(parents=True, exist_ok=True)
    state, clean = folder / route.SCRATCH, work / "clean-state.json"

    def cycle(files, name, *more):
        place = work / name
        shutil.rmtree(place, ignore_errors=True)
        measure_wait.wait()         # no build beside a timed run
        began = time.perf_counter()
        r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(pathlib.Path(route.__file__)), "cycle", "--build", str(folder), "--files", *files, "--jobs", str(args.jobs), "--out",
                            str(place), "--wide", str(work / "wide.tsv"), *(["--without-traces"] if args.without_traces else []), *more], capture_output=True, text=True, encoding="utf-8")
        done = json.loads((place / "cycle.json").read_text(encoding="utf-8"))
        return dict(done, wall=round(time.perf_counter() - began, 2), said=r.stdout[-600:])

    def played(which, n, r):
        names = work / ("t%02d-%s" % (n, which)) / "ctest-tests.txt"       # not there: nothing was played, and every failure is a miss
        return sorted(names.read_text(encoding="utf-8").split()) if names.is_file() and not r["build_exit"] else []

    first = cycle(["docs/none.md"], "clean", "--full")
    if first["build_exit"]:
        print("shadow: the tree does not build before any fault")
        return 2
    red = set(first["failed"])          # red before any fault: said, and counted in no trial
    if red:
        print("shadow: red before any fault: %s" % ", ".join(sorted(red)))
    shutil.copyfile(state, clean)
    build = route.Build(folder)
    rng, files = random.Random(args.seed), population(build, route.load_state(folder).get("held", {}), args.source)
    print("shadow: %s files of each kind; the whole set takes %.0f s" % ({k: len(v) for k, v in files.items()}, first["wall"]), flush=True)
    for n in range(args.trials):
        kind = args.kinds[n % len(args.kinds)]
        name = rng.choice(files[kind])
        path = pathlib.Path(build.tree, name)
        before = path.read_bytes()
        made = changed(before.decode("utf-8", "replace"), name, rng)
        if made is None:
            continue
        row = {"trial": n, "kind": kind, "file": name, "change": made[1]}
        try:
            path.write_bytes(made[0].encode("utf-8"))
            shutil.copyfile(clean, state)
            narrow = cycle([name], "t%02d-narrow" % n)
            shutil.copyfile(clean, state)
            whole = cycle([name], "t%02d-whole" % n, "--full")
            for which, r in (("narrow", narrow), ("whole", whole)):
                row[which] = {"wall_s": r["wall"], "seconds": r["seconds"], "build_exit": r["build_exit"], "ran": r.get("ran"), "chosen": played(which, n, r),
                              "failed": r.get("failed"), "everything": bool(r.get("everything"))}
            for r in (narrow, whole):
                r["failed"] = {t: why for t, why in (r.get("failed") or {}).items() if t not in red}
                r["passed"] = not r["build_exit"] and not r["failed"]
            # Against what the narrow run played, not against what the whole run would have chosen: it had built more and knew more headers.
            missed = sorted(set(whole["failed"]) - set(row["narrow"]["chosen"])) if not narrow["build_exit"] else []
            if missed:          # red without the fault as well? Then it is no miss: the fault is taken back, the programs are built again
                path.write_bytes(before)
                state_now = route.load_state(folder)
                tree = route.Build(folder)
                subprocess.run([tree.ninja, "-C", tree.folder, *sorted({tree.names[p] for t in missed for p in tree.read_at_run(t, {})[2]})],
                               env=tree.environment(state_now), capture_output=True, check=True)
                sound = route.run_tests(tree, missed, work / ("t%02d-whole" % n), 1, state_now, "without-the-fault")
                row["red_without_the_fault"] = sorted(sound)
                missed = sorted(set(missed) - set(sound))
            row["missed"] = missed
            row["unstable"] = sorted({*narrow.get("unstable", ()), *whole.get("unstable", ())})
            row["verdict"] = ("MISS" if missed or (whole["build_exit"] and not narrow["build_exit"]) else "both red" if not whole["passed"] and not narrow["passed"]
                              else "both green" if narrow["passed"] and whole["passed"] else "narrow red alone" if whole["passed"] else "whole red alone, a test that does not repeat")
        finally:
            path.write_bytes(before)
        with open(out, "a", encoding="utf-8", newline="\n") as f:
            f.write(json.dumps(row) + "\n")
        print("shadow: %d %s %s: %s; narrow %s tests %.0f s, whole %.0f s" % (n, row["verdict"], name, row["change"][:90], row["narrow"]["ran"], row["narrow"]["wall_s"],
                                                                          row["whole"]["wall_s"]), flush=True)
    shutil.copyfile(clean, state)
    return 0


if __name__ == "__main__":
    sys.exit(main())
