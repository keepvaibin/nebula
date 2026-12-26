"""The program tools' own checks (P-308), run by ctest (galaxy_dev_tools_tests): site_pipelines.py keeps a record only
when the pack holds both its programs, written shaders by their own ids; build_programs.py compiles a text again when a
header it includes changes; shader_cache.py compiles a shader again when anything that decides its bytes changed and only
then; spirv_index_check.py refuses an index that can be past the end of what it indexes."""
import contextlib
import io
import os
import pathlib
import shutil
import struct
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_programs  # noqa: E402
import compile_programs  # noqa: E402
import shader_cache  # noqa: E402
import site_pipelines  # noqa: E402
import spirv_index_check  # noqa: E402

SITE = site_pipelines.SITE


def number_of(name):
    return compile_programs.WRITTEN.index(name) + 1


def record(vertex, pixel):
    return struct.pack("<QQ", vertex, pixel) + bytes(site_pipelines.RECORD_HEADER - 16)


class SitePipelines(unittest.TestCase):
    def merge(self, records, table_text=""):
        with tempfile.TemporaryDirectory() as t:
            t = pathlib.Path(t)
            kept = t / "site_pipelines.txt"
            kept.write_text("".join(r.hex() + "\n" for r in records), encoding="ascii")
            cooked = t / "Pipelines.bin"
            cooked.write_bytes(site_pipelines.MAGIC + struct.pack("<I", 0) + bytes(site_pipelines.HEADER - 12))
            table = t / "table.tsv"
            table.write_text(table_text, encoding="utf-8")
            with mock.patch.object(site_pipelines, "OUT", str(kept)), mock.patch.object(site_pipelines, "TABLE", str(table)), \
                    mock.patch.object(sys, "argv", ["site_pipelines.py", str(cooked)]), contextlib.redirect_stdout(io.StringIO()):
                site_pipelines.main()
            return kept.read_text(encoding="ascii").split()

    def test_written_ids_are_the_packs(self):
        whirlpool = SITE | number_of("whirlpool") << 1
        glyphs = SITE | number_of("glyph_instances") << 1  # vertex only
        retired = SITE | number_of("-") << 1
        past = SITE | (len(compile_programs.WRITTEN) + 1) << 1
        good = [record(whirlpool, whirlpool), record(whirlpool | 1, whirlpool), record(glyphs, whirlpool)]
        bad = [record(whirlpool, glyphs), record(glyphs | 1, whirlpool), record(retired, whirlpool), record(whirlpool, retired),
               record(past, whirlpool), record(whirlpool, past), record(whirlpool, whirlpool | 1)]
        self.assertEqual(self.merge(good + bad), sorted(r.hex() for r in good),
                         "a written id the pack has is kept; a vertex-only pixel stage, a retired or unknown number is dropped")

    def test_table_programs_are_kept(self):
        vertex, pixel = 0x1234, 0xABCD
        rows = "v\t%x\tv%x\np\t%x\tp%x\n" % (vertex, vertex, pixel, pixel)
        self.assertEqual(self.merge([record(vertex, pixel), record(vertex, 0x9999)], rows), [record(vertex, pixel).hex()])


class BuildPrograms(unittest.TestCase):
    def test_a_changed_header_compiles_again(self):
        with tempfile.TemporaryDirectory() as t:
            t = pathlib.Path(t)
            include = t / "materials"
            (include / "deep").mkdir(parents=True)
            (include / "program_lit.hlsli").write_text('#include "deep/inner.hlsli"\n', encoding="utf-8")
            (include / "deep" / "inner.hlsli").write_text("float a;\n", encoding="utf-8")
            src = t / "p1234.hlsl"
            src.write_text('#include "program_lit.hlsli"\nfloat4 program_ps() : SV_Target { return 0; }\n', encoding="utf-8")
            out = t / "p1234.ll"
            runs = []

            def compiled(args, **_):
                runs.append(args)
                out.write_text("listing %d" % len(runs), encoding="utf-8")
                return mock.Mock(returncode=0, stderr="")

            job = (str(src), str(out), "p")
            with mock.patch.object(build_programs, "INCLUDE", str(include)), mock.patch.object(build_programs.subprocess, "run", compiled):
                self.assertIsNone(build_programs.compile_one(job))
                self.assertIsNone(build_programs.compile_one(job))
                self.assertEqual(len(runs), 1, "nothing changed: the listing is reused")
                os.utime(out, (0, 0))
                os.utime(src, (0, 0))
                (include / "deep" / "inner.hlsli").write_text("float b;\n", encoding="utf-8")
                os.utime(include / "deep" / "inner.hlsli", (0, 0))
                build_programs.compile_one(job)
                self.assertEqual(len(runs), 2, "a header two includes deep changed (its time older than the listing): compiled again")
                build_programs.compile_one(job)
                self.assertEqual(len(runs), 2)
                src.write_text(src.read_text(encoding="utf-8") + "// more\n", encoding="utf-8")
                build_programs.compile_one(job)
                self.assertEqual(len(runs), 3, "the text changed: compiled again")


