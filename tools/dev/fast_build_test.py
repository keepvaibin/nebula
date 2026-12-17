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
