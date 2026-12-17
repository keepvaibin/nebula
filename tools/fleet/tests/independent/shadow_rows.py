"""Judges the rows of tools/fleet/shadow.py again, from what the two runs of each trial left, and says what they prove.

    shadow_rows.py ROWS.jsonl [MORE.jsonl ...] [--work FOLDER]

Several series are judged as one, so that a test that is red for its own reasons is known by all of them. FOLDER (for one series) holds tNN-narrow and tNN-whole, each with the cycle.json and ctest-tests.txt that route.py wrote (the rows' own folder by default). A trial can show
a miss only if both runs built, and the whole run has a red test that means something: one that is red in more than a quarter of all the trials is red for
its own reasons. A miss is such a test that the narrow run did not play. With no miss in N such trials, the true share of misses is under
1 - 0.05^(1/N) with 95% confidence: N must be 59 to say less than 5%."""
import argparse
import collections
import json
import pathlib
import sys

OFTEN = 4


def judged(rows, played):
    """[(row, kind, missed)], the tests that are red too often. `played(row)`: the names the narrow run played, None when it left no list."""
    built = [r for r in rows if not r["narrow"]["build_exit"] and not r["whole"]["build_exit"]]
    red = collections.Counter(t for r in built for t in r["whole"]["failed"])
    often = {t for t, n in red.items() if n * OFTEN > len(built) and n > 1}
    out = []
    for r in rows:
        if r["narrow"]["build_exit"] or r["whole"]["build_exit"]:
            out.append((r, "did not build", []))
            continue
        real, names = sorted(set(r["whole"]["failed"]) - often), played(r)
        if not real:
            out.append((r, "seen by no test", []))
        elif names is None:
            out.append((r, "no list of what was played", []))
        else:
            missed = [t for t in real if t not in names]
            out.append((r, "MISSED" if missed else "found", missed))
    return out, often


def least(trials):
    return 1 - 0.05 ** (1 / trials) if trials else 1.0


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("rows", nargs="+")
    p.add_argument("--work")
    a = p.parse_args()
    if a.work and len(a.rows) > 1:
        p.error("--work is for one series")
    rows = []
    for path in map(pathlib.Path, a.rows):
        more = [json.loads(line) for line in path.read_text(encoding="utf-8").splitlines() if line.strip()]
        rows += [dict(r, work=str(a.work or path.with_suffix(""))) for r in more if "narrow" in r and "whole" in r]

    def played(r):
        f = pathlib.Path(r["work"]) / ("t%02d-narrow" % r["trial"]) / "ctest-tests.txt"
        return set(f.read_text(encoding="utf-8").split()) if f.is_file() else None
    done, often = judged(rows, played)
    kinds = collections.Counter(k for _, k, _ in done)
    for r, kind, missed in done:
        print("%3d %-26s said `%s`  %s%s" % (r["trial"], kind, r["verdict"], r["file"], ": " + ", ".join(missed) if missed else ""))
    proof = kinds["found"] + kinds["MISSED"]
    print("%d trials: %s" % (len(rows), ", ".join("%d %s" % (n, k) for k, n in kinds.most_common())))
    print("red too often to count: %s" % (", ".join(sorted(often)) or "none"))
    print("%d trials could show a miss, %d did%s" % (proof, kinds["MISSED"], "" if kinds["MISSED"] else ": under %.0f%% missed, with 95%% confidence" % (100 * least(proof))))
    return 1 if kinds["MISSED"] else 0


if __name__ == "__main__":
    sys.exit(main())
