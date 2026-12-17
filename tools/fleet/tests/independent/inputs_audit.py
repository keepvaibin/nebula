"""inputs_audit.py: what a build step reads and does not tell ninja, so that a change of it leaves the old output in place.

    python -X utf8 -I tools/fleet/tests/independent/inputs_audit.py --tree TREE --build FOLDER [--source PATH] [--json OUT]

For every build statement that starts a Python program of the tree: the program, every module of the tree it imports, followed to the end, and
every data file of the tree these name in a string (by reading the source, nothing is started), against the statement's own inputs. One that is not among them is HIDDEN: after a change of it
ninja says `no work to do` and the old generated file, shader or check result is used as if it were new.
A program may also tell ninja itself, in a depfile: that is read from the folder's header log, so a statement with a depfile that this
folder has never built cannot be judged and is named as such. (The first use of this program, on a folder that had never made the game's type
table, called two of its inputs hidden. They are in the depfile.)
FOLDER is as selection_audit.py takes it. Exit 1 when anything is hidden, 2 when nothing is and a statement could not be judged.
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
# (program, file): why a change of the file needs no new run of that program. Each was read by hand; a name in a string is not yet a read.
REVIEWED = {
    ("tools/lumacore/instrument.py", "tools/lumacore/needs.json"): "gen_types.py's merge reads it, not the pass over one unit",
    ("tools/lumacore/instrument.py", "tools/lumacore/guarantees.json"): "gen_types.py's merge reads it, not the pass over one unit",
    ("tools/lumacore/compare_types.py", "tools/lumacore/needs.json"): "it compares luma_types.json, which is made again and is an input",
    ("tools/lumacore/compare_types.py", "tools/lumacore/guarantees.json"): "it compares luma_types.json, which is made again and is an input",
    ("tools/lumacore/compare_types.py", "tools/lumacore/instrument.py"): "imported by gen_types.py for its pass, which compare_types.py does not run",
}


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
    rows, known, unknown = {}, {}, 0
    silent = {id(e) for e in g.silent}
    logged = {g.key(o): reads for o, reads in g.logged.items()}
    for i, e in enumerate(g.edges):
        if ".py" not in e.command:
            continue
        if id(e) in silent:
            unknown += 1
            continue
        ins = {g.key(p) for p in e.ins} | {g.key(p) for o in e.outs for p in logged.get(g.key(o), ())}
        for word in re.findall(r"[A-Za-z]:[/\\][^\"\s]+?\.py\b", e.command):
            script = low.get(g.key(word))
            if script is None:
                continue
            if script not in known:
                code = {script} | imports(script, tree)
                known[script] = {p for p in code | {d for c in code for d in data_files(c, tree)} if p.relative_to(tree).as_posix() not in TEST_ONLY}
            for needed in known[script]:
                rel = needed.relative_to(tree).as_posix()
                if g.of_source(rel) not in ins and (script.relative_to(tree).as_posix(), rel) not in REVIEWED:
                    row = rows.setdefault((script.relative_to(tree).as_posix(), rel), {"program": script.relative_to(tree).as_posix(), "hidden": rel,
                                                                                      "statements": 0, "example": e.outs[0]})
                    row["statements"] += 1
    return sorted(rows.values(), key=lambda r: (-r["statements"], r["hidden"])), len(known), unknown


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--tree", default=str(pathlib.Path(__file__).resolve().parents[4]))
    p.add_argument("--build", required=True)
    p.add_argument("--source")
    p.add_argument("--json")
    a = p.parse_args()
    rows, programs, unknown = audit(a.tree, a.build, a.source or a.tree)
    print("%d Python programs are started by the build; %d hidden inputs; %d statements cannot be judged (never built in this folder)"
          % (programs, len(rows), unknown))
    for r in rows:
        print("HIDDEN %-42s read by %-42s in %4d statements, as %s" % (r["hidden"], r["program"], r["statements"], r["example"][-90:]))
    if a.json:
        pathlib.Path(a.json).write_text(json.dumps({"schema": "nebula-hidden-inputs/1", "rows": rows, "not_judged": unknown}, indent=1) + "\n", encoding="utf-8", newline="\n")
    return 1 if rows else 2 if unknown else 0


if __name__ == "__main__":
    sys.exit(main())
