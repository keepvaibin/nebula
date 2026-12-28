# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""fast_build.py's own checks, run by ctest (galaxy_fast_build_tests): the tree's hash, the times ninja would miss, whose fault
a failed build is, what stays right after a build that was ended by force, and that a bin folder holds exactly the build's
files. No compiler runs."""
import os
import pathlib
import struct
import subprocess
import sys
import tempfile
import time
import unittest
import unittest.mock

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import fast_build as fb  # noqa: E402

# The tests' repositories are their own, whatever a hook or a gate has set for its own.
ENV = {k: v for k, v in os.environ.items() if not k.upper().startswith("GIT_")}


class Scratch(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name).resolve()


class TreeCase(Scratch):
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


class TreeTest(TreeCase):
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


class BuildTest(TreeCase):
    """fb.run as a whole, with a stand-in for ninja that compares times alone and keeps a log, as ninja does. A build that is
    ended by force ends at a given moment: nothing after it runs, not even a `finally` of the build's own steps."""

    class Ended(BaseException):
        pass

    def setUp(self):
        super().setUp()
        self.out = self.root / "root"
        self.object = self.out / "msvc/Nebula.exe"
        for name, value in {"find_vs": lambda: self.root, "build_environment": lambda *a: dict(os.environ), "tool_ids": lambda *a: {},
                            "boot": lambda: self.started}.items():
            self.patch(fb, name, value)
        self.started = 7
        self.patch(os.environ, "NEBULA_NO_MEASURE_WAIT", "1")
        self.patch(fb.Folder, "configure", lambda *a: False)
        self.compiled = 0

    def patch(self, where, name, value):
        patcher = unittest.mock.patch.dict(where, {name: value}) if where is os.environ else unittest.mock.patch.object(where, name, value, create=True)
        patcher.start()
        self.addCleanup(patcher.stop)

    def build(self, before=None, after=None, end=False):
        """`before` and `after`: done to the tree before and after the compile. `end`: the build is ended by force then."""
        def ninja(folder, targets, jobs):
            (before or (lambda: None))()
            source, log = self.tree / "a.cpp", folder.at / ".ninja_log"
            if not self.object.exists() or source.stat().st_mtime_ns > self.object.stat().st_mtime_ns:
                self.object.write_bytes(source.read_bytes())
                self.compiled += 1
                log.write_text("# ninja log v6\n0\t1\t1\tNebula.exe\tabc\n")
            (after or (lambda: None))()
            if end:
                fb.note_moved = None                         # a program that is gone does nothing more
                raise self.Ended()
            return {"start": 0, "compiled": 0, "edges": [], "text": ""}

        args = unittest.mock.Mock(tree=str(self.tree), root=str(self.out), host=None, profile="release", targets=["Nebula"], bin=None,
                                  renderers="d3d12", pak=None, jobs=2, deps=None, dxc=".", ninja="ninja", pgo=False)
        with unittest.mock.patch.object(fb.Folder, "build", ninja), unittest.mock.patch.object(fb, "note_moved", fb.note_moved):
            fb.run(args, {"spans": {}, "targets": {}})

    def ended(self, **more):
        with self.assertRaises((self.Ended, TypeError)):
            self.build(end=True, **more)

    def swap(self, text, at=None):
        self.put("a.cpp", text)
        if at:
            os.utime(self.tree / "a.cpp", ns=(at, at))

    def right(self):
        self.assertEqual(self.object.read_bytes(), (self.tree / "a.cpp").read_bytes(), "the object holds another text than the source")

    def test_an_edit_made_and_undone_around_a_build_ended_by_force(self):
        old = (self.tree / "a.cpp").stat().st_mtime_ns
        for when in ("before the next build", "while it still ran"):
            self.object.unlink(missing_ok=True)
            back = lambda: self.swap("int a;\n", old)
            self.ended(before=lambda: self.swap("int b;\n"), after=back if when == "while it still ran" else None)
            back()
            self.build()
            self.right()

    def test_a_build_ended_twice(self):
        old = (self.tree / "a.cpp").stat().st_mtime_ns
        self.ended(before=lambda: self.swap("int b;\n"))
        self.swap("int a;\n", old)
        with self.assertRaises(self.Ended):                 # ended again before ninja started
            with unittest.mock.patch.object(fb.Folder, "configure", side_effect=self.Ended()):
                self.build()
        # That start gave the file the time of now. On some machines a drive's clock moves in steps of up to 16 ms: the edit is taken
        # back in a later step, as anyone's would be.
        time.sleep(0.04)
        os.utime(self.tree / "a.cpp", ns=(old, old))
        self.build()
        self.right()

    def test_an_edit_made_and_undone_while_a_build_runs_that_ends_well(self):
        old = (self.tree / "a.cpp").stat().st_mtime_ns
        with self.assertRaises(fb.Env):
            self.build(before=lambda: self.swap("int b;\n"), after=lambda: self.swap("int a;\n", old))
        self.build()
        self.right()

    def test_a_build_ended_by_force_goes_on_where_it_was(self):
        self.ended()
        self.build()
        self.build()
        self.assertEqual(self.compiled, 1, "nothing moved: what was compiled stays")

    def test_a_folder_swapped_while_a_build_ran_that_was_ended(self):
        def swapped():
            os.rename(self.tree / "sub", self.tree / "away")
            os.rename(self.tree / "away", self.tree / "sub")
        self.ended(after=swapped)
        self.build()
        self.assertEqual(self.compiled, 2, "its files may have been others meanwhile, and their own times say nothing")

    def test_a_machine_that_went_down_in_a_build(self):
        self.ended()
        self.started = 8
        self.build()
        self.assertEqual(self.compiled, 2, "what it wrote last may never have reached the drive")

    def test_a_copy_older_than_the_objects_and_newer_than_the_last_text(self):
        source = self.tree / "a.cpp"
        at = source.stat().st_mtime_ns - 10 ** 12
        os.utime(source, ns=(at, at))
        self.build()
        self.swap("int copy;\n", at + 10 ** 9)              # a copy that keeps its time, from a newer folder
        self.build()
        self.right()

    def test_a_source_gone_for_one_build_and_back_as_another(self):
        source = self.tree / "a.cpp"
        at = source.stat().st_mtime_ns
        self.build()
        source.unlink()
        self.patch(fb, "freshen", fb.freshen)
        fb.write_json(self.out / "inputs.json", fb.freshen(fb.Tree(self.tree), self.out)[1])     # a build of another target
        self.swap("int other;\n", at)
        self.build()
        self.right()

    def test_a_text_with_the_length_and_the_time_of_before(self):
        source = self.tree / "a.cpp"
        at = source.stat().st_mtime_ns
        self.git("status")
        self.build()
        self.swap("int z;\n", at)
        self.build()
        self.right()

    def test_two_builds_in_one_folder(self):
        with self.assertRaises(fb.Env):
            self.build(before=self.build)


