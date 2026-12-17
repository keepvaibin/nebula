"""pages_test.py: a change of Nebula's menu plays the tests that work the menu (mods/pages; gate.py page_tests, scope.tsv's group modui).

The menu of 12-10 moved the rows 21 tests counted; the landing played no mod test, and 63 failures stood for two days (M-178). Each case
below refuses one way back to that."""
import argparse
import contextlib
import io
import json
import pathlib
import shutil
import sys
import tempfile
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import scope  # noqa: E402

TREE = HERE.parents[2]
MENU = ("native/petari/src/Game/Screen/NebulaModPanels.cpp", "native/petari/src/Game/Screen/NebulaSettingsMenu.cpp",
        "runtime/src/ui/native_settings.cpp", "runtime/src/ui/menu_steps.cpp", "runtime/include/galaxy/ui/menu_steps.h",
        "tests/mods/import/6101-import-good/test.json")


class Table(unittest.TestCase):
    def test_every_file_of_the_menu_is_there_and_names_the_group(self):
        table = scope.read_table()
        for path in MENU:
            self.assertTrue((TREE / path).is_file(), path + " moved: name its new place here and in scope.tsv")
            self.assertIn("modui", scope.plan_for([path], table).groups, path)
        self.assertNotIn("modui", scope.plan_for(["docs/a.md"], table).groups)


class Chosen(unittest.TestCase):
    def select(self, changed, text, *more):
        """The checks of a landing whose scope text is `text` and whose changed files are `changed`."""
        with tempfile.TemporaryDirectory() as folder:
            args = gate.parser().parse_args(["--main", "--scope", text, "--work", folder, "--build-root", folder, "--live", folder, "--board", "",
                                             "--status", "", *more])
            args.mode = gate.LAND_LEVEL
            plan, why = gate.scope_plan(args, lambda: (changed, None) if changed is not None else ([], "no base"))
            self.assertIsNone(why)
            with contextlib.redirect_stdout(io.StringIO()):
                return gate.landing_selection(args, plan, [], {}, {})

    def test_a_landing_of_the_menu_plays_them_whatever_its_scope_says(self):
        for changed, text in ((["runtime/src/ui/native_settings.cpp"], "repo"), ([], "modui"), (None, "repo,modui")):
            chosen = self.select(changed, text)
            self.assertIn(gate.PAGES_CHECK, chosen, (changed, text))
            self.assertIn("build/windows", chosen, "with the build they need")
        self.assertIn(gate.PAGES_CHECK, self.select(["runtime/src/ui/native_settings.cpp"], "repo", "--mods", "off"), "as M-178's landing was run")
        self.assertNotIn(gate.PAGES_CHECK, self.select(["docs/a.md"], "repo"))

    def test_a_run_of_every_suite_plays_them_once(self):
        for mods, selected, want in (("full", None, False), ("short", None, True), ("off", None, True), ("full", {gate.PAGES_CHECK}, True)):
            seen = []
            g = argparse.Namespace(dry=False, mods=mods, level="main", args=argparse.Namespace(changed=None),
                                   wanted=lambda name, needs=(), selected=selected: selected is None or name in selected,
                                   check=lambda name, fn, needs=(): seen.append(name))
            gate.pages_lane(g)()
            self.assertEqual(seen, [gate.PAGES_CHECK] if want else [], (mods, selected))

    def test_it_starts_the_game(self):
        self.assertTrue(gate.run_starts_game({gate.PAGES_CHECK}), "the machine is asked for room first")


class Tests(unittest.TestCase):
    def test_the_trees_tests(self):
        names = gate.page_tests()
        for name in ("import/6101-import-good", "consent/6401-import", "blocklist/6604-block", "aftercrash/6702-start-crash-next",
                     "modlog/3127-page-keys", "safestart/6604-notice-wide", "harness/11-import-matches-check"):
            self.assertIn(name, names)
        self.assertLess(len(names), 60, "the menu's tests, not every mod test")

    def test_which(self):
        with tempfile.TemporaryDirectory() as folder:
            root = pathlib.Path(folder)
            for name, test in (("s/1-keys", {"steps": [{"at": 5, "key": "enter"}]}), ("s/2-step", {"steps": [{"press": "Mods.Import"}]}),
                               ("s/3-opens", {"settings": "mods", "steps": []}), ("t/4-changed", {}), ("t/5-same", {})):
                (root / name).mkdir(parents=True)
                (root / name / "test.json").write_text(json.dumps(test), encoding="utf-8")
            (root / "t" / "6-broken").mkdir()
            (root / "t" / "6-broken" / "test.json").write_text("{", encoding="utf-8")
            self.assertEqual(gate.page_tests(root), ["s/2-step", "s/3-opens"])
            self.assertEqual(gate.page_tests(root, ["tests/mods/t/4-changed/ref/a.png", "tests/mods/t/6-broken/test.json", "tests/mods/quick.json",
                                                    "tests/mods/gone/7-removed/test.json"]),
                             ["s/2-step", "s/3-opens", "t/4-changed", "t/6-broken"], "a broken one is played, so its fault is said")

    def test_the_check_plays_them_by_name_and_none_is_no_pass(self):
        played = []

        def mod_tests(g, renderer, label, only):
            played.append((renderer, label, only))
            return lambda log: (True, "ok", None)
        g = argparse.Namespace(args=argparse.Namespace(changed=["tests/mods/t/4/test.json"]))
        with mock.patch.object(gate, "mod_tests", mod_tests), mock.patch.object(gate, "page_tests", lambda changed: ["s/2"] + changed):
            self.assertTrue(gate.pages_check(g)("log")[0])
        self.assertEqual(played, [("d3d12", "mods-pages", ["s/2", "tests/mods/t/4/test.json"])])
        with mock.patch.object(gate, "page_tests", lambda changed: []):
            passed, why, _, kind = gate.pages_check(g)("log")
        self.assertEqual((passed, kind), (False, "tool"), why)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
