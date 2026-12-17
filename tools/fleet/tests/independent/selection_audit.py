"""selection_audit.py: which files' changes the landing's selection sends past the checks that read them.

    python -X utf8 -I tools/fleet/tests/independent/selection_audit.py --tree TREE --build FOLDER [--build FOLDER ...] [--json OUT]

FOLDER holds copies of a finished build's own files: build.ninja, CMakeFiles/rules.ninja, .ninja_deps and ctest.txt (its CTestTestfile.cmake files
one after another); its name does not matter. A statement the folder never built has no header list, so its readers are not all known: how many
there are is said, and a folder with more than one in fifty of the tree's own is refused. --source FOLDER=PATH says which source tree it was configured from when it is not TREE (the paths under it are then read
as TREE's).

For every file git tracks: what the build and the unit tests really read (ninja's graph, the compiler's own header lists, the tests' commands),
against the checks TREE's scope.tsv gives a landing that changes that file alone. A file that a build edge reads needs build/windows; one a
unit test is made from, or is given by name, needs unit/windows and unit/game. One that a shipped program is made from (SHIPPED) needs a check
that starts that program (STARTS). A change the selection lets past them is MISSED.
Also counted the other way: a file whose landing builds although no edge reads it (unnecessary work, never unsafe).
"""
import argparse
import collections
import contextlib
import io
import json
import pathlib
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import graph  # noqa: E402


SHIPPED = ("nebula.exe", "nebulad11.exe", "nebulavk.exe", "smg_game.dll", "smg_game_plain.dll")
STARTS = ("start/d3d12", "engine/d3d12", "tour/d3d12")


def tracked(tree):
    r = subprocess.run(["git", "-C", str(tree), "-c", "core.quotepath=off", "ls-files"], capture_output=True, text=True, encoding="utf-8", check=True)
    return r.stdout.splitlines()


def selector(tree):
    """f(path) -> (the checks of TREE's gate that a landing which changes `path` alone runs, its groups), by the gate's own code: a dry run
    of the landing's level gives every check and what it needs, scope.py picks."""
    folder = pathlib.Path(tree) / "tools" / "gate"
    sys.path.insert(0, str(folder))
    import selftest_guard
    selftest_guard.install()
    import gate
    import scope
    assert pathlib.Path(scope.__file__).resolve() == (folder / "scope.py").resolve()
    table = scope.read_table()
    needs = {}
    with tempfile.TemporaryDirectory(prefix="selection-", ignore_cleanup_errors=True) as work:
        for level in (gate.LAND_LEVEL, "main"):
            args = gate.parser().parse_args(["--main", "--work", work + "/runs", "--build-root", work + "/build", "--live", "", "--scope", "auto"])
            args.mode = level
            with contextlib.redirect_stdout(io.StringIO()):
                needs[level] = gate.run_checks(args, {}, {}, dry=True).needs
    assert "build/windows" in needs["main"] and "unit/windows" in needs["main"], sorted(needs["main"])

    def checks(path):
        plan = scope.plan_for([path], table)
        every = needs[gate.landing_level(plan, [])]
        return (set(every) if plan.full else set(scope.select(every, plan.groups))), "full" if plan.full else ",".join(plan.groups)
    return checks


def enough(name, read, files):
    """Refuses a build that seems to read next to nothing of the tree: its paths were not matched (another --source, a path in another form), and
    "nothing is missed" would be said of nothing."""
    if read * 100 < files:
        raise SystemExit("selection_audit: %s reads %d of %d files: its source tree is not the one named (--source FOLDER=PATH, the same FOLDER as --build)" % (
            name, read, files))


