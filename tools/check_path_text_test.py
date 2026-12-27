# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""check_path_text.py's own checks, run by ctest (galaxy_path_text_check_tests): the calls that throw are refused in the product's
sources, in each form they had, and not in a comment, a test, another system's file or a value that is no path."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import check_path_text as checker  # noqa: E402


def verdict(name, text):
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder).resolve()
        for file, content in {"runtime/src/other.cpp": "int x;\n", name: text}.items():
            (root / file).parent.mkdir(parents=True, exist_ok=True)
            (root / file).write_text(content, encoding="utf-8", newline="\n")
        with contextlib.redirect_stdout(io.StringIO()) as said:
            return checker.main(["--root", str(root)]), said.getvalue()


class PathText(unittest.TestCase):
    def test_each_form_is_refused(self):
        for line in ("const std::u8string text = path.u8string();", "x = file.lexically_relative(root).generic_u8string();",
                     "std::string extension = file.extension().string();", "const std::string name = it->path().filename().string();",
                     'fprintf(stderr, "%s", folder.string().c_str());', "a = file.lexically_relative(dir).generic_string();"):
            for name in ("runtime/src/mods.cpp", "runtime/include/galaxy/x.h", "native/host/x.cpp"):
                code, said = verdict(name, "// one\n" + line + "\n")
                self.assertEqual((code, f"{name}:2:" in said), (1, True), line)

    def test_what_is_no_such_call_passes(self):
        for name, line in (("runtime/src/a.cpp", "x = 1;  // path.string() throws"), ("runtime/src/a.cpp", "if (item.string() != nullptr) return *file.string();"),
                           ("runtime/src/a_tests.cpp", "x = path.u8string();"), ("runtime/src/a_linux.cpp", "x = path.string();"),
                           ("platform/ios/a.cpp", "x = path.string();"), ("runtime/include/galaxy/path_text.h", "x = path.u8string();"),
                           ("runtime/src/a.cpp", "x = galaxy::path_text(file.extension());"),
                           ("runtime/src/save_files.cpp", "std::cerr << path.filename().string();")):
            self.assertEqual(verdict(name, line + "\n")[0], 0, line)

    def test_an_empty_tree_is_no_pass(self):
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(checker.main(["--root", folder]), 1)


if __name__ == "__main__":
    unittest.main()