class ShadowTest(TreeCase):
    """What was compiled without a file that now stands before one it read: ninja knows the files that were read, not the
    places that were looked at first."""

    def deps(self, folder, rows):
        ids, body = {}, b""
        def number(path):
            nonlocal body
            if path not in ids:
                raw = path.encode() + b"\0" * (-len(path) % 4)
                body += struct.pack("<I", len(raw) + 4) + raw + struct.pack("<I", ~len(ids) & 0xffffffff)
                ids[path] = len(ids)
            return ids[path]
        for output, files in rows:
            listed = [number(output)] + [number(f) for f in files]
            body += struct.pack("<I", 0x80000000 | (len(listed) + 2) * 4) + struct.pack("<IQ", listed[0], 1) + b"".join(struct.pack("<I", i) for i in listed[1:])
        folder.mkdir(parents=True, exist_ok=True)
        (folder / ".ninja_deps").write_bytes(b"# ninjadeps\n" + struct.pack("<I", 4) + body)

    def test_an_object_that_read_a_file_of_this_name_is_made_again(self):
        root = self.root / "root"
        self.put("has.cpp", '#if __has_include("local.h")\n#endif\n')
        fb.write_json(root / "inputs.json", fb.freshen(fb.Tree(self.tree), root)[1])
        far = str(self.tree / "sub/b.h")
        self.deps(root / "msvc", [("x/a.obj", [far]), ("x/c.obj", ["C:/sdk/Time.h"]), ("x/d.obj", ["C:/sdk/other.h"]),
                                  ("x/e.obj", [far]), ("x/e.obj", ["C:/sdk/other.h"])])
        made = {n: root / "msvc/x" / n for n in ("a.obj", "c.obj", "d.obj", "e.obj")}
        made["a.obj"].parent.mkdir()
        for path in made.values():
            path.write_text("object")
        self.assertEqual(fb.shadowed(fb.Tree(self.tree), root), [])
        self.put("first/b.h", "int before;\n")
        self.put("first/time.h", "int before;\n")
        self.assertEqual(sorted(pathlib.Path(p).name for p in fb.shadowed(fb.Tree(self.tree), root)), ["a.obj", "c.obj"])
        self.assertEqual([n for n, p in sorted(made.items()) if p.exists()], ["d.obj", "e.obj"], "the last list of an output counts")
        self.put("local.h", "int local;\n")
        self.assertIn("has.cpp", fb.freshen(fb.Tree(self.tree), root)[0])

    def test_a_list_it_cannot_read_is_not_taken_for_none(self):
        root = self.root / "root"
        fb.write_json(root / "inputs.json", fb.freshen(fb.Tree(self.tree), root)[1])
        (root / "msvc").mkdir()
        (root / "msvc/.ninja_deps").write_bytes(b"# ninjadeps\n" + struct.pack("<I", 9))
        self.put("first/b.h", "int before;\n")
        with self.assertRaises(fb.Env):
            fb.shadowed(fb.Tree(self.tree), root)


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

    def test_a_configure_ended_by_force_is_done_again(self):
        self.configure({}, rules="1")
        stand_in = fb.subprocess.run

        def ended(command, **more):
            stand_in(command, **more)
            raise KeyboardInterrupt

        fb.subprocess.run = ended
        with self.assertRaises(KeyboardInterrupt):
            self.configure({}, rules="2")                   # the files of other rules are written, and nobody noted it
        fb.subprocess.run = stand_in
        self.assertTrue(self.configure({}, rules="1")[0], "the first rules again: the files are not theirs")

    def test_another_trees_folder_is_refused(self):
        self.configure({})
        self.source = self.root / "other"
        self.source.mkdir()
        with self.assertRaises(fb.Env):
            self.configure({})


