# SPDX-License-Identifier: GPL-3.0-only
"""fast_build.py's own checks, run by ctest (galaxy_fast_build_tests): the tree's hash, the times ninja would miss, whose fault
a failed build is, and that a bin folder holds exactly the build's files. No compiler runs."""
import os
import pathlib
import subprocess
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import fast_build as fb  # noqa: E402

# The tests' repositories are their own, whatever a hook or a gate has set for its own.
ENV = {k: v for k, v in os.environ.items() if not k.upper().startswith("GIT_")}


class Scratch(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name).resolve()


class TreeTest(Scratch):
    def setUp(self):
        super().setUp()
        self.tree = self.root / "tree"
        self.tree.mkdir()
        self.git("init", "-q")
        self.put("a.cpp", "int a;\n")
        self.put("sub/b.h", "int b;\n")
        self.put(".gitignore", "*.log\n")
        self.commit()

    def git(self, *args):
        subprocess.run(["git", "-C", str(self.tree), "-c", "user.name=t", "-c", "user.email=t@t", "-c", "core.autocrlf=false", "-c",
                        "core.hooksPath=none"] + list(args), check=True, capture_output=True, env=ENV)

    def put(self, name, text):
        path = self.tree / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(text.encode())

    def commit(self):
        self.git("add", "-A")
        self.git("commit", "-q", "-m", "x")

    def test_the_hash_is_the_contents(self):
        first = fb.Tree(self.tree)
        self.assertEqual(first.changed, [])
        self.put("noise.log", "x")
        self.assertEqual(fb.Tree(self.tree).hash, first.hash, "an ignored file is no source")
        self.put("sub/b.h", "int c;\n")
        self.put("new.cpp", "int n;\n")
        (self.tree / "a.cpp").unlink()
        edited = fb.Tree(self.tree)
        self.assertEqual(sorted(edited.changed), ["a.cpp", "new.cpp", "sub/b.h"])
        self.assertNotEqual(edited.hash, first.hash)
        self.commit()
        self.assertEqual(fb.Tree(self.tree).hash, edited.hash, "committed or not, the same files are the same tree")
        self.assertEqual(fb.Tree(self.tree).changed, [])

    def test_an_edit_git_was_told_to_overlook_counts(self):
        first = fb.Tree(self.tree)
        self.git("update-index", "--assume-unchanged", "a.cpp")
        self.assertEqual(fb.Tree(self.tree).hash, first.hash)
        self.put("a.cpp", "int hidden;\n")
        self.assertNotEqual(fb.Tree(self.tree).hash, first.hash)

    def test_a_folder_inside_a_tree_is_refused(self):
        with self.assertRaises(fb.Env):
            fb.Tree(self.tree / "sub")

    def test_a_source_put_back_with_an_old_time_is_new_to_ninja(self):
        root = self.root / "root"
        root.mkdir()
        touched, kept = fb.freshen(fb.Tree(self.tree), root)
        self.assertEqual(touched, [])
        fb.write_json(root / "inputs.json", kept)
        source, header = self.tree / "a.cpp", self.tree / "sub/b.h"
        os.utime(header, ns=(1, 1))                         # the time alone went back
        self.put("a.cpp", "int restored;\n")
        os.utime(source, ns=(10 ** 18, 10 ** 18))           # another text with a time of years ago
        touched, _ = fb.freshen(fb.Tree(self.tree), root)
        self.assertEqual(touched, ["a.cpp"])
        self.assertGreater(source.stat().st_mtime_ns, kept["a.cpp"][1])
        self.put("a.cpp", "int newer;\n")
        os.utime(source, ns=(4 * 10 ** 18, 4 * 10 ** 18))
        self.assertEqual(fb.freshen(fb.Tree(self.tree), root)[0], [], "a newer time is seen by ninja itself")


    def test_a_source_put_back_after_a_red_build(self):
        root = self.root / "root"
        root.mkdir()
        source = self.tree / "a.cpp"
        old = source.stat().st_mtime_ns
        fb.write_json(root / "inputs.json", fb.freshen(fb.Tree(self.tree), root)[1])
        self.put("a.cpp", "int b;\n")                       # compiled, then the build ended red for another file
        os.utime(source, ns=(old + 10 ** 9, old + 10 ** 9))
        fb.write_json(root / "inputs.json", fb.freshen(fb.Tree(self.tree), root)[1])
        self.assertEqual(fb.freshen(fb.Tree(self.tree), root)[0], [], "the same text is not read again")
        self.put("a.cpp", "int a;\n")
        os.utime(source, ns=(old, old))
        self.assertEqual(fb.freshen(fb.Tree(self.tree), root)[0], ["a.cpp"])

    def test_a_source_edited_while_it_is_built(self):
        root = self.root / "root"
        root.mkdir()
        source, tree = self.tree / "a.cpp", fb.Tree(self.tree)
        old = source.stat().st_mtime_ns
        inputs = fb.freshen(tree, root)[1]
        fb.write_json(root / "inputs.json", inputs)
        self.assertFalse(fb.note_moved(tree, root, inputs))
        self.put("a.cpp", "int during;\n")
        self.assertTrue(fb.note_moved(tree, root, inputs))
        self.put("a.cpp", "int a;\n")
        os.utime(source, ns=(old, old))
        self.assertEqual(fb.freshen(fb.Tree(self.tree), root)[0], ["a.cpp"])