class ShaderCache(unittest.TestCase):
    """A stand-in compiler (this Python) writes what it read: the source with every include put in place."""
    COMPILER = """import os, re, sys
def whole(path, folders):
    out = ""
    for line in open(path, encoding="utf-8"):
        m = re.match(r'\\s*#include "(.*)"', line)
        if m:
            for folder in [os.path.dirname(path)] + folders:
                if os.path.isfile(os.path.join(folder, m.group(1))):
                    out += whole(os.path.join(folder, m.group(1)), folders)
                    break
        else:
            out += line
    return out
a = sys.argv[1:]
folders = [a[i + 1] for i, w in enumerate(a) if w == "-I"]
text = whole(a[a.index("-Fo") - 1], folders)
open(a[a.index("-Fo") + 1], "w", encoding="utf-8").write(" ".join(w for w in a if w.startswith("-D")) + text)
if "warn" in text:
    print("a warning")
"""

    def setUp(self):
        folder = tempfile.TemporaryDirectory()
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name)
        self.shaders = self.root / "shaders"
        (self.shaders / "other").mkdir(parents=True)
        (self.root / "work").mkdir()
        (self.root / "dxc.py").write_text(self.COMPILER.replace("\\\\", "\\"), encoding="utf-8")
        self.put("a.hlsl", '#include "deep.hlsli"\nfloat a;\n')
        self.put("b.hlsl", "float b;\n")
        self.put("deep.hlsli", '#if 0\n  #  include "inner.hlsli"\n#endif\n#include "inner.hlsli"\n')
        self.put("inner.hlsli", "float i;\n")
        self.compiler = "compiler-1"
        self.options = []

    def put(self, name, text):
        (self.shaders / name).write_text(text, encoding="utf-8")

    def make(self):
        """(the shaders compiled, the bytes or fault of each)"""
        units = [(n, str(self.shaders / (n + ".hlsl")), ["-nologo"] + self.options, str(self.root / "work" / (n + ".out"))) for n in "ab"]
        sources = shader_cache.Sources([str(self.shaders)], [str(self.shaders)])
        real, runs = shader_cache.subprocess.run, []

        def run(command, **more):
            runs.append(command[-3])
            return real([sys.executable, str(self.root / "dxc.py")] + command[1:], **more)

        with mock.patch.object(shader_cache, "compiler_id", lambda _: self.compiler), mock.patch.object(shader_cache.subprocess, "run", run):
            made, _ = shader_cache.compile_all(units, "dxc", shader_cache.Store(str(self.root / "kept")), sources, str(self.root))
        return sorted(pathlib.Path(r).stem for r in runs), made

    def test_two_steps_that_keep_the_same_shader(self):
        store = shader_cache.Store(str(self.root / "kept"))
        path = self.root / "kept/key"
        store.put("key", b"shader")
        with mock.patch.object(shader_cache.time, "sleep", lambda _: None):
            with open(path, "rb"):                          # the other step reads it: Windows lets nobody put a file there
                store.put("key", b"shader")
                if os.name == "nt":
                    with self.assertRaises(PermissionError):
                        store.put("key", b"other")
        for left in (self.root / "kept").glob("*.tmp"):     # the refused one above
            left.unlink()
        self.assertEqual(store.get("key"), b"shader")
        writing, rest = self.root / "kept/a.1.1.tmp", self.root / "kept/b.1.1.tmp"
        writing.write_bytes(b"half")
        rest.write_bytes(b"half")
        os.utime(rest, (1, 1))
        store.prune()
        self.assertEqual((writing.exists(), rest.exists()), (True, False), "only the rests of builds long gone are taken away")

    def test_only_what_changed_is_compiled(self):
        self.assertEqual(self.make()[0], ["a", "b"])
        runs, first = self.make()
        self.assertEqual(runs, [], "nothing changed")
        os.utime(self.shaders / "a.hlsl", (0, 0))
        self.assertEqual(self.make()[0], [], "a time alone is no change")
        self.put("inner.hlsli", "float j;\n")
        runs, made = self.make()
        self.assertEqual(runs, ["a"], "a header two includes deep reaches the shader that reads it and no other")
        self.assertIn(b"float j;", made[0][0])
        self.put("inner.hlsli", "float i;\n")
        runs, made = self.make()
        self.assertEqual((runs, made), ([], first), "an edit taken back finds the earlier shader")
        self.options = ["-DMORE=1"]
        self.assertEqual(self.make()[0], ["a", "b"], "other options")
        self.compiler = "compiler-2"
        self.assertEqual(self.make()[0], ["a", "b"], "another compiler")

    def test_a_header_that_comes_to_stand_in_front(self):
        (self.shaders / "sub").mkdir()
        (self.shaders / "a.hlsl").unlink()
        self.put("a.hlsl", '#include "sub/middle.hlsli"\n')
        self.put("sub/middle.hlsli", '#include "inner.hlsli"\n')
        self.make()
        self.put("sub/inner.hlsli", "float nearer;\n")
        runs, made = self.make()
        self.assertEqual(runs, ["a"])
        self.assertIn(b"nearer", made[0][0])

    def test_a_deleted_or_unfollowed_include_takes_every_file(self):
        sources = shader_cache.Sources([str(self.shaders)], [str(self.shaders)])
        self.assertTrue(sources.closure(str(self.shaders / "a.hlsl"))[1])
        self.put("a.hlsl", "#define H \"b.hlsl\"\n#include H\n")
        sources = shader_cache.Sources([str(self.shaders)], [str(self.shaders)])
        files, followed = sources.closure(str(self.shaders / "a.hlsl"))
        self.assertFalse(followed)
        self.assertEqual(len(files), 4)
        (self.shaders / "inner.hlsli").unlink()
        self.put("a.hlsl", '#include "deep.hlsli"\n')
        self.assertFalse(shader_cache.Sources([str(self.shaders)], [str(self.shaders)]).closure(str(self.shaders / "a.hlsl"))[1])

    def test_a_damaged_or_half_written_file_is_compiled_again(self):
        _, first = self.make()
        kept = sorted((self.root / "kept").iterdir())
        self.assertEqual(len(kept), 2)
        kept[0].write_bytes(kept[0].read_bytes()[:-1])
        kept[1].write_bytes(kept[1].read_bytes()[:40] + b"X" + kept[1].read_bytes()[41:])
        runs, made = self.make()
        self.assertEqual((runs, made), (["a", "b"], first))

    def test_a_shader_with_a_message_is_never_kept(self):
        self.put("b.hlsl", "warn\n")
        for _ in range(2):
            runs, made = self.make()
            self.assertIn("b", runs)
            self.assertIsNone(made[1][0])
            self.assertIn("a warning", made[1][1])
        self.assertFalse((self.root / "work" / "b.out").exists(), "a refused shader leaves no object behind")

    def test_an_include_that_names_no_file_stops_the_build(self):
        self.put("a.hlsl", '#define H "b.hlsl"\n#include H\n')
        runs, made = self.make()
        self.assertEqual((runs, made[0][0]), (["b"], None))
        self.assertIn("names no file", made[0][1])

    def test_an_include_after_a_comment_or_inside_one(self):
        self.put("a.hlsl", '/* first */ #include "deep.hlsli"\n// #include "b.hlsl"\n// #include "gone.hlsl"\nfloat a; // "/*"\n#include "late.hlsli"\n')
        self.put("late.hlsli", "float l;\n")
        files, followed = shader_cache.Sources([str(self.shaders)], [str(self.shaders)]).closure(str(self.shaders / "a.hlsl"))
        self.assertTrue(followed, "a file that is only named in a comment need not be there")
        self.assertEqual([pathlib.Path(f).name for f in files], ["a.hlsl", "b.hlsl", "deep.hlsli", "inner.hlsli", "late.hlsli"])

    def test_the_depfile_names_what_was_read(self):
        path = self.root / "out.d"
        shader_cache.write_depfile(str(path), str(self.root / "out file.h"), [str(self.shaders / "b.hlsl"), str(self.shaders / "a.hlsl")])
        text = path.read_text(encoding="utf-8")
        self.assertIn("out\\ file.h: ", text)
        self.assertLess(text.index("a.hlsl"), text.index("b.hlsl"))
        self.assertNotIn("\\shaders", text)

    def test_the_programs_keys_hold_their_own_includes_alone(self):
        """The real sources: an include read by two materials is in the keys of those two, and one outside the folder is in its reader's."""
        folder = compile_programs.MATERIALS
        sources = shader_cache.Sources([folder], [folder, compile_programs.PROGRAMS])
        readers = {}
        for name in os.listdir(folder):
            if name.endswith(".hlsl"):
                path = os.path.join(folder, name)
                self.assertEqual(sources.refused(path), [])
                files, followed = sources.closure(path)
                self.assertTrue(followed, name)
                for f in files[1:]:
                    readers.setdefault(os.path.basename(f), set()).add(name)
        self.assertEqual(readers["snow_core.hlsli"], {"snow_field.hlsl", "snow_surface.hlsl"})
        self.assertIn("fur.hlsl", readers["rt_fur.hlsli"])
        self.assertIn("big_bubble.hlsl", readers["bubble_film.hlsli"])

    def test_a_stage_is_kept_for_its_compiler_and_options_alone(self):
        """Another option, or a compiler of other bytes under the same name that says the same version, makes every stage again (D-46)."""
        with tempfile.TemporaryDirectory() as t:
            compiler = pathlib.Path(shutil.copy(sys.executable, t))
            library = pathlib.Path(t) / "dxcompiler.dll"
            kept = compile_programs.DXC, compile_programs.FXC, compile_programs.command_of, shader_cache.subprocess.run
            try:
                compile_programs.DXC = compile_programs.FXC = str(compiler)
                shader_cache.subprocess.run = lambda *a, **k: subprocess.CompletedProcess(a, 0, b"dxcompiler 1.9", b"")
                for backend in ("dxil", "dxbc"):
                    library.write_bytes(b"one")
                    first = compile_programs.tool_id_of(backend)
                    self.assertEqual(compile_programs.tool_id_of(backend), first)
                    library.write_bytes(b"two")
                    self.assertNotEqual(compile_programs.tool_id_of(backend), first)
                    library.write_bytes(b"one")
                    compile_programs.command_of = lambda *a: [w.replace("O3", "O1") for w in kept[2](*a)]
                    self.assertNotEqual(compile_programs.tool_id_of(backend), first)
                    compile_programs.command_of = kept[2]
            finally:
                compile_programs.DXC, compile_programs.FXC, compile_programs.command_of, shader_cache.subprocess.run = kept

    def test_kept_stages(self):
        container = b"DXBC" + bytes(20) + struct.pack("<I", 40) + bytes(12)
        self.assertTrue(compile_programs.whole(container))
        self.assertFalse(compile_programs.whole(container[:-1]))
        self.assertFalse(compile_programs.whole(bytes(40)))
        self.assertTrue(compile_programs.whole(struct.pack("<II", 0x07230203, 1)))
        self.assertFalse(compile_programs.whole(struct.pack("<II", 0x07230203, 1)[:-1]))
        kept = self.root / "kept"
        kept.mkdir()
        for n, name in enumerate(("live", "oldest", "older", "newest")):
            (kept / name).write_bytes(bytes(10))
            os.utime(kept / name, (n, n))
        compile_programs.drop_spare(str(kept), {"live"}, 20)
        self.assertEqual(sorted(os.listdir(kept)), ["live", "newest", "older"])
        compile_programs.drop_spare(str(kept), {"live"}, 0)
        self.assertEqual(os.listdir(kept), ["live"])

    def test_the_tracers_keys_hold_every_include(self):
        """The real sources: every shader's includes are followed, so none falls back to the whole folder."""
        import importlib.util
        path = HERE / "compile_rt_shaders.py"
        text = path.read_text(encoding="utf-8").replace("sys.exit(main())", "")
        spec = importlib.util.spec_from_loader("rt_compile", loader=None)
        module = importlib.util.module_from_spec(spec)
        module.__file__ = str(path)
        exec(compile(text, str(path), "exec"), module.__dict__)
        rows = module.rows_of(os.path.join(module.SOURCES, "shaders.tsv"))
        units, sources = module.units_of("spirv", rows, "work", "")
        self.assertGreater(len(units), 50)
        for label, source, _, _ in units:
            self.assertTrue(sources.closure(source)[1], label)
        table = [b"one", b"twotwo"]
        packed = module.dev_file(table)
        self.assertEqual(packed[:12], b"NBRTSH01" + struct.pack("<I", 2))
        for n, data in enumerate(table):
            at, size = struct.unpack_from("<II", packed, 12 + 8 * n)
            self.assertEqual((at % 16, packed[at:at + size]), (0, data))


