#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""route_test.py: the router on a small tree with the real ninja and the real CTest. The "compiler" is a Python program that writes the list of
headers a compiler would, and each "test program" is a batch file that fails when a file it was made from or reads holds the word BROKEN.

A fault is planted in each kind of file in turn: the narrow choice must hold every test that the whole set finds red."""
import contextlib
import io
import json
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile
import types
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import route  # noqa: E402

VS = pathlib.Path("C:/Program Files/Microsoft Visual Studio/2022/Community/Common7/IDE/CommonExtensions/Microsoft/CMake")
NINJA, CTEST = VS / "Ninja/ninja.exe", VS / "CMake/bin/ctest.exe"
PY = route.slashes(sys.executable)
COMPILE = r'''
import pathlib, re, sys
out, dep, *sources = sys.argv[1:]
seen, text, todo = [], "", list(sources)
while todo:
    p = pathlib.Path(todo.pop())
    if str(p) in seen:
        continue
    seen.append(str(p))
    words = p.read_text()
    text += words
    todo += [str(p.parent / n) for n in re.findall(r'#include "(.*?)"', words)]
pathlib.Path(out).write_text(text)
pathlib.Path(dep).write_text(out + ": " + " ".join(s.replace("\\", "/") for s in seen))
'''
LINK = r'''
import pathlib, sys
out, obj = sys.argv[1:3]
bad = "BROKEN" in pathlib.Path(obj).read_text()
lines = ["@echo off"]
for path in sys.argv[3:]:
    lines += ["findstr /s /m BROKEN \"%s\" >nul && exit /b 1" % path.replace("/", "\\")]
pathlib.Path(out).write_text("\r\n".join(lines + ["exit /b %d" % bad, ""]))
'''


@unittest.skipUnless(NINJA.exists() and CTEST.exists(), "Visual Studio's ninja and CTest")
class Routed(unittest.TestCase):
    TESTS = {"a_tests": ["{tree}/runtime/shaders/*"], "b_tests": [], "c_tests": ["{tree}/runtime/src/table.tsv"], "d_tests": [], "e_tests": [], "f_tests": []}

    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="route-test-", ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        root = pathlib.Path(folder.name).resolve()
        self.tree, self.build = root / "tree", root / "build"
        files = {"runtime/src/%s.cpp" % n[0]: '#include "%s"\n' % ("shared.h" if n[0] in "ab" else n[0] + ".h") for n in self.TESTS}
        files |= {"runtime/src/%s.h" % n: "" for n in ("shared", "c", "d", "e", "f")}
        files |= {"runtime/shaders/x.hlsl": "", "runtime/src/table.tsv": "", "docs/x.md": "", "CMakeLists.txt": "", "tools/gen.py": "", "runtime/src/lonely.cpp": ""}
        for name, text in files.items():
            self.put(name, text)
        self.build.mkdir()
        (self.build / "compile.py").write_text(COMPILE)
        (self.build / "link.py").write_text(LINK)
        self.configure()
        self.wide = root / "wide.tsv"
        self.assertEqual(self.cycle("docs/x.md")[0], 0)

    def put(self, name, text):
        path = self.tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text)

    def configure(self, tests=None):
        tree, text, ctest = route.slashes(self.tree), [], []
        text += ["rule CXX_COMPILER__t", " command = %s compile.py $out $out.d $in" % PY, " depfile = $out.d", " deps = gcc",
                 "rule LINK", " command = %s link.py $out $in $reads" % PY, "rule GEN", " command = cmd.exe /c copy /y nul $out >nul", "rule RERUN_CMAKE", " command = cmd.exe /c exit 0"]
        esc = lambda p: p.replace(":", "$:")  # noqa: E731
        text += ["build build.ninja: RERUN_CMAKE " + esc(tree + "/CMakeLists.txt"), "build made.h: GEN " + esc(tree + "/tools/gen.py")]
        for name, reads in (tests or self.TESTS).items():
            text += ["build %s.obj: CXX_COMPILER__t %s || made.h" % (name, esc("%s/runtime/src/%s.cpp" % (tree, name[0]))),
                     "build %s.exe.cmd: LINK %s.obj" % (name, name), " reads = " + " ".join(r.format(tree=tree) for r in reads)]
            ctest.append('add_test(%s "%s/%s.exe.cmd")' % (name, route.slashes(self.build), name))
        ctest += ['add_test(looks "%s" "%s/tools/look.py" "--root" "%s")' % (PY, tree, tree)]
        self.put("tools/look.py", "import pathlib,sys\nsys.exit(any('BROKEN' in p.read_text() for p in pathlib.Path(sys.argv[2]).rglob('*.md')))\n")
        (self.build / "build.ninja").write_text("\n".join(text) + "\n")
        (self.build / "CTestTestfile.cmake").write_text("\n".join(ctest) + "\n")
        (self.build / "CMakeCache.txt").write_text("CMAKE_MAKE_PROGRAM:FILEPATH=%s\nCMAKE_HOME_DIRECTORY:INTERNAL=%s\nCMAKE_CTEST_COMMAND:INTERNAL=%s\n"
                                                   % (route.slashes(NINJA), tree, route.slashes(CTEST)))

    def cycle(self, *files, full=False):
        out = self.build / "out"
        shutil.rmtree(out, ignore_errors=True)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            code = route.main(["cycle", "--build", str(self.build), "--files", *files, "--out", str(out), "--wide", str(self.wide), *(["--full"] if full else [])])
        return code, json.loads((out / "cycle.json").read_text()), said.getvalue()

    def chosen(self, *files, wide=(), but=("control", "reads the tree")):
        made = route.plan(route.Build(self.build), files, route.load_state(self.build), wide=wide)
        return sorted(n for n, why in made["tests"].items() if set(why) - set(but)), made

    def test_each_kind_of_file_chooses_its_tests(self):
        for file, want in (("runtime/src/shared.h", ["a_tests", "b_tests"]), ("runtime/src/d.cpp", ["d_tests"]), ("runtime/src/e.h", ["e_tests"]),
                           ("runtime/shaders/x.hlsl", ["a_tests"]), ("runtime/shaders/new.hlsli", ["a_tests"]), ("runtime/src/table.tsv", ["c_tests"]),
                           ("docs/x.md", []), ("tools/gen.py", [])):
            names, made = self.chosen(file)
            self.assertEqual((names, made["everything"]), (want, []), file)
            self.assertIn("looks", made["tests"])
            self.assertEqual(sum("control" in why for why in made["tests"].values()), min(3, 6 - len(want)))

    def test_a_shader_is_followed_through_its_includes(self):
        self.put("runtime/fx/main.hlsl", '#include "../water/waves.hlsli"\n')
        self.put("runtime/water/waves.hlsli", '  # include "deep/floor.hlsli"\n')
        self.put("runtime/water/deep/floor.hlsli", "")
        for changed, want in (("runtime/water/deep/floor.hlsli", True), ("runtime/fx/shared.h", True), ("runtime/fx/x.cpp", False), ("runtime/sky/x.hlsli", False)):
            self.assertEqual(route.touches(changed, "runtime/fx/main.hlsl", str(self.tree)), want, changed)

    def test_what_nobody_knows_chooses_everything(self):
        for file in ("CMakeLists.txt", "nowhere/x.bin", "runtime/src/lonely.cpp", "runtime/src/new.h"):
            names, made = self.chosen(file)
            self.assertEqual(len(names), 7, file)
            self.assertTrue(made["everything"], file)
        self.assertTrue(self.chosen("runtime/src/d.cpp", wide=[("runtime/src/d*", "missed d_tests")])[1]["everything"])
        (self.build / ".ninja_deps").unlink()
        self.assertTrue(self.chosen("docs/x.md")[1]["everything"])

    def test_a_planted_fault_in_each_file_is_found_by_the_narrow_choice(self):
        for file, red in (("runtime/src/shared.h", {"a_tests", "b_tests"}), ("runtime/src/d.cpp", {"d_tests"}), ("runtime/shaders/x.hlsl", {"a_tests"}),
                          ("runtime/src/table.tsv", {"c_tests"}), ("docs/x.md", {"looks"})):
            old = (self.tree / file).read_text()
            self.put(file, old + "BROKEN\n")
            code, narrow, said = self.cycle(file)
            self.assertEqual((code, set(narrow["failed"])), (1, red), said)
            self.assertLess(narrow["ran"], 7)
            full = self.cycle(file, full=True)[1]
            self.assertEqual((set(full["failed"]), full["missed"], full["ran"]), (red, [], 7))
            self.put(file, old)
            self.assertEqual(self.cycle(file)[0], 0)
        self.assertFalse(self.wide.exists())

    def test_a_new_header_is_known_after_the_build(self):
        self.put("runtime/src/new.h", "BROKEN")
        self.put("runtime/src/f.cpp", '#include "new.h"\n')
        self.assertEqual(set(self.cycle("runtime/src/f.cpp", "runtime/src/new.h")[1]["failed"]), {"f_tests"})
        self.assertEqual(self.chosen("runtime/src/new.h")[0], ["f_tests"])

    def test_a_miss_is_found_by_the_shadow_run_and_ends_the_narrow_choice(self):
        self.put("docs/x.md", "")
        (self.build / "f_tests.exe.cmd").write_text("@exit /b 1\r\n")         # red for a reason the graph cannot see
        self.assertEqual(self.cycle("runtime/src/d.h", full=True)[1]["missed"], ["f_tests"])
        pattern, why = route.wide_lines(self.wide)[0]
        self.assertEqual((pattern, why.split(" on ")[0]), ("runtime/src/d.h", "missed f_tests"))
        self.assertTrue(self.chosen("runtime/src/d.h", wide=route.wide_lines(self.wide))[1]["everything"])
        self.assertIn("f_tests", self.chosen("docs/x.md")[0])          # and it runs until it passes

    def test_a_new_test_runs_and_every_test_has_its_turn(self):
        self.put("runtime/src/g.cpp", "")
        self.configure({**self.TESTS, "g_tests": []})
        self.assertIn("g_tests", self.chosen("docs/x.md")[0])
        turns = set()
        for _ in range(3):
            turns |= set(self.cycle("docs/x.md")[1]["failed"]) | {n for n, t in route.load_state(self.build)["tests"].items() if t["at"] > 0}
        seen = [route.load_state(self.build)["tests"][n]["at"] for n in self.TESTS]
        self.assertEqual(len(turns), 8)
        self.assertGreater(min(seen), 0)

    def test_a_broken_build_is_no_pass(self):
        (self.tree / "runtime/src/d.cpp").unlink()
        code, done, said = self.cycle("runtime/src/d.cpp")
        self.assertEqual((code, done["passed"]), (1, False))
        self.assertIn("BUILD FAILED", said)

    def test_a_library_that_a_test_loads_by_name_counts(self):
        self.put("runtime/src/lib.cpp", "")
        with open(self.build / "build.ninja", "a") as f:
            f.write("build lib.obj: CXX_COMPILER__t %s\nbuild lib.dll: LINK lib.obj\n" % route.slashes(self.tree / "runtime/src/lib.cpp").replace(":", "$:"))
        self.assertEqual(self.cycle("runtime/src/lib.cpp", full=True)[0], 0)
        with open(self.build / "e_tests.exe.cmd", "a") as f:
            f.write("rem " + str(self.build / "lib.dll") + "\n")
        names, made = self.chosen("runtime/src/lib.cpp")
        self.assertEqual((names, "lib.dll" in made["build"]), (["e_tests"], True))

    def test_an_edit_counts_however_it_came_and_went(self):
        def git(*a):
            subprocess.run(["git", "-C", str(self.tree), "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True, capture_output=True, env=clean)
        clean = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}

        def ran(*files):
            done = self.cycle(*(files or ["docs/x.md"]))[1]
            return done["files"], set(done.get("failed", ()))
        git("init", "-q")
        git("add", "-A")
        git("commit", "-q", "-m", "a")
        ran()
        self.assertEqual(ran(), (["docs/x.md"], set()))
        self.put("runtime/src/d.h", "BROKEN")
        git("commit", "-q", "-a", "-m", "b")                # edited and committed between two cycles
        self.assertEqual(ran(), (["docs/x.md", "runtime/src/d.h"], {"d_tests"}))
        self.assertEqual(ran(), (["docs/x.md"], {"d_tests"}))
        self.put("runtime/src/e.h", "BROKEN")
        self.assertEqual(ran("runtime/src/e.h")[1], {"d_tests", "e_tests"})
        git("checkout", "-q", "--", "runtime/src/e.h")        # taken back
        self.put("runtime/src/d.h", "")
        self.assertEqual(ran(), (["docs/x.md", "runtime/src/d.h", "runtime/src/e.h"], set()))
        self.put("runtime/src/table.tsv", "BROKEN")           # read when it runs, and no program changes
        git("commit", "-q", "-a", "-m", "c")
        self.assertEqual(ran()[1], {"c_tests"})
        # A test whose own source moved since the list of opened files was made is named: that list says nothing of it any more.
        traced = subprocess.run(["git", "-C", str(self.tree), "rev-parse", "HEAD"], check=True, capture_output=True, text=True, env=clean).stdout.strip()
        build = route.Build(self.build)
        reads = {n: build.read_at_run(n, {}) for n in build.tests}
        self.assertEqual(route.untraced(build, reads, traced), [])
        self.put("runtime/src/f.cpp", "// opens another file now")
        self.put("runtime/src/d.h", "// no source of a test")
        self.assertEqual((route.untraced(build, reads, traced), route.untraced(build, reads, "")), (["f_tests"], []))
        self.assertEqual(route.untraced(build, reads, "0123" * 10), sorted(reads), "a tree without that commit cannot say which")
        self.assertRegex(route.traced_at(), "^[0-9a-f]{40}$")

    def test_cases_follow_the_files_they_name(self):
        cases = [{"id": "shore", "inputs": ["runtime/shaders/**"]}, {"id": "menu", "inputs": ["native/**"]}, {"id": "any"}]
        pick = lambda f: route.plan(route.Build(self.build), [f], route.load_state(self.build), cases, wide=())["cases"]  # noqa: E731
        self.assertEqual((pick("runtime/shaders/x.hlsl"), pick("docs/x.md"), pick("CMakeLists.txt")), (["shore", "any"], ["any"], ["shore", "menu", "any"]))

    def test_what_a_test_reads(self):
        tree, exe = route.slashes(self.tree), route.slashes(self.build / "d_tests.exe.cmd")
        build = route.Build(self.build)
        for command, in_tree, want in (([exe], False, (False, [])), ([exe], True, (True, [])), ([], False, (True, [])), ([exe, tree], False, (True, [])),
                                       ([exe, tree + "/docs"], False, (False, ["docs"])), ([exe, "--data=" + tree + "/docs/x.md"], False, (False, ["docs/x.md"])),
                                       ([PY, tree + "/tools/look.py"], False, (True, [])), ([exe, "-X", "plain"], False, (False, []))):
            build.tests["t"] = (command, in_tree)
            self.assertEqual(build.read_at_run("t", {})[:2], want, command)

    def test_a_game_tests_own_file_does_not_run_every_program(self):
        self.put("tests/engine/shore/test.json", "{}")
        names, made = self.chosen("tests/engine/shore/test.json")
        self.assertEqual((names, made["everything"]), ([], []))
        self.assertTrue({"build", "pictures"} <= set(made["groups"]))
        self.put("tests/unit/extra.json", "{}")
        self.assertTrue(self.chosen("tests/unit/extra.json")[1]["everything"])

    def test_the_groups_for_the_gate_follow_what_ships(self):
        self.assertNotIn("pictures", self.chosen("docs/x.md")[1]["groups"])
        with open(self.build / "build.ninja", "a") as f:
            f.write("build Nebula.exe: LINK %s\n" % route.slashes(self.tree / "docs/x.md").replace(":", "$:"))
        made = self.chosen("docs/x.md")[1]
        self.assertTrue(made["shipped"] and set(route.BUILT_GROUPS) <= set(made["groups"]), made)
        self.assertEqual(self.chosen("CMakeLists.txt")[1]["groups"], ["full"])

    def test_a_test_that_fails_beside_others_only_is_red_and_no_miss(self):
        flag = self.build / "once"
        (self.build / "f_tests.exe.cmd").write_text("@if exist \"%s\" (del \"%s\" & exit /b 1)\r\n" % (flag, flag))
        flag.write_text("")
        code, done, said = self.cycle("docs/x.md", full=True)
        self.assertEqual((code, done["passed"], done["unstable"], done["failed"], done["missed"]), (1, False, ["f_tests"], {}, []))
        self.assertIn("UNSTABLE f_tests", said)
        self.assertIn("route: UNSTABLE, ", said)
        self.assertFalse(self.wide.exists())
        self.assertEqual(self.chosen("docs/x.md")[0], ["f_tests"], "it stays chosen")

    def test_a_second_build_that_failed_is_not_forgotten(self):
        def git(*a):
            subprocess.run(["git", "-C", str(self.tree), "-c", "user.name=t", "-c", "user.email=t@t", *a], check=True, capture_output=True,
                           env={k: v for k, v in os.environ.items() if not k.startswith("GIT_")})
        git("init", "-q")
        git("add", "-A")
        git("commit", "-q", "-m", "a")
        self.assertEqual(self.cycle("docs/x.md")[0], 0)
        make, calls, ninja = route.subprocess.run, [], route.Build(self.build).ninja

        def second_fails(command, *a, **k):
            if command[0] == ninja and "-k" in command:
                calls.append(command)
                if len(calls) == 2:
                    return subprocess.CompletedProcess(command, 1)
            return make(command, *a, **k)
        self.put("runtime/src/d.h", "BROKEN")
        plan, plans = route.plan, []

        def wider(*a, **k):         # the first build shows a new reader
            out = plan(*a, **k)
            plans.append(out["build"])
            more = set(route.Build(self.build).names.values()) - set(plans[0]) if len(plans) == 2 else ()
            return dict(out, build=sorted({*out["build"], *more}))
        route.subprocess, route.plan = types.SimpleNamespace(**{**vars(subprocess), "run": second_fails}), wider
        try:
            self.assertEqual(self.cycle("runtime/src/d.h")[0], 1)
        finally:
            route.subprocess, route.plan = subprocess, plan
        self.assertEqual(len(calls), 2)
        git("add", "-A")
        git("commit", "-q", "-m", "b")
        self.assertIn("d_tests", self.cycle("docs/x.md")[1]["failed"])

    def test_what_a_test_opened_when_it_was_traced_counts(self):
        plan = route.plan(route.Build(self.build), ["runtime/src/Lonely.cpp"], route.load_state(self.build), wide=(), opened={"runtime/src/lonely.cpp": {"b_tests", "gone_tests"}})
        self.assertEqual((sorted(n for n, w in plan["tests"].items() if "reads runtime/src/Lonely.cpp" in w), plan["everything"]), (["b_tests"], []))
        self.assertIn("galaxy_rt_walk_tests", route.traced()["runtime/src/render/materials/program.hlsli"])

    def test_the_first_shadow_run_is_not_blind(self):
        (self.build / route.SCRATCH).unlink()
        (self.build / "f_tests.exe.cmd").write_text("@exit /b 1\r\n")
        self.assertEqual(self.cycle("runtime/src/d.h", full=True)[1]["missed"], ["f_tests"])

    def test_a_source_of_the_game_alone_is_compiled(self):
        self.put("native/host/only.cpp", "")
        with open(self.build / "build.ninja", "a") as f:
            f.write("build only.obj: CXX_COMPILER__t %s\nbuild Nebula.exe: LINK only.obj\n" % route.slashes(self.tree / "native/host/only.cpp").replace(":", "$:"))
        self.assertEqual(self.cycle("native/host/only.cpp", full=True)[0], 0)
        self.assertEqual(self.chosen("native/host/only.cpp")[1]["build"][-1], "only.obj")
        (self.build / "compile.py").write_text("raise SystemExit('error')")
        self.put("native/host/only.cpp", "x")
        self.assertIn("BUILD FAILED", self.cycle("native/host/only.cpp")[2])

    def test_a_report_that_did_not_come_is_no_pass(self):
        real = route.Build.ctest
        self.addCleanup(setattr, route.Build, "ctest", real)
        build = route.Build(self.build)
        build.ctest = lambda: os.environ["COMSPEC"]
        state = route.load_state(self.build)
        self.assertEqual(set(route.run_tests(build, ["a_tests"], self.build, 1, state)), {"a_tests"})

    def test_a_tool_that_reaches_the_program_asks_for_its_checks(self):
        with open(self.build / "build.ninja", "a") as f:
            f.write("build Nebula.exe: LINK a_tests.obj | made.h\n")
        self.assertTrue({"build", "unit", "start"} <= set(self.chosen("tools/gen.py")[1]["groups"]))
        self.assertNotIn("start", self.chosen("docs/x.md")[1]["groups"])


if __name__ == "__main__":
    unittest.main(argv=[a for a in sys.argv if a != "--work" and sys.argv[sys.argv.index(a) - 1] != "--work"])      # the gate names a folder