class ConfigureTest(Scratch):
    """Folder.configure with a stand-in for cmake that keeps its cache as cmake does."""

    def setUp(self):
        super().setUp()
        self.source, self.logs = self.root / "source", self.root / "logs"
        self.source.mkdir()
        self.logs.mkdir()
        (self.root / "cmake.py").write_text(
            "import pathlib, sys\n"
            "a = sys.argv[1:]\n"
            "to = pathlib.Path(a[a.index('-B') + 1]); cache = to / 'CMakeCache.txt'\n"
            "v = dict(l.split(':STRING=', 1) for l in cache.read_text().splitlines()) if cache.exists() else {}\n"
            "v['CMAKE_HOME_DIRECTORY'] = a[a.index('-S') + 1]\n"
            "v.update(x[2:].split('=', 1) for x in a if x.startswith('-D'))\n"
            "v.setdefault('NEBULA_DEFAULT', (pathlib.Path(v['CMAKE_HOME_DIRECTORY']) / 'default').read_text())\n"
            "cache.write_text(''.join('%s:STRING=%s\\n' % i for i in v.items())); (to / 'build.ninja').write_text('')\n")
        (self.source / "default").write_text("OFF")
        self.real = fb.subprocess.run
        fb.subprocess.run = lambda command, **more: self.real([sys.executable, str(self.root / "cmake.py")] + command[1:], **more)
        self.addCleanup(setattr, fb.subprocess, "run", self.real)

    def configure(self, settings, rules="1"):
        folder = fb.Folder("msvc", self.source, self.root, settings, "cmake", sys.executable, dict(os.environ), self.logs)
        return folder.configure(rules), fb.cache_values(folder.at)

    def test_a_folder_holds_this_calls_settings_alone(self):
        deps = {"NEBULA_HOST_IPO": "ON", "FETCHCONTENT_SOURCE_DIR_VMA": "D:/deps/vma-src"}
        self.assertTrue(self.configure(deps)[0])
        self.assertFalse(self.configure(deps)[0])
        done, cache = self.configure({"NEBULA_HOST_IPO": "ON"})
        self.assertTrue(done)
        self.assertNotIn("FETCHCONTENT_SOURCE_DIR_VMA", cache)
        self.assertEqual(cache["CMAKE_MAKE_PROGRAM"], sys.executable)
        (self.source / "default").write_text("ON")          # a commit changes an option's default
        done, cache = self.configure({"NEBULA_HOST_IPO": "ON"}, rules="2")
        self.assertEqual((done, cache["NEBULA_DEFAULT"]), (True, "ON"))
        text = (self.root / "msvc/CMakeCache.txt").read_text()
        (self.root / "msvc/CMakeCache.txt").write_text(text.replace("NEBULA_HOST_IPO:STRING=ON", "NEBULA_HOST_IPO:STRING=OFF"))
        done, cache = self.configure({"NEBULA_HOST_IPO": "ON"}, rules="2")
        self.assertEqual((done, cache["NEBULA_HOST_IPO"]), (True, "ON"), "a cache changed by hand is made again")

    def test_another_trees_folder_is_refused(self):
        self.configure({})
        self.source = self.root / "other"
        self.source.mkdir()
        with self.assertRaises(fb.Env):
            self.configure({})