class SpirvIndices(unittest.TestCase):
    """A module that reads component [index] of a float3, the index worked out from a thread's place x, 0 to 7."""
    MIN, MAX, SUB, AND, LESS = 38, 41, 130, 199, 176
    NUMBERS = {n: 40 + n for n in range(10)}
    X, INDEX, READ, COLOUR = 60, 61, 62, 32

    def module(self, *steps, only_below=None):
        """`steps`: (operation, number) on x in turn; `only_below`: the read is behind a branch, taken when the index is less."""
        words = []

        def add(op, *operands):
            words.extend([(len(operands) + 1) << 16 | op, *operands])
        n = self.NUMBERS
        add(16, 30, 17, 8, 8, 1)  # OpExecutionMode LocalSize
        add(71, 10, 11, 27)  # OpDecorate BuiltIn LocalInvocationId
        for t in ((19, 1), (33, 2, 1), (21, 3, 32, 0), (22, 4, 32), (23, 5, 4, 3), (32, 6, 7, 5), (32, 7, 7, 4), (23, 8, 3, 3), (32, 9, 1, 8),
                  (20, 11), (32, 12, 1, 3)):
            add(*t)
        for value, i in n.items():
            add(43, 3, i, value)
        add(59, 9, 10, 1)
        add(54, 1, 30, 0, 2)
        add(248, 31)
        add(59, 6, self.COLOUR, 7)
        add(65, 12, 13, 10, n[0])
        add(61, 3, self.X, 13)
        value, next_id = self.X, 70
        for op, number in steps:
            if op in (self.MIN, self.MAX):
                add(12, 3, next_id, 14, op, value, n[number])
            else:
                add(op, 3, next_id, value, n[number])
            value, next_id = next_id, next_id + 1
        if only_below is not None:
            add(self.LESS, 11, 15, value, n[only_below])
            add(247, 34, 0)
            add(250, 15, 33, 34)
            add(248, 33)
        add(65, 7, self.READ, self.COLOUR, value)
        add(61, 4, 63, self.READ)
        if only_below is not None:
            add(249, 34)
            add(248, 34)
        add(253)
        add(56)
        return struct.pack("<%dI" % (5 + len(words)), 0x07230203, 0x10300, 0, 100, 0, *words)

    def test_an_index_that_can_be_past_the_end_is_refused(self):
        refused = spirv_index_check.refused
        # The game's bloom of 2.0.0: c[min(channel, 3) - 1] (reports 82 and 83).
        self.assertEqual(refused(self.module((self.MIN, 3), (self.SUB, 1))), ["an index into the 3 values of %32: it can be -1 to 2"])
        self.assertEqual(refused(self.module()), ["an index into the 3 values of %32: it can be 0 to 7"])
        self.assertEqual(refused(self.module((self.MIN, 3))), ["an index into the 3 values of %32: it can be 0 to 3"])
        self.assertEqual(refused(self.module(only_below=4)), ["an index into the 3 values of %32: it can be 0 to 3"])

    def test_an_index_that_stays_inside_is_not(self):
        for steps in ([(self.MIN, 2)], [(self.AND, 1)], [(self.MAX, 1), (self.MIN, 3), (self.SUB, 1)]):
            self.assertEqual(spirv_index_check.refused(self.module(*steps)), [], steps)
        self.assertEqual(spirv_index_check.refused(self.module(only_below=3)), [])

    def test_a_refused_file_is_made_again(self):
        """The utility shaders' file as the tool writes it; a file without a shader is no pass."""
        def header(data):
            return "constexpr std::uint32_t g_spirv_Test[] = {%s};\n" % ",".join(map(str, struct.unpack("<%dI" % (len(data) // 4), data)))
        with tempfile.TemporaryDirectory() as t:
            path = pathlib.Path(t) / "utility_spirv_data.h"
            for text, kept in ((header(self.module((self.MIN, 2))), True), (header(self.module((self.MIN, 3))), False), ("", False)):
                path.write_text(text, encoding="ascii")
                with mock.patch.object(sys, "argv", ["spirv_index_check.py", "--remove", str(path)]), contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(spirv_index_check.main(), 0 if kept else 1)
                self.assertEqual(path.exists(), kept)


if __name__ == "__main__":
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("dev_tools_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
