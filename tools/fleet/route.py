#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""route.py: which tests a change can break, asked of the build itself, and the edit loop that builds and runs just those.

    route.py plan  --build FOLDER [--base REF | --files PATH ..] [--cases MANIFEST.json] [--json]
    route.py cycle --build FOLDER [--base REF | --files PATH ..] [--full] [--jobs N] [--out FOLDER]

A test is chosen when
  - the build would make its program again for a changed file: ninja's statements, and the headers its compiler listed at the last build;
  - it reads a changed file when it runs: a path on its command line, or one that its program holds (a folder stands for all in it);
  - it reads the whole tree (a check given the tree's root, or a Python program of the tree);
  - it did not pass when it last ran here, or never ran here;
  - it is one of CONTROLS tests that ran longest ago. So every test runs again in turn, whatever is changed.
Everything is chosen when a changed file is a build description, when neither the build nor tools/gate/scope.tsv knows it, or when
tools/fleet/wide.tsv names it: a path whose narrow choice once missed a failure that the whole set found. Its line stays until the
reason is mended.

`cycle` plans, compiles the changed sources wherever they are used, builds the chosen test programs with the build folder's own ninja, plans again (a new header is known only now), runs the tests and
judges CTest's report against the chosen names (verdict.py). It ends with 0 only when every one ran and passed. It starts no game and
takes no machine: a focused answer in seconds. It is no release evidence. `--full` runs every test and then says which failures the
narrow choice would have missed: that is the shadow run, and a miss is written to wide.tsv.

The groups of checks with a game, from tools/gate/scope.tsv, and the cases of a manifest whose `inputs` match are named in the plan for
fleet.py. A change of a tool that reaches a shipped program adds the groups of a program change, which scope.tsv alone does not say.
"""
import argparse
import collections
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path[:0] = [str(HERE), str(HERE.parent / "gate")]
import background  # noqa: E402
import scope  # noqa: E402
import verdict  # noqa: E402
import winproc  # noqa: E402

WIDE = HERE / "wide.tsv"
CONTROLS = 3
LIMIT = 120        # seconds for one test; the slowest takes 43 s beside others
AGAIN = 10         # so many failures are played again alone; more are no accident of the load
READS = pathlib.Path(__file__).with_name("reads.tsv")
SHIPPED = re.compile(r"(^|/)(Nebula\w*|smg_game\w*|nebula_import)\.(exe|dll)$", re.I)
BUILT_GROUPS = ("build", "unit", "start", "pictures")       # what scope.tsv gives a change of the engine
SHADER = (".hlsl", ".hlsli", ".glsl", ".comp", ".metal", ".inl")
INCLUDE = re.compile(r'^\s*#\s*include\s+"([^"]+)"', re.M)
SCRATCH = "route-state.json"


def slashes(path):
    return str(path).replace("\\", "/")


def joined(folder, path):
    """One name for one file: whole, with `/`, in small letters, `..` gone."""
    path = slashes(path)
    whole = path if re.match(r"([A-Za-z]:)?/", path) else folder + "/" + path
    return os.path.normpath(whole).replace("\\", "/").lower()


def words(text):
    """The paths of a ninja line: `$ `, `$:` and `$$` stand for the second sign, a bare blank parts two paths."""
    return [re.sub(r"\$(.)", r"\1", w) for w in re.findall(r"(?:\$.|[^\s$])+", text)]


class Build:
    """What one build folder reads and makes."""

    def __init__(self, folder):
        self.folder = slashes(pathlib.Path(folder).resolve())
        cache = pathlib.Path(folder, "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
        self.ninja = re.search(r"^CMAKE_MAKE_PROGRAM:\w+=(.*)$", cache, re.M)[1].strip()        # another version would delete the folder's log
        self.tree = slashes(re.search(r"^CMAKE_HOME_DIRECTORY:\w+=(.*)$", cache, re.M)[1].strip())
        self.makes, self.readers, compiled = {}, collections.defaultdict(set), set()
        self.names = {}
        text = pathlib.Path(folder, "build.ninja").read_text(encoding="utf-8", errors="replace").replace("$\r\n", "").replace("$\n", "")
        for outs, rule, ins in re.findall(r"^build ((?:\$.|[^$:\n])+): (\S+)(.*)$", text, re.M):
            outs = [w for w in words(outs) if w != "|"]
            keys = [joined(self.folder, o) for o in outs]
            self.names.update(zip(keys, outs))
            if rule.startswith(("CXX_COMPILER", "C_COMPILER")):
                compiled.add(keys[0])
            for path in words(ins.split(" || ")[0]):        # what comes after `||` only orders, it makes nothing again
                if path != "|":
                    self.readers[joined(self.folder, path)].update(keys)
        self.read_headers()
        self.tests = self.read_tests()
        programs = {joined(self.folder, w) for command, _ in self.tests.values() for w in command} | {k for k, n in self.names.items() if SHIPPED.search(n)}
        # Never built here, and part of a program that counts: nobody knows its headers.
        self.unknown = {o for o in compiled - self.logged if self.reach([o]) & programs}

    def read_headers(self):
        self.logged = set()
        out = ""
        for line in subprocess.run([self.ninja, "-C", self.folder, "-t", "deps"], capture_output=True, text=True, encoding="utf-8",
                                   errors="replace", check=True).stdout.splitlines():
            if line.startswith("    "):
                self.readers[joined(self.folder, line.strip())].add(out)
            elif ": #deps" in line:
                out = joined(self.folder, line.split(": #deps")[0])
                self.logged.add(out)

    def read_tests(self):
        """{name: [command, whether it runs in the tree]} of every CTestTestfile.cmake of the folder."""
        out = {}
        shown = subprocess.run([self.ctest(), "--test-dir", self.folder, "--show-only=json-v1"], capture_output=True, text=True, encoding="utf-8",
                               check=True).stdout
        for t in json.loads(shown)["tests"]:
            where = next((p["value"] for p in t.get("properties", []) if p["name"] == "WORKING_DIRECTORY"), self.folder)
            out[t["name"]] = (t.get("command", []), not joined(where, ".").startswith(self.folder.lower()))
        return out

    def ctest(self):
        cache = pathlib.Path(self.folder, "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
        return re.search(r"^CMAKE_CTEST_COMMAND:\w+=(.*)$", cache, re.M)[1].strip()

    def environment(self, state):
        """What Visual Studio's own script sets for this folder's compiler, asked once and kept."""
        cache = pathlib.Path(self.folder, "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
        compiler = re.search(r"^CMAKE_CXX_COMPILER:\w+=(.*/VC)/Tools/MSVC/.*$", cache, re.M)
        if not compiler:
            return None
        script = compiler[1] + "/Auxiliary/Build/vcvars64.bat"
        if state.get("environment", {}).get("script") != script:
            said = subprocess.run('cmd.exe /d /s /c ""%s" >nul && set"' % script.replace("/", "\\"), capture_output=True, text=True, check=True).stdout
            found = dict(line.split("=", 1) for line in said.splitlines() if "=" in line)
            state["environment"] = {"script": script, "set": {k: found[k] for k in found if k.upper() in ("PATH", "INCLUDE", "LIB", "LIBPATH")}}
        return {**os.environ, **state["environment"]["set"]}

    def made_by(self, files):
        """Every output ninja makes again for these files of the tree (whole names)."""
        return self.reach([joined(self.tree, f) for f in files])

    def reach(self, keys):
        seen, todo = set(), list(keys)
        while todo:
            for out in self.readers.get(todo.pop(), ()):
                if out not in seen:
                    seen.add(out)
                    todo.append(out)
        return seen

    def held(self, program, kept):
        """The paths that a program holds in its bytes: of the tree as they stand there, of the build folder with `>` before them. `kept`
        remembers them by the program's size and time."""
        if not os.path.isfile(program):
            return None
        at = os.stat(program)
        mark = [at.st_size, at.st_mtime_ns]
        old = kept.get(program)
        if old and old[0] == mark:
            return old[1]
        data = pathlib.Path(program).read_bytes()
        found = set()
        for root, sign, step in ((r.encode(), sign, step) for r, sign in ((self.tree, ""), (self.folder, ">")) for step in (1, 2)):
            for spelled in {root, root.replace(b"/", b"\\")}:
                spelled = spelled if step == 1 else b"".join(bytes([c, 0]) for c in spelled)
                at = data.find(spelled)
                while at >= 0:
                    end = at + len(spelled)
                    raw = data[end:end + 600 * step][::step]
                    path = slashes(re.match(rb"[^\x00-\x1f\x7f-\xff\"<>|*?]*", raw)[0].decode("ascii")).strip("/")
                    found.add(sign + (slashes(os.path.normpath(path)) if "/../" in path else path))
                    at = data.find(spelled, end)
        kept[program] = [mark, sorted(found)]
        return kept[program][1]

    def read_at_run(self, name, kept):
        """What a test reads when it runs: (the whole tree?, [files and folders of it], [what the build makes: its programs and the libraries
        they name])."""
        command, in_tree = self.tests[name]
        made = [joined(self.folder, w) for w in command if joined(self.folder, w) in self.names]
        if in_tree or not command:
            return True, [], made
        paths, tree = [], self.tree.lower() + "/"
        for i, word in enumerate(command):
            for part in re.split(r"(?:^[-/]\w*=?|=|;)(?=[A-Za-z]:[/\\])", word):
                whole = joined(self.folder, part) if re.match(r"[A-Za-z]:[/\\]|/", part) else ""
                if whole + "/" == tree:
                    return True, [], made
                if whole.startswith(tree):
                    if whole.endswith(".py"):
                        return True, [], made         # it reads what it likes, by its own place in the tree
                    paths.append(whole[len(tree):])
            for path in self.held(word, kept) or () if joined(self.folder, word).startswith(self.folder.lower() + "/") else ():
                if path.startswith(">"):
                    made += [k for k in [joined(self.folder, path[1:])] if k in self.names and k not in made]
                elif not path:
                    return True, [], made
                else:
                    paths.append(path.lower())
        return False, paths, made


def touches(changed, path, tree):
    """Whether a changed file (small letters) is what a test reads under `path`: the file, what is in the folder, or for a shader its whole folder and
    whatever it includes from elsewhere."""
    whole = pathlib.Path(tree, path)
    if changed == path or whole.is_dir():
        return changed == path or changed.startswith(path.rstrip("/") + "/")
    if not path.endswith(SHADER):
        return False
    seen, todo = set(), [path]
    while todo:
        one = todo.pop()
        folder = one.rpartition("/")[0]
        if changed == one or (changed.rpartition("/")[0] == folder and not changed.endswith((".c", ".cpp"))):
            return True
        if one in seen:
            continue
        seen.add(one)
        try:
            text = pathlib.Path(tree, one).read_text(encoding="utf-8", errors="replace")
        except OSError:
            continue
        for name in INCLUDE.findall(text):
            todo.append(os.path.normpath(folder + "/" + name).replace("\\", "/").lower())
    return False


def wide_lines(path=WIDE):
    """[(pattern, why)] of wide.tsv."""
    try:
        return [tuple(line.split("\t", 1)) for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")]
    except OSError:
        return []


def traced(path=READS):
    """{file in small letters: {tests that opened it when they were traced}} of reads.tsv. A test may put a path together while it runs, and no
    reading of its program shows that."""
    out = collections.defaultdict(set)
    for name, file in wide_lines(path):
        out[file.lower()].add(name)
    return out


def traced_at(path=READS):
    """The commit on which reads.tsv was traced ("" when it does not say)."""
    found = re.search(r"^# traced at ([0-9a-f]{40})$", pathlib.Path(path).read_text(encoding="utf-8"), re.M) if pathlib.Path(path).is_file() else None
    return found.group(1) if found else ""


def untraced(build, reads, commit):
    """The tests with a source of their own that is not as it was when reads.tsv was traced: what they open now is not in it (A4-72). A source
    is a test's own when one or two tests are built from it."""
    if not commit:
        return []
    try:
        moved = [f for f in changed_files(build.tree, commit) if f.endswith((".c", ".cpp", ".cc"))]
    except subprocess.CalledProcessError:
        return sorted(reads)            # a tree without that commit cannot say which changed: any may have
    out = set()
    for f in moved:
        made = build.made_by([f])
        users = {name for name, (_, _, programs) in reads.items() if made & set(programs)} if made else set()
        out |= users if len(users) <= 2 else set()
    return sorted(out)


def plan(build, files, state, cases=(), wide=None, opened=None):
    """What to build and run for these changed files (paths of the tree)."""
    files = sorted({slashes(f) for f in files})
    table, why, all_of = scope.read_table(), collections.defaultdict(set), []
    description = joined(build.folder, "build.ninja")
    groups, shipped, reached_any = set(), False, set()
    known = scope.plan_for(files, table)
    kept = state.setdefault("held", {})
    reads = {name: build.read_at_run(name, kept) for name in build.tests}
    for f in files:
        made = build.made_by([f])
        if made:
            reached_any.add(f)
        if description in made:
            all_of.append("%s describes the build" % f)
        shipped = shipped or any(SHIPPED.search(build.names.get(m, "")) for m in made)
        for name, (_, _, programs) in reads.items():
            if made & set(programs):
                why[name].add("built from " + f)
        all_of += ["%s: %s" % (f, reason) for pattern, reason in (wide_lines() if wide is None else wide) if scope.path_matches(f, pattern)]
    opened = traced() if opened is None else opened
    for f in files:
        for name in opened.get(f.lower(), set()) & set(build.tests):
            why[name].add("reads " + f)
            reached_any.add(f)
    for name, (whole, paths, _) in reads.items():
        if whole:
            why[name].add("reads the tree")
        for f in files:
            if any(touches(f.lower(), p, build.tree) for p in paths):
                why[name].add("reads " + f)
                reached_any.add(f)
    for f in files:
        if f not in reached_any:
            one = scope.plan_for([f], table)
            if one.full:
                all_of.append("%s: nothing here knows it" % f)
            elif "unit" in one.groups or ("build" in one.groups and not f.startswith("tests/")):
                # A game test's own file has `build` for the game it plays on; the unit tests that open one are in reads.tsv.
                all_of.append("%s: the build does not read it and scope.tsv says it counts" % f)
    if build.unknown and files:
        all_of.append("%d objects were never built here, %s .." % (len(build.unknown), sorted(build.unknown)[0].rpartition("/")[2]))
    tests = state.setdefault("tests", {})
    for name in build.tests:
        last = tests.get(name)
        if not last or last["state"] != "pass":
            why[name].add("never ran here" if not last else "failed here last")
    for name in sorted(set(build.tests) - set(why), key=lambda n: (tests[n]["at"], n))[:CONTROLS]:
        why[name].add("control")
    if all_of:
        for name in build.tests:
            why[name].add("everything")
    groups = {"full"} if known.full else set(known.groups)
    if shipped and not known.full:
        groups |= set(BUILT_GROUPS)
    chosen = [c["id"] for c in cases if all_of or not c.get("inputs") or any(scope.path_matches(f, g) for f in files for g in c["inputs"])]
    programs = sorted({build.names[p] for n in why for p in reads[n][2]})
    # A changed source is compiled wherever it is used, though no test links it: the game's own program is not linked by this loop.
    programs = sorted({*programs, *(build.names[o] for f in files for o in build.readers.get(joined(build.tree, f), ())
                                    if f.endswith((".c", ".cpp", ".cc")) and o.endswith(".obj") and o not in build.unknown)})
    return {"schema": "nebula-route/1", "files": files, "everything": all_of, "tests": {n: sorted(why[n]) for n in sorted(why)}, "of": len(build.tests),
            "untraced": untraced(build, reads, traced_at()), "build": programs, "shipped": shipped, "groups": sorted(groups), "cases": chosen}


def changed_files(tree, base):
    def git(*a):
        return subprocess.run(["git", "-C", tree, *a], capture_output=True, text=True, encoding="utf-8", check=True).stdout.split("\0")
    names = git("diff", "--name-only", "--no-renames", "-z", base) + git("ls-files", "--others", "--exclude-standard", "-z")
    return [n for n in names if n]


def now_in(tree):
    """(the commit, {changed or new file: hash of its content}) of a tree."""
    commit = subprocess.run(["git", "-C", tree, "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
    return commit, {f: file_hash(tree, f) for f in (changed_files(tree, "HEAD") if commit else [])}


def file_hash(tree, name):
    try:
        return verdict.sha(pathlib.Path(tree, name))
    except OSError:
        return None


def since(tree, seen):
    """The files that differ from what the last whole cycle of this build folder saw, however they came to: an edit that was committed or taken
    back since has changed the programs as any other."""
    if not seen or not seen.get("commit"):
        return []
    try:
        moved = changed_files(tree, seen["commit"])
    except subprocess.CalledProcessError:
        return ["CMakeLists.txt"]       # that commit is gone: nobody can say
    return sorted({f for f in moved if seen["files"].get(f, "") != file_hash(tree, f)} | {f for f, h in seen["files"].items() if h != file_hash(tree, f)})


def asked(build, args, state):
    """The files a call is about: what it names, or what differs from its base; and what moved since the last whole cycle here."""
    return sorted({*(args.files if args.files is not None else changed_files(build.tree, args.base)), *since(build.tree, state.get("seen"))})


def load_state(folder):
    try:
        return json.loads(pathlib.Path(folder, SCRATCH).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return {}


def run_tests(build, names, out, jobs, state, name="ctest"):
    """{test: why it is not good} of these tests, from CTest's report and from nothing CTest prints."""
    report, listed = out / (name + ".xml"), out / (name + "-tests.txt")
    report.unlink(missing_ok=True)
    listed.write_text("\n".join(names) + "\n", encoding="utf-8", newline="\n")
    # Temporary files beside the build: the tests of settings and saves flush each file to the disk, and the system's drive takes six times as long.
    temp = out / "temp"
    temp.mkdir(exist_ok=True)
    where = {**os.environ, "TEMP": str(temp.resolve()), "TMP": str(temp.resolve())}
    with open(out / (name + ".log"), "wb") as log:
        subprocess.run(background.wrap([build.ctest(), "--test-dir", build.folder, "--tests-from-file", str(listed), "-j", str(jobs), "--timeout", str(LIMIT),
                        "--output-on-failure", "--no-tests=error", "--output-junit", str(report.resolve())]), stdout=log, stderr=subprocess.STDOUT,
                       env=where)
    shutil.rmtree(temp, ignore_errors=True)
    try:
        bad = verdict.ctest_faults(report, names)
    except verdict.Bad as e:
        bad = {n: str(e) for n in names}
    now = time.time()
    for n in names:
        state["tests"][n] = {"state": "fail" if n in bad or "(all)" in bad else "pass", "at": now}
    return bad


def cycle(args):
    began = time.perf_counter()
    marks = {}

    def mark(name):
        marks[name] = round(time.perf_counter() - began, 3)
    build, state = Build(args.build), load_state(args.build)
    out = pathlib.Path(args.out or pathlib.Path(args.build, "route", time.strftime("%Y%m%d-%H%M%S-") + str(os.getpid())))
    out.mkdir(parents=True, exist_ok=True)
    seen = now_in(build.tree)
    files, opened = asked(build, args, state), {} if getattr(args, "without_traces", False) else None
    first = plan(build, files, state, opened=opened)
    mark("planned")
    targets = [] if args.full or first["everything"] else first["build"]
    environment = build.environment(state)

    def make(names, how):
        with open(out / "build.log", how) as log:
            return subprocess.run([build.ninja, "-C", build.folder, "-k", "0", *names], stdout=log, stderr=subprocess.STDOUT, env=environment).returncode
    code = make(targets, "wb")
    mark("built")
    done = {"schema": "nebula-cycle/1", "files": files, "full": args.full, "build_exit": code, "of": len(build.tests), "missed": []}
    if code == 0:
        build = Build(args.build)
        second = plan(build, files, state, opened=opened)
        more = sorted(set(second["build"]) - set(first["build"]))
        if more and targets:
            code = done["build_exit"] = make(more, "ab")
        mark("planned_again")
        chosen = sorted(set(second["tests"]) | (set(first["tests"]) & set(build.tests)))
        names = sorted(build.tests) if args.full else chosen
        bad = run_tests(build, names, out, args.jobs, state) if code == 0 else {}
        mark("tested")
        if code == 0:       # else these edits are still to be judged, also when they are committed before the next cycle
            state["seen"] = {"commit": seen[0], "files": seen[1]}
        # A test that fails beside others and passes alone (a race, a time it judges, a file it shares) is played again, one at a time, to tell it
        # from a plain failure. It is no pass: the cycle is UNSTABLE, red, and the state keeps it as failed, so it is chosen until it passes
        # beside others. Only a plain failure counts as a miss of the narrow choice.
        unstable = []
        if bad and args.jobs > 1 and "(all)" not in bad and len(bad) <= AGAIN:
            kept = {n: state["tests"][n] for n in bad}
            alone = run_tests(build, sorted(bad), out, 1, state, "alone")
            unstable = sorted(set(bad) - set(alone)) if "(all)" not in alone else []
            state["tests"].update(kept)
            bad = {n: why for n, why in bad.items() if n not in unstable}
            mark("alone")
        done.update(chosen=len(chosen), ran=len(names), failed=bad, unstable=unstable, everything=second["everything"], groups=second["groups"])
        done["shipped_not_linked"] = bool(second["shipped"] and targets)
        # Chosen for want of a record or as a control is no finding of the narrow choice.
        done["missed"] = sorted(n for n in bad if not set(second["tests"].get(n, ())) - {"never ran here", "control"}) if args.full else []
        state["held"] = {k: v for k, v in state["held"].items() if os.path.exists(k)}
        verdict.write(pathlib.Path(args.build, SCRATCH), state)
        if done["missed"] and files:
            with open(args.wide, "a", encoding="utf-8", newline="\n") as f:
                f.writelines("%s\tmissed %s on %s\n" % (name, ", ".join(done["missed"])[:300], time.strftime("%Y-%m-%d")) for name in files)
    done["seconds"], done["passed"] = marks, code == 0 and not done.get("failed") and not done.get("unstable")
    verdict.write(out / "cycle.json", done)
    if code:
        tail = (out / "build.log").read_text(encoding="utf-8", errors="replace").splitlines()
        print("\n".join([line for line in tail if "error" in line.lower() or line.startswith("FAILED")][:12]))
    for name, reason in sorted((done.get("failed") or {}).items()):
        print("route: FAILED %s: %s" % (name, reason))
    for name in done.get("unstable", ()):
        print("route: UNSTABLE %s: it failed beside others and passed alone: red until it passes beside others" % name)
    for name in done["missed"]:
        print("route: MISSED by the narrow choice: %s" % name)
    print("route: %s, %s of %d tests, %s in %.1f s: %s" % ("PASS" if done["passed"] else "BUILD FAILED" if code else
                                                       "FAIL" if done.get("failed") else "UNSTABLE", done.get("ran", 0), done["of"],
                                                       ", ".join("%s %.1f" % m for m in marks.items()), time.perf_counter() - began, out))
    return 0 if done["passed"] else 1


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    for name in ("plan", "cycle"):
        s = sub.add_parser(name)
        s.add_argument("--build", required=True)
        s.add_argument("--base", default="HEAD")
        s.add_argument("--files", nargs="+")
        if name == "plan":
            s.add_argument("--cases")
            s.add_argument("--json", action="store_true")
        else:
            s.add_argument("--full", action="store_true")
            s.add_argument("--without-traces", action="store_true")
            s.add_argument("--jobs", type=int, default=8)
            s.add_argument("--out")
            s.add_argument("--wide", default=str(WIDE))
    args = p.parse_args(argv)
    if args.what == "cycle":
        return cycle(args)
    build, state = Build(args.build), load_state(args.build)
    cases = verdict.load(args.cases)["cases"] if args.cases else []
    made = plan(build, asked(build, args, state), state, cases)
    if args.json:
        print(json.dumps(made, indent=1))
        return 0
    for reason in made["everything"]:
        print("everything: " + reason)
    for name, why in made["tests"].items() if not made["everything"] else ():
        print("%-60s %s" % (name, "; ".join(why)[:150]))
    if made["untraced"]:
        print("not traced since they changed, so what they open is not known (run them all once before a release): %d, %s" % (len(made["untraced"]), ", ".join(made["untraced"][:12])))
    print("route: %d of %d tests, %d programs, groups %s, %d cases" % (len(made["tests"]), made["of"], len(made["build"]), ",".join(made["groups"]), len(made["cases"])))
    return 0


if __name__ == "__main__":
    sys.exit(main())