class FaultTest(Scratch):
    def whose(self, text):
        log = self.root / "log"
        log.write_text(text, encoding="utf-8")
        return type(fb.judge("msvc", 1, text, log))

    def test_whose_fault(self):
        compile_error = "[1/3] x\nFAILED: a.obj\ncl a.cpp\na.cpp(3): error C2065: 'x': undeclared identifier\n"
        locked = "[2/3] x\nFAILED: Nebula.exe\nLINK : fatal error LNK1104: cannot open file 'Nebula.exe'\n"
        self.assertIs(self.whose(compile_error), fb.Failed)
        self.assertIs(self.whose(locked), fb.Env)
        self.assertIs(self.whose(compile_error + locked), fb.Failed, "one real error is the source's fault")
        self.assertIs(self.whose("[1/1] x\nFAILED: a.obj\na.cpp(9): fatal error C1060: compiler is out of heap space\n"), fb.Env)
        self.assertIs(self.whose("[1/1] x\nFAILED: a.obj\na.cpp:9:2: error: no member named 'x'\n"), fb.Failed)
        self.assertIs(self.whose("[1/1] x\nFAILED: N.exe\nb.obj : error LNK2019: unresolved external symbol f\n"), fb.Failed)
        self.assertIs(self.whose("ninja: error: 'gone.h', needed by 'a.obj', missing and no known rule to make it\n"), fb.Failed)
        self.assertIs(self.whose("[1/1] x\nFAILED: a.obj\na.cpp:1:10: fatal error: 'gone.h' file not found\n"), fb.Failed)
        self.assertIs(self.whose("error: could not compile `nebula-import` due to 1 previous error\n"), fb.Failed)
        self.assertIs(self.whose("error: could not write: No space left on device\n"), fb.Env)


class StageTest(Scratch):
    def setUp(self):
        super().setUp()
        self.made, self.bin = self.root / "made", self.root / "bin"
        self.made.mkdir()
        for name in ("game.dll", "Nebula.exe", "facts.json"):
            (self.made / name).write_text(name)
        self.plan = {"game.dll": self.made / "game.dll", "Nebula.exe": self.made / "Nebula.exe", "luma/facts.json": self.made / "facts.json"}

    def stage(self):
        copied, gone, held = fb.stage(self.plan, self.bin)
        on_disk = {p.relative_to(self.bin).as_posix() for p in self.bin.rglob("*") if p.is_file()} - {"stage.json", "commit.txt", "pak.path"}
        self.assertEqual(on_disk, set(self.plan))
        for place, source in self.plan.items():
            self.assertEqual((self.bin / place).read_bytes(), pathlib.Path(source).read_bytes())
            self.assertEqual(held[place]["sha256"], fb.sha256(source))
        return sorted(copied), sorted(gone)

    def test_only_what_changed_is_copied(self):
        self.assertEqual(self.stage(), (sorted(self.plan), []))
        self.assertEqual(self.stage(), ([], []))
        (self.made / "game.dll").write_text("another")
        self.assertEqual(self.stage(), (["game.dll"], []))
        os.utime(self.made / "Nebula.exe", (1, 1))
        self.assertEqual(self.stage(), ([], []), "the same content with another time")
        del self.plan["Nebula.exe"]
        self.assertEqual(self.stage(), ([], ["Nebula.exe"]), "a program this build did not make does not stay")

    def test_a_file_changed_or_lost_in_the_bin_folder_is_put_back(self):
        self.stage()
        (self.bin / "game.dll").write_text("game.dlx")       # the same length
        (self.bin / "luma/facts.json").unlink()
        self.assertEqual(self.stage(), (["game.dll", "luma/facts.json"], []))

    def test_a_strange_file_is_refused(self):
        self.stage()
        (self.bin / "dev").mkdir()
        (self.bin / "dev/programs.bin").write_text("another build's")
        with self.assertRaises(fb.Env):
            fb.stage(self.plan, self.bin)
        (self.bin / "dev/programs.bin").unlink()
        (self.bin / "pak.path").write_text("D:/game.pak")
        self.assertEqual(self.stage(), ([], []), "the pak a run was given stays")

    def test_a_stage_stopped_half_way(self):
        self.stage()
        (self.bin / "commit.txt").write_text("abc")
        (self.made / "game.dll").write_text("second")
        (self.made / "Nebula.exe").write_text("second")
        real, done = fb.os.replace, []

        def stop(a, b):
            if str(b).endswith((".dll", ".exe")):
                if done:
                    raise PermissionError("stopped")
                done.append(b)
            real(a, b)

        fb.os.replace = stop
        try:
            with self.assertRaises(fb.Env):
                fb.stage(self.plan, self.bin)
        finally:
            fb.os.replace = real
        self.assertFalse((self.bin / "commit.txt").exists(), "a folder between two builds names no commit")
        self.assertEqual(self.stage()[0], ["Nebula.exe", "game.dll"])


if __name__ == "__main__":
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("fast_build_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
