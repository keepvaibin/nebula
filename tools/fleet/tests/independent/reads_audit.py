"""reads_audit.py: runs every unit test of a finished build and compares the files each one really opened with what route.py would choose.

    python -X utf8 -I reads_audit.py trace   --graph COPIES --build FOLDER --source TREE --work PRIVATE --out reads.tsv [--jobs N] [--only NAME ..]
    python -X utf8 -I reads_audit.py compare --graph COPIES --build FOLDER --source TREE --tree CHECKOUT_WITH_ROUTE --reads reads.tsv

COPIES holds copies of the build's build.ninja, .ninja_deps and ctest.txt (selection_audit.py); TREE is the source tree it was configured from.
`trace` copies each test's programs to PRIVATE and runs them there under run_reads.py, with folders of their own for what they write. Tests that Python runs
are left out: route.py always chooses them, and Python would write its byte cache into TREE. One line of reads.tsv: test, file of TREE.
`compare` asks route.py of CHECKOUT for the choice of each file alone, with the state "every test passed" and no control. No ninja and no ctest is
started: what they would say is read from the copies. A test that opened a file and is not chosen for it is MISSED; exit 1 when there is one."""
import argparse
import collections
import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time
import types

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import graph  # noqa: E402
import run_reads  # noqa: E402

WORD = re.compile(r'\[=\[(.*?)\]=\]|"((?:[^"\\]|\\.)*)"|(\S+)')


def tests_of(copies):
    """[{name, command, properties}] as ctest --show-only=json-v1 says them, from the copied CTestTestfile.cmake texts."""
    text = (pathlib.Path(copies) / "ctest.txt").read_text(encoding="utf-8", errors="replace")
    out = []
    for m in re.finditer(r'^add_test\((?:\[=\[|")?([^\]"\s]+)(?:\]=\]|")?\s+(.*)\)$', text, re.M):
        row = {"name": m[1], "command": [re.sub(r"\\(.)", r"\1", a or b or c) for a, b, c in WORD.findall(m[2])], "properties": []}
        said = re.search(r'^set_tests_properties\((?:\[=\[|")?' + re.escape(m[1]) + r'(?:\]=\]|")?\s+PROPERTIES\s+(.*)\)$', text, re.M)
        words = [a or b or c for a, b, c in WORD.findall(said[1])] if said else []
        for name, value in zip(words, words[1:]):
            if name in ("WORKING_DIRECTORY", "ENVIRONMENT"):
                value = re.sub(r"\\(.)", r"\1", value)
                row["properties"].append({"name": name, "value": re.split(r"(?<!\\);", value) if name == "ENVIRONMENT" else value})
        out.append(row)
    return out


def one_run(job):
    name, command, folder, more, build, source, seconds = job
    folder = pathlib.Path(folder)
    (folder / "tmp").mkdir(parents=True, exist_ok=True)
    env = {k: v for k, v in os.environ.items() if k not in ("GIT_DIR", "GIT_WORK_TREE")}
    env.update(TEMP=str(folder / "tmp"), TMP=str(folder / "tmp"), PATH=build + ";" + env["PATH"])
    env.update(line.split("=", 1) for line in more if "=" in line)
    began = time.time()
    with open(folder / "out.txt", "wb") as out:
        code, found = run_reads.trace(command, cwd=folder, env=env, seconds=seconds, output=out)
    under = source.lower().rstrip("/") + "/"
    files = set()
    for path in found:
        whole = os.path.normpath(path).replace("\\", "/")
        if whole.lower().startswith(under) and os.path.isfile(whole):
            files.add(whole[len(under):])
    return name, code, sorted(files), round(time.time() - began, 1)


