"""settings_table_test.py: tools/settings_table.py refuses each way the list, the table and the code can come apart.

The check passes on a copy of the tree's own files; then each fault below is put into that copy alone and must be refused
with a line that names it.
"""
import pathlib
import shutil
import sys
import tempfile
import unittest

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools"))
import settings_table  # noqa: E402

LIST, TABLE = settings_table.LIST, settings_table.TABLE
RENDER, RUNTIME = "runtime/src/render/render_config.cpp", "runtime/src/runtime_settings.cpp"
MENU = "runtime/src/ui/native_settings.cpp"
GUIDE, CONTROLS = settings_table.GUIDE, settings_table.CONTROLS
CURVE = "| `stick_curve` | Controllers |"
APP = "platform/android/app/src/main/java/Planted.kt"
SHARPNESS = 'SETTING_CONFIG(Sharpness, render.sharpness, "sharpness", Whole(0u, 100u, 10u), Graphics, Sharpness, Now, "-yy", "Sharpening (0-100)", "")\n'

# (what is wrong, file, old text or None to append, new text, a word of the line that must say it)
FAULTS = [
    ("a setting added to the list only", LIST, SHARPNESS,
     SHARPNESS + SHARPNESS.replace("Sharpness,", "Planted,").replace('"sharpness"', '"planted"'), "planted (config): no row"),
    ("a setting taken from the list only", LIST, SHARPNESS, "", "row sharpness (config): the list has no such setting"),
    ("a key listed twice", LIST, SHARPNESS, SHARPNESS + SHARPNESS, "sharpness is listed twice"),
    ("a setting on another page", LIST, SHARPNESS, SHARPNESS.replace("Graphics", "Display"), "row sharpness: page"),
    ("a setting counted with another row", LIST, SHARPNESS, SHARPNESS.replace("Graphics, Sharpness", "Graphics, Bloom"),
     "row sharpness: row"),
    ("another scope", LIST, SHARPNESS, SHARPNESS.replace("Now", "Rebuild"), "row sharpness: scope"),
    ("an unknown scope", LIST, SHARPNESS, SHARPNESS.replace("Now", "Sometime"), "no scope Sometime"),
    ("no label", LIST, SHARPNESS, SHARPNESS.replace('"Sharpening (0-100)"', '"-"'), "offered without a label"),
    ("a mark that is none", LIST, SHARPNESS, SHARPNESS.replace('"-yy"', '"-x-"'), "not three of y n s -"),
    ("a line with a part too few", LIST, SHARPNESS, SHARPNESS.replace("Now, ", ""), "with 9 parts, not 10"),
    ("a table edited by hand", TABLE, "\tSharpening (0-100)\n", "\tSharpness\n", "row sharpness: label"),
    ("an old key read and not listed", RENDER, '        if (key == "enhanced_lighting")',
     '        if (key == "planted_key") return true;\n        if (key == "enhanced_lighting")', "names planted_key"),
    ("an old key listed and not read", RENDER, 'if (key == "enhanced_lighting")', 'if (key == "per_pixel_lighting")',
     "enhanced_lighting (config): its reader names no such key"),
    ("a line of runtime_settings.ini not listed", RUNTIME, 'if (key == "audio_sound_output") {',
     'if (key == "planted_output") return;\n    if (key == "audio_sound_output") {', "names planted_output"),
    ("the Android app writes a setting it is not listed for", APP, None, 'fun f() { values["bloom"] = "0" }\n',
     "the Android app writes bloom"),
    ("a setting said to be the Android app's", LIST, SHARPNESS, SHARPNESS.replace('"-yy"', '"yyy"'),
     "sharpness says Android y"),
    ("the menu counting a change itself", MENU, None,
     "bool planted() { return s_settings_draft.sharpness != s_settings_base.sharpness; }\n", "compares settings itself"),
    ("a tune name the guide leaves out", CONTROLS, 'name == "stick_curve"', 'name == "stick_curve" || name == "planted_tune"',
     "tune.SCHEME.planted_tune"),
    ("a guide row the controls file does not read", GUIDE, CURVE, "| `planted_row` | Controllers | `0` | `0` |\n" + CURVE,
     "has planted_row"),
    ("a tune row taken from the guide", GUIDE, CURVE, "| stick curve | Controllers |", "tune.SCHEME.stick_curve"),
    ("a menu page the guide does not name", MENU, '"ADVANCED", "ACCESSIBILITY"}', '"ADVANCED", "ACCESSIBILITY", "PLANTED"}',
     "the page PLANTED"),
    ("a page named in the guide that the menu does not have", GUIDE, "**SYSTEM**, and **ACCESSIBILITY**",
     "**SYSTEM**, **PLANTED**, and **ACCESSIBILITY**", "names PLANTED"),
]


class SettingsTable(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.folder.name)
        for path in (LIST, TABLE, RENDER, RUNTIME, MENU, GUIDE, CONTROLS):
            (self.root / path).parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(TREE / path, self.root / path)

    def tearDown(self):
        self.folder.cleanup()

    def test_the_tree_holds(self):
        self.assertEqual(settings_table.check(str(TREE)), [])
        self.assertEqual(settings_table.check(str(self.root)), [])

    def test_each_fault_is_refused(self):
        for name, path, old, new, word in FAULTS:
            with self.subTest(name):
                file = self.root / path
                was = file.read_bytes() if file.exists() else None
                text = (was or b"").decode("utf-8").replace("\r\n", "\n")
                if old is None:
                    text += new
                else:
                    self.assertEqual(text.count(old), 1, "the place of the fault")
                    text = text.replace(old, new)
                file.parent.mkdir(parents=True, exist_ok=True)
                file.write_bytes(text.encode("utf-8"))
                said = settings_table.check(str(self.root))
                self.assertTrue(any(word in line for line in said), "%s: %s" % (name, said[:4]))
                if was is None:
                    file.unlink()
                else:
                    file.write_bytes(was)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