class PackagedTest(Scratch):
    """--pgo: the game part as the packages build it, and a build without ThinLTO or the profile refused."""
    FLAGS = " -flto=thin -fprofile-instr-use=D:/o/game.profdata "
    COMMANDS = ("C:/LLVM/bin/clang++.exe" + FLAGS + "-o a.obj -c a.cpp\n"
                "C:/LLVM/bin/clang.exe -flto=thin -fno-profile-instr-use -o w.obj -c nebula_runtime_win.c\n"
                "cmd.exe /C \"clang.exe -shared -o smg_game.dll" + FLAGS + "@smg_game.rsp\"\n"
                "cmd.exe /C \"clang.exe -shared -o smg_game_plain.dll" + FLAGS + "@p.rsp\"\n"
                "cmd.exe /C \"cmake.exe -E cmake_llvm_rc x.rc x.pp clang.exe -DA -c x.rc\"\n")
    IPO = {"NEBULA_HOST_IPO": "ON"}

    def test_the_settings(self):
        tree = unittest.mock.Mock(folder=self.root / "tree")
        args = unittest.mock.Mock(profile="release", deps=None, root=str(self.root / "out"), pgo=True)
        game = fb.settings_of(args, tree)[0]
        self.assertEqual(game.get("NEBULA_PGO"), "ON")
        self.assertEqual(game.get("NEBULA_PGO_PROFILE"), (self.root / "out/game/pgo/game.profdata").as_posix())
        args.pgo = False
        self.assertNotIn("NEBULA_PGO", fb.settings_of(args, tree)[0])

    def test_a_build_without_them_is_refused(self):
        self.assertEqual(fb.not_as_packaged(self.COMMANDS, self.IPO), ("", (2, 2)))
        for gone in (" -flto=thin", " -fprofile-instr-use=D:/o/game.profdata"):
            for at in ("-o a.obj", "-o smg_game.dll"):
                lines = [l.replace(gone, "") if at in l else l for l in self.COMMANDS.splitlines()]
                why = fb.not_as_packaged("\n".join(lines), self.IPO)[0]
                self.assertIn(at[3:] + " is ", why)
                self.assertIn(gone.strip()[:12], why)
        self.assertIn("NEBULA_HOST_IPO", fb.not_as_packaged(self.COMMANDS, {"NEBULA_HOST_IPO": "OFF"})[0])
        self.assertIn("0 compiles", fb.not_as_packaged("", self.IPO)[0])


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

    def test_whose_file_it_is_that_cannot_be_opened(self):
        link = "[1/1] x\nFAILED: %s\nlink a.obj\nLINK : fatal error %s\n"
        machine, source = fb.Env, fb.Failed
        for outputs, said, whose in (
                ("N.exe", "LNK1104: cannot open file 'N.exe'", machine),                # it runs
                ("m.dll m.lib", "LNK1104: cannot open file 'm.lib'", machine),          # its import library is read by another
                ("m.dll", "LNK1104: cannot open file 'm.lib'", machine),
                ("CMakeFiles/a.lib", "LNK1104: cannot open file 'CMakeFiles\\a.lib'", machine),
                ("N.exe", "LNK1104: cannot open file 'there.lib'", machine),            # it is there: somebody holds it
                ("N.exe", "LNK1104: cannot open file 'C:\\Temp\\lnk{A-1}.tmp'", machine),
                ("N.exe", "LNK1104: cannot open file 'galaxy_sound_new.lib'", source),
                ("N.exe", "LNK1104: cannot open file 'gone.def'", source),
                ("N.exe", "LNK1104: cannot open file 'N.lib'", source),                 # a program makes no such library
                ("N.exe", "LNK1181: cannot open input file 'gone.obj'", source),
                ("N.exe", "LNK1180: insufficient disk space to complete link", machine),
                ("N.exe", "LNK1201: error writing to program database 'N.pdb'", machine)):
            (self.root / "msvc").mkdir(exist_ok=True)
            (self.root / "msvc/there.lib").write_text("")
            (self.root / "logs").mkdir(exist_ok=True)
            log = self.root / "logs/log"
            text = link % (outputs, said)
            log.write_text(text, encoding="utf-8")
            self.assertIs(type(fb.judge("msvc", 1, text, log)), whose, said)

    def test_what_the_tools_really_say(self):
        """Word for word from cl 19.44 and clang and lld 22.1, with the output held open by another program."""
        last = "clang++: error: linker command failed with exit code 1 (use -v to see invocation)\n"
        for said, whose in (
                ("lld-link: error: failed to write output 'out.dll': permission denied\nclang++: error: unable to remove file: permission denied\n" + last, fb.Env),
                ("lld-link: error: failed to write output 'out.dll': no space on device\n" + last, fb.Env),
                ("lld-link: error: permission denied\n" + last, fb.Env),
                ("lld-link: error: <root>: undefined symbol: nobody\n" + last, fb.Failed),
                ("error: unable to rename temporary 'a-82ef5bc6.o.tmp' to output file 'a.o': 'permission denied'\n1 error generated.\n", fb.Env),
                ("a.cpp : fatal error C1083: Cannot open compiler generated file: 'm.obj': Permission denied\n", fb.Env),
                ("a.cpp(1): fatal error C1083: Cannot open include file: 'gone.h': No such file or directory\n", fb.Failed),
                ("a.cpp(1): fatal error C1083: Cannot open include file: 'held.h': Permission denied\n", fb.Env),
                ("a.cpp(9): error C2338: static_assert failed: 'the pool is out of memory for 64 lamps'\n", fb.Failed),
                ("a.cpp:4:1: error: use of undeclared identifier 'out of memory'\n", fb.Failed)):
            self.assertIs(self.whose("[1/1] x\nFAILED: out.dll\nclang++ -Werror=format a.o\n" + said), whose, said)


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
        put = os.stat(self.bin / "game.dll").st_mtime_ns
        (self.bin / "game.dll").write_text("game.dlx")       # the same length
        # Another time than the stage's: a file clock moves in steps of up to 16 ms, and this write can come within one.
        os.utime(self.bin / "game.dll", ns=(put + 1_000_000_000, put + 1_000_000_000))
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
