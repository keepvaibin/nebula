"""The narrow choice of unit tests (tools/fleet/route.py): after each change, the tests that can see it must be chosen.

The build is a made one, given to route.Build as a folder of real CMake files; ninja and ctest are answered here from the same made lists, so
nothing is compiled and no ninja is started. The state says that every test passed before and no control is drawn, so what is chosen is chosen for the change."""
import json
import os
import subprocess
import types

from prove import probe

NINJA = """\
build a.obj: CXX_COMPILER__a_ {tree}/runtime/src/a.cpp
build b.obj: CXX_COMPILER__b_ {tree}/runtime/src/b.cpp
build plug.obj: CXX_COMPILER__plug_ {tree}/runtime/src/plug.cpp
build a_tests.exe: CXX_EXECUTABLE_LINKER__a_ a.obj
build plug.dll: CXX_MODULE_LIBRARY_LINKER__plug_ plug.obj
build b_tests.exe: CXX_EXECUTABLE_LINKER__b_ b.obj || plug.dll
build build.ninja: RERUN_CMAKE | {tree}/CMakeLists.txt
"""


class Made:
    def __init__(self, t, extra="", tests=None, deps=None, args=()):
        self.route, self.t = t.module("tools/fleet/route.py"), t
        self.tree, self.folder = t.work / "tree", t.work / "build"
        self.folder.mkdir()
        for rel in ("runtime/src/a.cpp", "runtime/src/b.cpp", "runtime/src/plug.cpp", "runtime/include/a.h", "CMakeLists.txt"):
            self.put(rel, "one\n")
        tree = self.tree.as_posix()
        (self.folder / "CMakeCache.txt").write_text("CMAKE_MAKE_PROGRAM:FILEPATH=ninja\nCMAKE_CTEST_COMMAND:INTERNAL=ctest\nCMAKE_HOME_DIRECTORY:INTERNAL=%s\n" % tree)
        (self.folder / "build.ninja").write_text((NINJA + extra).format(tree=tree))
        self.deps = {"a.obj": [tree + "/runtime/src/a.cpp", tree + "/runtime/include/a.h"], "b.obj": [tree + "/runtime/src/b.cpp"], "plug.obj": [tree + "/runtime/src/plug.cpp"]}
        self.deps.update(deps or {})
        folder = self.folder.as_posix()
        self.tests = tests or {"a_tests": [folder + "/a_tests.exe", *args], "b_tests": [folder + "/b_tests.exe"]}
        (self.folder / "a_tests.exe").write_bytes(b"MZ a")
        (self.folder / "b_tests.exe").write_bytes(b"MZ b " + (folder + "/plug.dll").encode() + b"\0")
        (self.folder / "plug.dll").write_bytes(b"MZ plug")
        (self.folder / "a_tests.exe").write_bytes(b"MZ a")

    def put(self, rel, text):
        path = self.tree / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, newline="\n")

    def answer(self, command, **kwargs):
        if "deps" in command:
            return types.SimpleNamespace(returncode=0, stdout="".join("%s: #deps %d, deps mtime 1 (VALID)\n%s\n" % (o, len(v), "".join("    %s\n" % x for x in v)) for o, v in self.deps.items()))
        if "--show-only=json-v1" in command:
            return types.SimpleNamespace(returncode=0, stdout=json.dumps({"tests": [{"name": n, "command": c} for n, c in self.tests.items()]}))
        if "--output-junit" in command:
            names = open(command[command.index("--tests-from-file") + 1], encoding="utf-8").read().split()
            self.ran = names
            rows = "".join('<testcase name="%s" classname="%s" time="0" status="%s">%s</testcase>\n' % (
                n, n, *(("fail", '<failure message=""/>') if n in self.failing else ("run", ""))) for n in names)
            with open(command[command.index("--output-junit") + 1], "w", encoding="utf-8") as f:
                f.write('<?xml version="1.0"?>\n<testsuite name="x" tests="%d" failures="%d" disabled="0" skipped="0">\n%s</testsuite>\n' % (
                    len(names), len(set(names) & set(self.failing)), rows))
            return types.SimpleNamespace(returncode=0)
        if command[0] == "ninja":
            self.makes = getattr(self, "makes", 0) + 1
            if self.after_make:
                self.after_make()
            if self.makes in self.ninja_fails:
                return types.SimpleNamespace(returncode=1)
            return types.SimpleNamespace(returncode=0)
        return subprocess.run(command, **kwargs)

    failing, ran, ninja_fails = (), (), ()

    after_make = None

    def stand_in(self):
        return types.SimpleNamespace(run=self.answer, STDOUT=subprocess.STDOUT, CalledProcessError=subprocess.CalledProcessError, PIPE=subprocess.PIPE, DEVNULL=subprocess.DEVNULL)

    def cycle(self, files, full, state=None, controls=0):
        """cycle.json of one `route.py cycle`, whose build and tests are answered here."""
        if state is not None:
            (self.folder / self.route.SCRATCH).write_text(json.dumps(state))
        kept = self.route.subprocess, self.route.CONTROLS
        self.route.subprocess, self.route.CONTROLS = self.stand_in(), controls
        try:
            self.code = self.route.cycle(types.SimpleNamespace(build=str(self.folder), files=files, base="HEAD", full=full, jobs=1, out=str(self.t.work / "out"), wide=str(self.t.work / "wide.tsv"), without_traces=False))
        finally:
            self.route.subprocess, self.route.CONTROLS = kept
        return json.loads((self.t.work / "out" / "cycle.json").read_text(encoding="utf-8"))

    def plan(self, files=None, state=None, controls=0):
        """The plan for these files (None: what route.py itself finds changed since HEAD)."""
        kept = self.route.subprocess, self.route.CONTROLS
        self.route.subprocess = self.stand_in()
        self.route.CONTROLS = controls
        try:
            build = self.route.Build(self.folder)
            if files is None:
                files = self.route.changed_files(build.tree, "HEAD")
            return self.route.plan(build, files, state if state is not None else {"tests": {n: {"state": "pass", "at": 1} for n in self.tests}}, wide=[])
        finally:
            self.route.subprocess, self.route.CONTROLS = kept

    def git(self, *words):
        env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
        subprocess.run(["git", "-c", "core.hooksPath=none", "-c", "core.autocrlf=false", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-C", str(self.tree), *words], check=True,  # release-check: allow
                       capture_output=True, env=env)


def chosen(name, what, files, test, kind="broken", **made):
    @probe("route." + name, kind, "route.plan", what)
    def run(t):
        m = Made(t, **made)
        p = m.plan(files)
        detail = "chosen %s%s" % (sorted(p["tests"]), "; everything: %s" % p["everything"] if p["everything"] else "")
        return (test in p["tests"]) if kind == "unrelated" else (test not in p["tests"]), detail
    return run


chosen("source", "a test's source changes", ["runtime/src/a.cpp"], "a_tests")
chosen("header", "a header that the compiler listed changes", ["runtime/include/a.h"], "a_tests")
chosen("header-case", "the same header, its name given in other letters", ["runtime/include/A.H"], "a_tests")
chosen("other-test", "a source of another test changes: this one is not chosen", ["runtime/src/b.cpp"], "a_tests", kind="unrelated")
chosen("build-description", "CMakeLists.txt changes: everything", ["CMakeLists.txt"], "b_tests")
chosen("unknown-file", "a new source that nothing knows yet", ["runtime/src/new.cpp"], "a_tests")
chosen("library-loaded-at-run", "a library changes that the test loads while it runs (add_dependencies, its path compiled in), as galaxy_mod_reload_tests does", ["runtime/src/plug.cpp"], "b_tests")
chosen("plain-word-argument", "a test has an argument that is no path (`-X`), as 17 of the real ones do", ["runtime/src/a.cpp"], "a_tests", args=("-X", "utf8"))


@probe("route.object-outside-all", "unrelated", "route.plan", "an object no target of the whole build needs was never compiled (116 of SPIRV-Tools are so in every full build): another test's change must still be narrow")
def outside_all(t):
    m = Made(t, extra="build third/never.obj: CXX_COMPILER__third_ {tree}/runtime/src/a.cpp\n")
    p = m.plan(["runtime/src/b.cpp"])
    return "a_tests" in p["tests"], "everything: %s" % p["everything"]


def in_git(t):
    m = Made(t)
    # Tests of nothing here: what a cycle draws its control from.
    for n in range(8):
        name = "Other%d_tests" % n          # sorted first: the control must not be the test a probe asks for
        m.tests[name] = [m.folder.as_posix() + "/" + name + ".exe"]
        (m.folder / (name + ".exe")).write_bytes(b"MZ other")
    m.git("init", "-q")
    m.git("add", "-A")
    m.git("commit", "-qm", "one")
    return m


def again(m):
    """The tests a second `cycle` runs, which is asked of no file."""
    m.ran = ()
    done = m.cycle(None, False, controls=1)
    return done["passed"] and "a_tests" not in m.ran, "files %s, ran %s, %s" % (done["files"], sorted(m.ran), "PASS" if done["passed"] else "no pass")


@probe("route.committed-since", "broken", "route.cycle", "a source was changed and committed since the tests last ran: nothing differs from HEAD, and its test is not run")
def committed(t):
    m = in_git(t)
    assert "a_tests" in (m.cycle(None, False), m.ran)[1], "a first cycle runs every test"
    m.put("runtime/src/a.cpp", "a fault\n")
    m.git("commit", "-qam", "two")
    return again(m)


@probe("route.taken-back-since", "broken", "route.cycle", "the tests passed over an edit; the edit is taken back, so the source is another than the one that passed, and its test is not run")
def taken_back(t):
    m = in_git(t)
    m.put("runtime/src/a.cpp", "the mend\n")
    assert "a_tests" in (m.cycle(None, False), m.ran)[1]
    m.git("checkout", "-q", "--", "runtime/src/a.cpp")
    return again(m)


@probe("route.nothing-since", "unrelated", "route.cycle", "nothing changed since the last cycle: its tests do not run again")
def nothing(t):
    m = in_git(t)
    m.cycle(None, False)
    _, words = again(m)
    return "a_tests" in m.ran and "b_tests" in m.ran, words


@probe("route.second-make-fails", "broken", "route.cycle",
       "the first make shows a new reader of the changed header, the make of that reader fails, no test runs; the edit is committed and the next cycle passes without one")
def second_make(t):
    m = in_git(t)
    m.cycle(None, False)
    m.put("runtime/include/a.h", "a fault\n")

    def listed():
        m.deps["b.obj"] = [*m.deps["b.obj"], m.tree.as_posix() + "/runtime/include/a.h"]
    m.after_make, m.makes, m.ninja_fails, m.ran = listed, 0, (2,), ()
    done = m.cycle(None, False)
    assert m.makes == 2 and not done["passed"] and not m.ran, (m.makes, done, m.ran)
    m.after_make, m.ninja_fails = None, ()
    m.git("commit", "-qam", "two")
    return again(m)


@probe("route.edited-in-place", "broken", "route.changed_files", "the same with an edit that is neither committed nor taken back")
def edited(t):
    m = in_git(t)
    m.put("runtime/src/a.cpp", "a fault\n")
    p = m.plan()
    return "a_tests" not in p["tests"], "changed files %s, chosen %s" % (p["files"], sorted(p["tests"]))


def shadow(name, what, state, controls=0):
    @probe("route." + name, "broken", "route.cycle --full", what)
    def run(t):
        m = Made(t)
        m.failing = ("b_tests",)
        done = m.cycle(["runtime/src/a.cpp"], True, {"tests": {n: {"state": "pass", "at": 1} for n in m.tests}} if state else None, controls)
        assert done["failed"], done
        return "b_tests" not in done["missed"], "failed %s, missed %s, exit %d" % (sorted(done["failed"]), done["missed"], m.code)
    return run


shadow("shadow-run", "the whole set finds a failure the narrow choice would not have run: it must be named as missed", True)
shadow("shadow-run-first", "the same in a folder where no test ever ran, as a fresh build folder is", False)
shadow("shadow-run-control", "the same when the failing test was drawn as a control this time", True, controls=1)


@probe("route.failing-test-narrow", "broken", "route.cycle", "the chosen test fails: no pass")
def narrow_fail(t):
    m = Made(t)
    m.failing = ("a_tests",)
    done = m.cycle(["runtime/src/a.cpp"], False, {"tests": {n: {"state": "pass", "at": 1} for n in m.tests}})
    return m.code == 0 or done["passed"], "exit %d, failed %s" % (m.code, done["failed"])


def since_the_trace(name, kind, what, change, commit=None):
    """The table of what tests open (reads.tsv) was traced on one commit; then the tree moved on. `plan` must name the tests it no longer speaks for."""
    @probe("route." + name, kind, "route.untraced", what)
    def run(t):
        m = Made(t)
        m.git("init", "-q")
        m.git("add", "-A")
        m.git("commit", "-q", "-m", "traced here")
        head = subprocess.run(["git", "-C", str(m.tree), "rev-parse", "HEAD"], capture_output=True, text=True, check=True).stdout.strip()
        m.route.traced_at = lambda *_: commit or head
        change(m)
        named = m.plan(["runtime/src/b.cpp"]).get("untraced", [])
        return ("a_tests" in named) if kind == "unrelated" else ("a_tests" not in named), "named: %s" % (named or "nothing")
    return run


def committed(m):
    m.put("runtime/src/a.cpp", "two\n")
    m.git("commit", "-q", "-a", "-m", "the test changes")


def new_source(m):
    m.put("runtime/src/added.cpp", "new\n")
    m.deps["a.obj"].append(m.tree.as_posix() + "/runtime/src/added.cpp")


since_the_trace("trace.test-changed", "broken", "a test's own source was committed since the trace: what it opens now is in no table", committed)
since_the_trace("trace.test-edited", "broken", "the same, not committed yet", lambda m: m.put("runtime/src/a.cpp", "two\n"))
since_the_trace("trace.new-source", "broken", "a source that did not exist at the trace is part of the test now", new_source)
since_the_trace("trace.commit-gone", "broken", "the tree does not have the commit of the trace (a shallow or another clone): nothing can be said, and that must be said", lambda m: None, commit="1" * 40)
since_the_trace("trace.other-test", "unrelated", "only another test's source changed", lambda m: m.put("runtime/src/b.cpp", "two\n"))
