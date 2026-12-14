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

    def test_every_package_carries_the_fonts(self):
        # An app without them draws the 14 languages with the disc's own font, which lacks most of their characters.
        for script in ("installer/build-native-setup.ps1", "installer/package-linux.sh", "platform/android/build_apk.ps1",
                       "platform/apple/build_macos.sh", "platform/ios/build_ios.sh"):
            lines = [line for line in (ROOT / script).read_text(encoding="utf-8").splitlines() if not line.lstrip().startswith("#")]
            self.assertTrue(any("nebula-fonts.pak" in line for line in lines), script + " puts no nebula-fonts.pak in its package")

    def scanned(self, scan, source):
        root = pathlib.Path(tempfile.mkdtemp(prefix="nebula-text-"))
        self.addCleanup(shutil.rmtree, root, True)
        (root / "host.cpp").write_text(source, encoding="utf-8")
        return list(scan(str(root), ["host.cpp"]))

    def test_a_piece_joined_with_a_number_is_found(self):
        source = ('text = "ADDED " + std::to_string(n);\n'
                  'text += ", " + std::to_string(m) + " NOT VALID";\n'
                  'return "NOTHING JOINED";\n')
        self.assertEqual(self.scanned(nebula_text.joined_pieces, source), ["ADDED 0", "0 NOT VALID"])
        ids = {cells[0] for cells in nebula_text.table_rows()}
        self.assertEqual(nebula_text.host_missing("ADDED 2, UPDATED 3, 4 ALREADY HERE, 5 FILE(S) NOT MII DATA", ids), [])
        self.assertEqual(nebula_text.host_missing("MISLAID 2", ids), ["MISLAID 2"])

    def test_why_anti_aliasing_does_not_run_is_found(self):
        source = ('set_reason(status_.skip_reason, lost ? "DEVICE LOST" : "NO MEMORY");\n'
                  'fail(AaRun::kNone, "SELF-TEST");\n'
                  'other("NOT A REASON");\n')
        self.assertEqual(self.scanned(nebula_text.reasons, source), ["DEVICE LOST", "NO MEMORY", "SELF-TEST"])

    def test_texts_joined_where_the_menu_does_not_split_are_found(self):
        source = 'message = message + ". " + problem;\nmessage += "; " + problem;\n// a "; " in a comment\n'
        self.assertEqual(self.scanned(nebula_text.unsplit_joins, source), ["host.cpp:2"])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
