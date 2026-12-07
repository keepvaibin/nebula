"""nebula_text_test.py: tools/nebula_text.py's host-text check (P-369, P-086).

The tree's own check passes: the table's .inc matches it, every capital text the host hands the settings menu has a row,
and every cell reads as its language. A name handed to an environment call (LUMA_HARNESS_PLAN) is no text; a capital
text beside it is still found, so a text with no row is not let through. No game, no build, no network.

    python -X utf8 -I tools/gate/tests/nebula_text_test.py
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import nebula_text  # noqa: E402


class NebulaTextTest(unittest.TestCase):
    def literals(self, source):
        root = pathlib.Path(tempfile.mkdtemp(prefix="nebula-text-"))
        self.addCleanup(shutil.rmtree, root, True)
        (root / "host.cpp").write_text(source, encoding="utf-8")
        return list(nebula_text.host_literals(str(root), ["host.cpp"]))

    def test_the_trees_check_passes(self):
        done = subprocess.run([sys.executable, "-X", "utf8", "-I", str(ROOT / "tools" / "nebula_text.py"), "--check"],
                              capture_output=True, text=True, encoding="utf-8")
        self.assertEqual(done.returncode, 0, done.stdout + done.stderr)

    def test_an_environment_name_is_no_text(self):
        source = ('const bool a = std::getenv("LUMA_HARNESS_PLAN") != nullptr;\n'
                  'const bool b = GetEnvironmentVariableA("LUMA_HARNESS_PLAN", nullptr, 0) != 0;\n'
                  'SetEnvironmentVariableW(L"NEBULA_SOME_NAME", L"1");\n'
                  'setenv( "NEBULA_OTHER", "1", 1);\n')
        self.assertEqual(self.literals(source), [])

    def test_a_text_beside_an_environment_call_is_still_found(self):
        source = ('if (std::getenv("LUMA_HARNESS_PLAN")) message = "NO MODS FOLDER";\n'
                  'show("THE IMPORT FAILED");\n')
        self.assertEqual(self.literals(source), ["NO MODS FOLDER", "THE IMPORT FAILED"])

    def test_a_text_with_no_row_is_missing(self):
        ids = {cells[0] for cells in nebula_text.table_rows()}
        self.assertEqual(nebula_text.host_missing("A TEXT NO ROW HAS", ids), ["A TEXT NO ROW HAS"])
        self.assertEqual(nebula_text.host_missing("AN IMPORT IS RUNNING: TRY AGAIN WHEN IT ENDS", ids), [])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
