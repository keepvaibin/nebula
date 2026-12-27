# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""check_file_moves.py's own checks, run by ctest (galaxy_file_moves_check_tests): a move of a single try is refused in the product's
sources, and not in a comment, a test or a line that is listed."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import check_file_moves as checker  # noqa: E402


def verdict(name, text):
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder).resolve()
        for file, content in {"runtime/src/other.cpp": "int x;\n", name: text}.items():
            (root / file).parent.mkdir(parents=True, exist_ok=True)
            (root / file).write_text(content, encoding="utf-8", newline="\n")
        with contextlib.redirect_stdout(io.StringIO()) as said:
            return checker.main(["--root", str(root)]), said.getvalue()


class FileMoves(unittest.TestCase):
    def test_a_single_try_is_refused(self):
        for line in ("fs::rename(staging, folder, error);", "    std::filesystem::rename(part, path);", "if (!MoveFileExW(a, b, 0)) return false;"):
            for name in ("runtime/src/mod_import.cpp", "runtime/include/galaxy/x.h", "native/host/x.cpp"):
                code, said = verdict(name, "// one\n" + line + "\n")
                self.assertEqual((code, f"{name}:2:" in said), (1, True), line)

    def test_what_may_stay_passes(self):
        for name, line in (("runtime/src/a.cpp", "io::move_path(part, path, error);"), ("runtime/src/a.cpp", "x = 1;  // fs::rename(a, b) gives up"),
                           ("runtime/src/a_tests.cpp", "fs::rename(a, b);"), ("runtime/src/atomic_file.cpp", "std::filesystem::rename(from, to, said);"),
                           ("runtime/src/a.cpp", "from.in.rename(from.name, to.in, to.name);"),
                           ("runtime/src/runtime_settings.cpp", "std::filesystem::rename(path, aside, error);")):
            self.assertEqual(verdict(name, line + "\n")[0], 0, line)

    def test_an_empty_tree_is_no_pass(self):
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()):
            self.assertEqual(checker.main(["--root", folder]), 1)


if __name__ == "__main__":
    unittest.main()
