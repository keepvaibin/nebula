"""inputs_audit.py: what a build step reads and does not tell ninja, so that a change of it leaves the old output in place.

    python -X utf8 -I tools/fleet/tests/independent/inputs_audit.py --tree TREE --build FOLDER [--source PATH] [--json OUT]

For every build statement that starts a Python program of the tree: the program, every module of the tree it imports, followed to the end, and
every data file of the tree these name in a string (by reading the source, nothing is started), against the statement's own inputs. One that is not among them is HIDDEN: after a change of it
ninja says `no work to do` and the old generated file, shader or check result is used as if it were new.
FOLDER is as selection_audit.py takes it. Exit 1 when anything is hidden.
"""
import argparse
import ast
import json
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import graph  # noqa: E402


DATA = re.compile(r"[A-Za-z0-9_./-]+\.(?:json|tsv|txt|hlsl|hlsli|h|commit)")
# Read only when the program is asked for its own test: no part of what it makes.
TEST_ONLY = ("tools/gate/selftest_guard.py",)


def imports(path, tree):
    """The tree's own files that the program `path` imports, directly or through another: a module beside the importing file, or in a folder
    of the tree whose name the file puts on sys.path (by the string in its source)."""
    seen, todo = set(), [path]
    while todo:
        at = todo.pop()
        if at in seen:
            continue
        seen.add(at)
        source = at.read_text(encoding="utf-8", errors="replace")
        module = ast.parse(source)
        names = set()
        for node in ast.walk(module):
            if isinstance(node, ast.Import):
                names |= {a.name for a in node.names}
            elif isinstance(node, ast.ImportFrom) and node.module:
                names.add(node.module)
        folders = [at.parent] + [tree / "tools" / d for d in ("lumacore", "dev", "verify", "gate", ".") if '"%s"' % d in source or d == "."]
        for name in names:
            for folder in folders:
                hit = folder / (name.replace(".", "/") + ".py")
                if hit.is_file():
                    todo.append(hit.resolve())
                    break
    return seen - {path}


def data_files(path, tree):
    """The tree's data files the program names by a string of its own (beside it, or from the top folder): a table it reads."""
    out = set()
    for node in ast.walk(ast.parse(path.read_text(encoding="utf-8", errors="replace"))):
        if isinstance(node, ast.Constant) and isinstance(node.value, str) and DATA.fullmatch(node.value):
            for folder in (path.parent, tree):
                if (folder / node.value).is_file():
                    out.add((folder / node.value).resolve())
    return out


def audit(tree, folder, source):
    tree = pathlib.Path(tree).resolve()
    tops = re.findall(r"^# Build directory: (.*)$", (pathlib.Path(folder) / "ctest.txt").read_text(encoding="utf-8", errors="replace"), re.M)
    g = graph.Graph(pathlib.Path(folder) / "build.ninja", pathlib.Path(folder) / ".ninja_deps", source, min(tops, key=len).strip())
    low = {g.of_source(p.relative_to(tree).as_posix()): p for p in (tree / "tools").rglob("*.py")}
    rows, known = {}, {}
    for i, e in enumerate(g.edges):
        if ".py" not in e.command:
            continue
        ins = {g.key(p) for p in e.ins}
        for word in re.findall(r"[A-Za-z]:[/\\][^\"\s]+?\.py\b", e.command):
            script = low.get(g.key(word))
            if script is None:
                continue
            if script not in known:
                code = {script} | imports(script, tree)
                known[script] = {p for p in code | {d for c in code for d in data_files(c, tree)} if p.relative_to(tree).as_posix() not in TEST_ONLY}
            for needed in known[script]:
                rel = needed.relative_to(tree).as_posix()
                if g.of_source(rel) not in ins:
                    row = rows.setdefault((script.relative_to(tree).as_posix(), rel), {"program": script.relative_to(tree).as_posix(), "hidden": rel,
                                                                                      "statements": 0, "example": e.outs[0]})
                    row["statements"] += 1
    return sorted(rows.values(), key=lambda r: (-r["statements"], r["hidden"])), len(known)


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--tree", default=str(pathlib.Path(__file__).resolve().parents[4]))
    p.add_argument("--build", required=True)
    p.add_argument("--source")
    p.add_argument("--json")
    a = p.parse_args()
    rows, programs = audit(a.tree, a.build, a.source or a.tree)
    print("%d Python programs are started by the build; %d hidden inputs" % (programs, len(rows)))
    for r in rows:
        print("HIDDEN %-42s read by %-42s in %4d statements, as %s" % (r["hidden"], r["program"], r["statements"], r["example"][-90:]))
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"schema": "nebula-hidden-inputs/1", "rows": rows}, indent=1) + "\n", encoding="utf-8", newline="\n")
    return 1 if rows else 0


if __name__ == "__main__":
    sys.exit(main())
