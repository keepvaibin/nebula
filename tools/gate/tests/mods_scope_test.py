"""mods_scope_test.py: a landing that changes the mod engine, a mod test or the program that plays them plays mod tests (A4-05's policy, ended by
the owner's order of 2026-12-16). Before it, 0 of the 41 checks of a landing of runtime/src/luma_hooks.cpp were a mod test."""
import argparse
import ast
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import scope  # noqa: E402

TREE = HERE.parents[2]
LANES = {"mods/d3d12", "mods/vulkan", "mods/d3d11"}
REACH = ["runtime/src/luma.cpp", "tests/mods/anim-play/3611-anim-once/test.json", "tools/lumacore/mod_tests.py", "tools/lumacore/lumalink.commit",
         "native/petari/src/Game/System/LumaEvents.cpp", "crates/luma-validate/src/lib.rs", "tests/mods/quick.json"]


def engine():
    """ENGINE of mod_tests.py, read and not run; None in a tree whose runner has no --changed yet."""
    for node in ast.parse(gate.MOD_TESTS.read_text(encoding="utf-8")).body:
        if isinstance(node, ast.Assign) and getattr(node.targets[0], "id", "") == "ENGINE":
            return ast.literal_eval(node.value)
    return None


class Landing(unittest.TestCase):
    def chosen(self, changed, *more):
        with tempfile.TemporaryDirectory() as folder:
            args = gate.parser().parse_args(["--main", "--scope", "auto", "--work", folder, "--build-root", folder, "--live", folder, "--board", "",
                                             "--status", "", *more])
            args.mode = gate.LAND_LEVEL
            plan, why = gate.scope_plan(args, lambda: (changed, None))
            self.assertIsNone(why)
            with contextlib.redirect_stdout(io.StringIO()):
                return gate.landing_selection(args, plan, [], {}, {})

    def test_the_lanes_come_with_the_build_they_need(self):
        for path in REACH:
            for more in ((), ("--mods", "off")):
                chosen = self.chosen([path], *more)
                self.assertTrue(LANES | {"build/windows"} <= chosen, (path, more, sorted(LANES - chosen)))
        self.assertIn("lumalink", self.chosen(["tools/lumacore/lumalink.commit"]))

    def test_no_other_landing_pays_for_them(self):
        for path in ("docs/a.md", "tools/gate/gate.py", "runtime/src/audio/a.cpp", "tests/engine/boot/test.json", "tests/unit/a.cpp"):
            self.assertFalse((LANES | {"lumalink"}) & self.chosen([path]), path)

    def test_the_menu_is_played_beside_a_narrow_mod_run(self):
        seen = []
        g = argparse.Namespace(dry=False, mods="full", level=gate.LAND_LEVEL, args=argparse.Namespace(changed=None), wanted=lambda *a: True,
                               check=lambda name, fn, needs=(): seen.append(name))
        gate.pages_lane(g)()
        self.assertEqual(seen, [gate.PAGES_CHECK])


class Table(unittest.TestCase):
    def test_every_engine_file_of_the_runner_brings_the_group(self):
        names = engine()
        if names is None:
            self.assertNotIn("--changed", gate.MOD_TESTS.read_text(encoding="utf-8"), "a runner with --changed names its ENGINE")
            return
        rows = {pattern for pattern, groups, _ in scope.read_table().rows if "mods" in groups}
        for pattern in names:
            self.assertTrue(pattern in rows or scope.path_matches(pattern, "tests/mods/**"), "%s is the mod engine's in mod_tests.py and brings no mod test in scope.tsv" % pattern)


class Runner(unittest.TestCase):
    def command(self, level, changed, rows=2, only=()):
        """(the runner's arguments, the check's answer) for a landing of `changed`; the runner is a stand-in that says `rows` passes."""
        with tempfile.TemporaryDirectory() as folder:
            folder, said = pathlib.Path(folder), []

            def run(cmd, log, env=None, cwd=None, **more):
                said.extend(map(str, cmd))
                pathlib.Path(log).write_text("".join("s/%d d3d12 pass\n" % n for n in range(rows)) + "mod_tests: d3d12: %d of %d pass\n" % (rows, rows), encoding="utf-8")
                return 0
            g = argparse.Namespace(level=level, mods="full", work=folder, bin=folder, commit="c", history=None,
                                   args=argparse.Namespace(changed=changed, lumalink="l", jobs=1, build_root=folder), paks_text=lambda: "")
            with mock.patch.object(gate, "run", run), mock.patch.object(gate, "mods_side_by_side", lambda g: 1), mock.patch.object(gate, "watch_env", lambda r, e: e):
                return said, gate.mod_tests(g, "d3d12", only=only)(folder / "log")

    def told(self, said, name="--changed"):
        return [said[i + 1] for i, word in enumerate(said) if word == name]

    def test_a_landing_names_its_files_of_the_mods_and_no_other(self):
        said, answer = self.command(gate.LAND_LEVEL, ["docs/a.md", "runtime\\src\\luma.cpp", "tests/mods/a/b/test.json", "tools/gate/gate.py"])
        self.assertEqual(self.told(said), ["runtime/src/luma.cpp", "tests/mods/a/b/test.json"])
        self.assertNotIn("--set", said)
        self.assertTrue(answer[0], answer)

    def test_files_that_cannot_be_told_play_the_whole_suite(self):
        many = ["tests/mods/suite/%04d-a-test-with-a-name/test.json" % n for n in range(700)]
        for changed in (None, many):
            said, answer = self.command(gate.LAND_LEVEL, changed)
            self.assertEqual((self.told(said), "--set" in said), ([], False))
            self.assertFalse(answer[0], "two rows are not the whole suite")
            self.assertIn("at least", answer[2].problem)
            self.assertTrue(self.command(gate.LAND_LEVEL, changed, rows=gate.LEAST["mods"])[1][0])

    def test_the_other_runs_are_as_they_were(self):
        self.assertEqual(self.told(self.command("quick", ["runtime/src/luma.cpp"])[0], "--set"), ["quick"])
        said = self.command("main", ["runtime/src/luma.cpp"])[0]
        self.assertFalse({"--set", "--changed"} & set(said))
        said = self.command(gate.LAND_LEVEL, ["runtime/src/luma.cpp"], only=["a/b"])[0]
        self.assertEqual((self.told(said, "--only"), self.told(said)), (["a/b"], []))

    def test_no_row_is_no_pass(self):
        self.assertFalse(self.command(gate.LAND_LEVEL, ["runtime/src/luma.cpp"], rows=0)[1][0])


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
