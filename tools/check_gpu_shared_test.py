"""check_gpu_shared.py's own checks, run by ctest (galaxy_gpu_shared_check_tests): a small tree with a program for each of
three GPU APIs passes, and each planted fault is refused (a shared library that includes a header asking for the API, at any
depth, behind LINK_ONLY and TARGET_OBJECTS; one that asks itself; a header without the guard), and only for a program of
another API than the library's. The same for any other compile switch: a header that gets two answers in one program is refused,
at any depth, and one that gives a switch its value itself is not."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import check_gpu_shared as checker  # noqa: E402

BACKEND = '#include "galaxy/render/gpu_api.h"\n#if defined(NEBULA_GPU_VULKAN)\nstruct Chunk { int a, b; };\n#else\nstruct Chunk { int a; };\n#endif\n'
FILES = {
    "runtime/include/galaxy/render/gpu_api.h": "#if defined(NEBULA_GPU_NONE)\n#error no\n#endif\n",
    "runtime/include/galaxy/render/backend.h": BACKEND,
    "runtime/include/galaxy/render/pack.h": '#include "galaxy/render/backend.h"\n',
    "runtime/include/galaxy/render/plain.h": "struct Plain { int a; };\n",
    "runtime/src/codecs.cpp": '#include "galaxy/render/plain.h"\n',
    "runtime/src/objects.cpp": '#include "galaxy/render/plain.h"\n',
    "runtime/src/render.cpp": '#include "galaxy/render/pack.h"\n',
    "native/host/main.cpp": '#include "galaxy/render/pack.h"\n',
}
APIS = {"d3d12": "", "vk": "NEBULA_GPU_VULKAN", "d3d11": "NEBULA_GPU_D3D11=1"}


class Tree:
    def __enter__(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.folder.name).resolve()
        for name, text in FILES.items():
            self.write(name, text)
        self.targets = {}
        self.target("codecs", "STATIC_LIBRARY", "runtime/src/codecs.cpp", ["(TARGET_OBJECTS:objects)"], "")
        self.target("objects", "OBJECT_LIBRARY", "runtime/src/objects.cpp", [], "")
        for api, definition in APIS.items():
            self.target("render_" + api, "STATIC_LIBRARY", "runtime/src/render.cpp", ["(LINK_ONLY:codecs)"], definition)
            self.target("program_" + api, "EXECUTABLE", "native/host/main.cpp", ["render_" + api], definition)
        return self

    def __exit__(self, *rest):
        self.folder.cleanup()

    def write(self, name, text):
        path = self.root / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8")

    def target(self, name, kind, source, links, definition):
        self.targets[name] = {"type": kind, "links": ";".join(links), "folder": self.root.as_posix(), "sources": source,
                              "definitions": definition, "includes": (self.root / "runtime/include").as_posix()}

    def check(self):
        table = self.root / "targets.tsv"
        table.write_text("".join(f"{name}\t{field}\t{value}\n" for name, fields in self.targets.items()
                                 for field, value in fields.items()), encoding="utf-8")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            code = checker.main(["--targets", str(table), "--root", str(self.root)])
        return code, out.getvalue()


class GpuShared(unittest.TestCase):
    def refused(self, tree, *words):
        code, said = tree.check()
        self.assertEqual(code, 1, said)
        for word in words:
            self.assertIn(word, said)
        return said

    def test_shared_code_that_names_no_gpu_type_passes(self):
        with Tree() as tree:
            code, said = tree.check()
            self.assertEqual(code, 0, said)
            self.assertIn("programs for 3 GPU API(s), 2 libraries", said)

    def test_a_shared_source_with_a_gpu_header_is_refused(self):
        with Tree() as tree:
            tree.write("runtime/src/codecs.cpp", '#include "galaxy/render/pack.h"\n')
            said = self.refused(tree, "codecs is compiled for Direct3D 12", "program_vk, program_d3d11",
                                "runtime/src/codecs.cpp -> runtime/include/galaxy/render/pack.h -> runtime/include/galaxy/render/backend.h")
            self.assertNotIn("program_d3d12", said)

    def test_a_shared_objects_source_is_read_too(self):
        with Tree() as tree:
            tree.write("runtime/src/objects.cpp", "#include <galaxy/render/backend.h>\n")
            self.refused(tree, "objects is compiled for Direct3D 12")

    def test_a_shared_source_that_asks_itself_is_refused(self):
        with Tree() as tree:
            tree.write("runtime/src/codecs.cpp", "#if 1 && \\\n    defined(NEBULA_GPU_D3D11)\nint a;\n#endif\n")
            self.refused(tree, "but runtime/src/codecs.cpp asks for the API")

    def test_a_library_built_for_one_api_in_a_program_of_another_is_refused(self):
        with Tree() as tree:
            tree.targets["program_d3d12"]["links"] = "render_vk"
            self.refused(tree, "render_vk is compiled for NEBULA_GPU_VULKAN and linked into program_d3d12")

    def test_a_header_without_the_guard_is_refused(self):
        with Tree() as tree:
            tree.write("runtime/include/galaxy/render/backend.h", BACKEND.split("\n", 1)[1])
            self.refused(tree, "backend.h asks for the GPU API and does not include galaxy/render/gpu_api.h")

    SWITCH = "struct Held {\n#if defined(NEBULA_EXTRA)\n    int more;\n#endif\n    int a;\n};\n"

    def test_a_switch_that_changes_a_type_in_half_a_program_is_refused(self):
        for definition in ("NEBULA_EXTRA=1", "-DNEBULA_EXTRA", "NEBULA_EXTRA="):
            with self.subTest(definition), Tree() as tree:
                tree.write("runtime/include/galaxy/render/deep.h", self.SWITCH)
                tree.write("runtime/include/galaxy/render/plain.h", '#include "galaxy/render/deep.h"\n')
                tree.write("native/host/main.cpp", "#include <galaxy/render/plain.h>\n")
                tree.targets["codecs"]["definitions"] = definition
                self.refused(tree, "runtime/include/galaxy/render/deep.h asks for NEBULA_EXTRA", "in codecs", "nothing in ",
                             "and 2 more")

    def test_a_switch_with_two_values_is_refused(self):
        with Tree() as tree:
            tree.write("runtime/include/galaxy/render/plain.h", "#if NEBULA_SIDE > 4\nstruct Plain { int a[8]; };\n#endif\n")
            tree.targets["codecs"]["definitions"] = "NEBULA_SIDE=8"
            tree.targets["objects"]["definitions"] = "NEBULA_SIDE=4"
            self.refused(tree, "asks for NEBULA_SIDE, which is 4 in objects and 8 in codecs")

    def test_a_switch_every_part_answers_alike_passes(self):
        with Tree() as tree:
            tree.write("runtime/include/galaxy/render/plain.h", self.SWITCH)
            for target in tree.targets.values():
                target["definitions"] = ";".join(filter(None, [target["definitions"], "NEBULA_EXTRA=1"]))
            code, said = tree.check()
            self.assertEqual(code, 0, said)

    def test_a_header_that_gives_the_value_itself_asks_for_nothing(self):
        with Tree() as tree:
            tree.write("runtime/include/galaxy/render/plain.h", "#ifndef NOMINMAX\n#define NOMINMAX\n#endif\n#ifndef NEBULA_SIDE\n"
                       "#define NEBULA_SIDE 8  // a side\n#endif\n#if NEBULA_SIDE > 4\nstruct Plain { int a[8]; };\n#endif\n")
            tree.targets["codecs"]["definitions"] = "NOMINMAX;NEBULA_SIDE=8"
            code, said = tree.check()
            self.assertEqual(code, 0, said)
            tree.targets["codecs"]["definitions"] = "NEBULA_SIDE=2"
            self.refused(tree, "asks for NEBULA_SIDE, which is 2 in codecs and 8 in objects")

    def test_a_list_without_programs_is_no_pass(self):
        with Tree() as tree:
            tree.targets.clear()
            self.assertEqual(tree.check()[0], 2)


if __name__ == "__main__":
    unittest.main()