def trace(args):
    build, work = args.build.replace("\\", "/").rstrip("/"), pathlib.Path(args.work).resolve()
    (work / "bin").mkdir(parents=True, exist_ok=True)
    jobs, left = [], []
    for t in tests_of(args.graph):
        if args.only and t["name"] not in args.only:
            continue
        if re.search(r"python[\d.]*(\.exe)?$", t["command"][0], re.I):
            left.append(t["name"])
            continue
        command = []
        for i, word in enumerate(t["command"]):
            path = pathlib.Path(word)
            if path.is_file() and word.replace("\\", "/").lower().startswith(build.lower() + "/") and (i == 0 or path.suffix.lower() == ".exe"):
                shutil.copy2(path, work / "bin" / path.name)
                word = str(work / "bin" / path.name)
            elif i and command[-1] in ("-Fo", "-o"):
                word = str(work / ("made-" + t["name"]))
            command.append(word)
        more = next((p["value"] for p in t["properties"] if p["name"] == "ENVIRONMENT"), [])
        jobs.append((t["name"], command, str(work / "run" / t["name"]), more, build, args.source.replace("\\", "/"), args.seconds))
    with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
        rows = list(pool.map(one_run, jobs))
    with open(args.out, "w", encoding="utf-8", newline="\n") as f:
        f.writelines("%s\t%s\n" % (name, path) for name, _, files, _ in rows for path in files)
    bad = [(name, code) for name, code, _, _ in rows if code != 0]
    print("%d tests ran, %d left out (Python), %d opened a file of the tree, %d pairs" % (len(rows), len(left), sum(bool(r[2]) for r in rows), sum(len(r[2]) for r in rows)))
    for name, code in bad:
        print("  ended with %s: %s (what it would have opened after that is not known)" % (code, name))
    return 0


def route_build(args):
    """(route.py of args.tree, its Build of args.build), ninja and ctest answered from the copies."""
    sys.path.insert(0, str(pathlib.Path(args.tree).resolve() / "tools" / "fleet"))
    import route
    logged, tests = graph.read_deps(pathlib.Path(args.graph) / ".ninja_deps"), tests_of(args.graph)

    def run(command, **_):
        if "deps" in command:
            return types.SimpleNamespace(returncode=0, stdout="".join("%s: #deps %d, deps mtime 1 (VALID)\n%s\n" % (o, len(v), "".join("    %s\n" % p for p in v)) for o, v in logged.items()))
        if "--show-only=json-v1" in command:
            return types.SimpleNamespace(returncode=0, stdout=json.dumps({"tests": tests}))
        if command[0] == "git" and {"diff", "ls-files"} & set(command):
            return types.SimpleNamespace(returncode=0, stdout="")           # no source has changed since the trace
        raise AssertionError("route.py would start %s" % command)
    route.subprocess, route.CONTROLS = types.SimpleNamespace(run=run, STDOUT=subprocess.STDOUT, CalledProcessError=subprocess.CalledProcessError), 0
    return route, route.Build(args.build)


def compare(args):
    route, build = route_build(args)
    state = {"tests": {n: {"state": "pass", "at": 1} for n in build.tests}}
    readers = collections.defaultdict(set)
    for line in pathlib.Path(args.reads).read_text(encoding="utf-8").splitlines():
        test, path = line.split("\t")
        readers[path].add(test)
    if not readers:
        print("no test opened any file: there is nothing to compare")
        return 1
    missed, all_of = [], 0
    for path, tests in sorted(readers.items()):
        made = route.plan(build, [path], state, wide=[], **({"opened": {}} if args.without_table else {}))
        all_of += bool(made["everything"])
        missed += [(test, path) for test in sorted(tests - set(made["tests"]))]
    print("%d files, %d pairs of test and file, %d files choose everything, %d MISSED" % (len(readers), sum(map(len, readers.values())), all_of, len(missed)))
    for test, path in missed:
        print("  MISSED %s reads %s" % (test, path))
    return 1 if missed else 0


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="what", required=True)
    for name in ("trace", "compare"):
        s = sub.add_parser(name)
        for word in ("--graph", "--build", "--source"):
            s.add_argument(word, required=True)
        if name == "trace":
            s.add_argument("--work", required=True)
            s.add_argument("--out", required=True)
            s.add_argument("--jobs", type=int, default=8)
            s.add_argument("--seconds", type=float, default=600)
            s.add_argument("--only", nargs="+")
        else:
            s.add_argument("--tree", required=True)
            s.add_argument("--reads", required=True)
            s.add_argument("--without-table", action="store_true", help="route.py without its own reads.tsv. That table was made by this trace, so with it the answer is 0 by construction")
    args = p.parse_args()
    return trace(args) if args.what == "trace" else compare(args)


if __name__ == "__main__":
    sys.exit(main())
