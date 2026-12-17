"""history_audit.py: would route.py have chosen the right test for the changes this project really made?

    python -X utf8 -I history_audit.py --graph COPIES --build FOLDER --tree CHECKOUT_WITH_ROUTE [--commits 1500] [--base COMMIT] [--json OUT]

Takes every commit that changed a unit test's source together with sources that are no test, and asks route.py for the choice of those sources alone.
A test program whose own source the commit changed, and that is not chosen, is LEFT OUT: the author thought the two belong together. That is a reason to
look, not yet a miss (a commit of several patches pairs what has nothing to do with each other). The graph is today's: files that are gone are not asked.
COPIES as in reads_audit.py; no ninja, no ctest and no compiler is started. Always exit 0 but for an empty comparison: a person judges the lines."""
import argparse
import functools
import json
import pathlib
import re
import subprocess
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import reads_audit  # noqa: E402

TEST = re.compile(r"_tests?\.(cpp|cc|mm|c)$")
SOURCE = re.compile(r"^(runtime|native|platform|crates|installer)/.*\.(cpp|cc|mm|c|h|hpp|hlsl|hlsli|inc|tsv)$")


def commits(tree, count, base):
    text = subprocess.run(["git", "-C", str(tree), "log", "--no-merges", "-%d" % count, "--name-only", "--format=@%h %s", base], capture_output=True, text=True,
                          encoding="utf-8", check=True).stdout
    for block in re.split(r"^@", text, flags=re.M)[1:]:
        title, _, names = block.partition("\n")
        yield title, [n for n in names.splitlines() if n and (pathlib.Path(tree) / n).is_file()]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    for word in ("--graph", "--build", "--tree"):
        p.add_argument(word, required=True)
    p.add_argument("--commits", type=int, default=1500)
    p.add_argument("--base", default="HEAD")
    p.add_argument("--json")
    args = p.parse_args()
    route, build = reads_audit.route_build(args)
    state = {"tests": {n: {"state": "pass", "at": 1} for n in build.tests}}

    @functools.lru_cache(None)
    def choice(files):
        made = route.plan(build, list(files), state, wide=[])
        return frozenset(made["tests"]), bool(made["everything"])

    @functools.lru_cache(None)
    def programs_of(test_source):
        made = build.reach([o for o in build.readers.get(route.joined(build.tree, test_source), ())])
        return frozenset(n for n, (command, _) in build.tests.items() if command and route.joined(build.folder, command[0]) in made)

    asked, everything, sizes, left = 0, 0, [], []
    for title, names in commits(args.tree, args.commits, args.base):
        want = frozenset().union(*(programs_of(n) for n in names if TEST.search(n)))
        sources = tuple(sorted(n for n in names if SOURCE.match(n) and not TEST.search(n)))
        if not want or not sources:
            continue
        asked += 1
        tests, all_of = choice(sources)
        if all_of:
            everything += 1
            continue
        sizes.append(len(tests))
        if want - tests:
            left.append({"commit": title, "tests": sorted(want - tests), "sources": list(sources)})
    if not asked:
        print("no commit changes a test and a source: there is nothing to compare")
        return 1
    sizes.sort()
    print("%d commits changed a unit test's source and other sources" % asked)
    print("  %d choose every one of the %d tests" % (everything, len(build.tests)))
    if sizes:
        print("  %d are narrow: %d tests in the middle, %d at nine in ten" % (len(sizes), sizes[len(sizes) // 2], sizes[int(len(sizes) * 0.9)]))
    print("  %d LEAVE OUT a test of the commit" % len(left))
    for row in left:
        print("    %s: %s not chosen for %s" % (row["commit"][:90], ", ".join(row["tests"]), ", ".join(row["sources"][:4]) + (" .." if len(row["sources"]) > 4 else "")))
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps({"schema": "nebula-history-audit/1", "asked": asked, "everything": everything, "sizes": sizes, "left": left}, indent=1) + "\n",
                                           encoding="utf-8", newline="\n")
    return 0


if __name__ == "__main__":
    sys.exit(main())
