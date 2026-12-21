#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""mutate.py: whether a tool's tests see its rules. Each rule is taken out alone, in a copy, and the tests must fail.

    mutate.py verdict.py tests/verdict_test.py [--jobs 6] [--test NAME ..]

A rule: a fault put on a list, a `raise`, a `return` inside an `if`, an `if` (never true), one side of an `or` or `and`. The rules whose loss no
test sees are printed with their lines; the exit code is 1 when there is one.
"""
import argparse
import ast
import concurrent.futures
import pathlib
import shutil
import subprocess
import sys
import tempfile

FLEET = pathlib.Path(__file__).resolve().parents[1]


def changes(source):
    """[(line, what, source without that rule)]"""
    out, count = [], len(list(ast.walk(ast.parse(source))))
    for n in range(count):
        tree = ast.parse(source)
        nodes = list(ast.walk(tree))
        node = nodes[n]
        said = []
        for parent in nodes:
            for field in ("body", "orelse", "finalbody"):
                lines = getattr(parent, field, None)
                if not isinstance(lines, list) or node not in lines:
                    continue
                call = node.value if isinstance(node, ast.Expr) and isinstance(node.value, ast.Call) else None
                if (isinstance(node, (ast.Raise, ast.AugAssign)) or (isinstance(node, ast.Return) and isinstance(parent, ast.If))
                        or (call and getattr(call.func, "attr", "") == "append")):
                    lines[lines.index(node)] = ast.copy_location(ast.Pass(), node)
                    said = ["without: " + ast.unparse(node)]
        if not said and isinstance(node, ast.If):
            said = ["never: if " + ast.unparse(node.test)]
            node.test = ast.copy_location(ast.Constant(False), node.test)
        if said:
            out.append((node.lineno, said[0], ast.unparse(tree)))
        if isinstance(node, ast.BoolOp):
            for i in range(len(node.values)):
                again = ast.parse(source)
                other = list(ast.walk(again))[n]
                gone = other.values.pop(i)
                out.append((node.lineno, "without %s %s" % ("or" if isinstance(node.op, ast.Or) else "and", ast.unparse(gone)), ast.unparse(again)))
    return out


def seen(args):
    tool, tests, names, (line, what, source) = args
    with tempfile.TemporaryDirectory(prefix="mutate-", ignore_cleanup_errors=True) as folder:
        copy = pathlib.Path(folder) / "tools"
        shutil.copytree(FLEET, copy / "fleet", ignore=shutil.ignore_patterns("__pycache__"))
        shutil.copytree(FLEET.parent / "gate", copy / "gate", ignore=shutil.ignore_patterns("__pycache__", "tests"))
        (copy / "fleet" / tool).write_text(source, encoding="utf-8")
        try:
            r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(copy / "fleet" / tests), "-f", *names], capture_output=True, timeout=300)
            return line, what, r.returncode != 0
        except subprocess.TimeoutExpired:
            return line, what, True


def main():
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    p.add_argument("tool")
    p.add_argument("tests")
    p.add_argument("--jobs", type=int, default=6)
    p.add_argument("--test", nargs="*", default=[])
    args = p.parse_args()
    source = (FLEET / args.tool).read_text(encoding="utf-8")
    if seen((args.tool, args.tests, args.test, (0, "", ast.unparse(ast.parse(source)))))[2]:
        print("mutate: the tests fail on the tool as it is")
        return 2
    work = [(args.tool, args.tests, args.test, c) for c in changes(source)]
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        rows = sorted(pool.map(seen, work))
    missed = [r for r in rows if not r[2]]
    for line, what, _ in missed:
        print("%s:%d %s" % (args.tool, line, " ".join(what.split())[:170]))
    print("mutate: %s: %d of %d lost rules were seen by the tests" % (args.tool, len(rows) - len(missed), len(rows)))
    return 1 if missed else 0


if __name__ == "__main__":
    sys.exit(main())