def audit(tree, builds):
    """[{path, needs, missed, groups, outputs, tests}] for every tracked file a build or a unit test reads, and the count of the others
    that a landing would build for."""
    files = tracked(tree)
    checks = selector(tree)
    graphs = []
    for folder, source in builds:
        folder = pathlib.Path(folder)
        build = re.search(r"^# Build directory: (.*)$", (folder / "ctest.txt").read_text(encoding="utf-8", errors="replace"), re.M | re.S)
        tops = re.findall(r"^# Build directory: (.*)$", (folder / "ctest.txt").read_text(encoding="utf-8", errors="replace"), re.M)
        assert build and tops, folder
        g = graph.Graph(folder / "build.ninja", folder / ".ninja_deps", source, min(tops, key=len).strip())
        tells = sum(e.tells for e in g.edges)
        print("%s: %d statements, %d tell what they read, %d of them never built here" % (folder.name, len(g.edges), tells, len(g.silent)))
        ours = [e for e in g.silent if not any("/third_party/" in graph.slashes(p) or "_deps/" in graph.slashes(p) for p in e.ins)]
        if len(ours) * 50 > tells:
            raise SystemExit("selection_audit: %s is not a finished build: its graph would call files unread that are read" % folder)
        tests = graph.read_ctest(folder / "ctest.txt")
        low = {name: graph.slashes(command).lower() for name, command in tests.items()}
        # Which test starts a built program: by its path in the test's command.
        started = collections.defaultdict(set)
        for name, command in low.items():
            for word in re.findall(r"[a-z]:/[^\"\s;\]\\]+", command):
                started[g.key(word)].add(name)
        graphs.append((g, low, started))
    rows, idle = [], []
    for g, _, _ in graphs:
        enough(g.build, sum(bool(g.reached(path)) for path in files), len(files))
    for path in files:
        outs, tests = set(), set()
        for g, low, started in graphs:
            reached = g.reached(path)
            outs |= reached
            for k in reached:
                tests |= started.get(k, set())
            full = g.of_source(path)
            tests |= started.get(full, set())
        selected, groups = checks(path)
        shipped = sorted({k.rsplit("/", 1)[-1] for k in outs} & set(SHIPPED))
        needs = (["build/windows"] if outs else []) + (["unit/*"] if tests else []) + (["a start"] if shipped else [])
        builds_it = "build/windows" in selected
        held = {"build/windows": builds_it, "unit/*": {"unit/windows", "unit/game"} <= selected, "a start": bool(selected & set(STARTS))}
        missed = [n for n in needs if not held[n]]
        if needs:
            rows.append({"path": path, "needs": needs, "missed": missed, "groups": groups, "outputs": len(outs), "shipped": shipped, "tests": sorted(tests)})
        elif builds_it:
            idle.append(path)
    return rows, idle


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--tree", default=str(pathlib.Path(__file__).resolve().parents[4]))
    p.add_argument("--build", action="append", required=True)
    p.add_argument("--source", action="append", default=[])
    p.add_argument("--json")
    a = p.parse_args()
    sources = dict(s.split("=", 1) for s in a.source)
    unused = sorted(set(sources) - set(a.build))
    if unused:
        raise SystemExit("selection_audit: --source names no --build: %s" % ", ".join(unused))
    rows, idle = audit(a.tree, [(b, sources.get(b, a.tree)) for b in a.build])
    missed = [r for r in rows if r["missed"]]
    print("%d files are read by the build or a unit test; %d of them can change in a landing that does not run what reads them" % (len(rows), len(missed)))
    for r in sorted(missed, key=lambda r: (-r["outputs"], r["path"])):
        print("MISSED %-58s needs %-22s has %-12s %5d outputs  %s" % (r["path"], "+".join(r["missed"]), r["groups"], r["outputs"], " ".join(r["tests"][:3])))
    print("%d files make a landing build although no build edge or unit test reads them" % len(idle))
    by = collections.Counter("/".join(p.split("/")[:3]) for p in idle)
    for k, n in by.most_common(12):
        print("  %5d %s" % (n, k))
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"schema": "nebula-selection-audit/1", "files": rows, "idle": idle}, indent=1) + "\n", encoding="utf-8", newline="\n")
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
