"""landing_tours_test.py: the tablet's tour and the other discs' tours by the paths a landing changes (mend M-033, the owner's
order of 11-29).

python -X utf8 -I tools/gate/tests/landing_tours_test.py

1. A landing's tablet tour plays 4 stops unless Vulkan drawing changed, a picture change is declared, a file no row names
   changed or the changed files are not known: then the 12.
2. A section's landing plays the RMGP01 and RMGJ01 tours only for text, region or data code (or a declared picture change, an
   unknown file, a check asked for by name).
3. With 4 stops on the tablet at the main level, the tablet's pictures are not asked to be complete.
4. A change of the text table (localization/NebulaText.tsv, mend M-038) is no full run: it plays every picture of the main level
   and the other discs' tours, in a step's landing too, builds Windows and Android, runs the unit and Rust tests and waits for
   GitHub; a step without it is as before.
"""
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402
import scope  # noqa: E402

TABLE = scope.read_table()
VULKAN = ("runtime/src/render/vk/renderer_vk.cpp", "runtime/include/galaxy/render/vk/vk_context.h",
          "runtime/src/render/core/draw_walker.cpp", "runtime/src/render/render_core.cpp",
          "runtime/include/galaxy/render/render_core.h", "runtime/src/render/post_process.hlsl",
          "runtime/src/render/sgsr2.hlsl", "runtime/src/render/utility_shaders.cpp", "platform/sdl/host_window_sdl.cpp",
          "platform/android/app/src/main/java/dev/nebula/galaxy/GameActivity.java", "native/include/nebula_shader_rows.h",
          "third_party/x/y.h", "CMakeLists.txt")
NOT_VULKAN = ("docs/plan/native/AGENT.md", "tools/gate/gate.py", "runtime/src/render/d3d11/renderer_d3d11.cpp",
              "runtime/src/render/renderer_d3d12.cpp", "runtime/src/render/mtl/shader_msl.cpp",
              "runtime/src/audio_mixer.cpp", "native/petari/src/Game/Player/MarioWalk.cpp")
TEXT_OR_DATA = ("crates/nebula-import/src/cook/mod.rs", "native/petari/src/Game/System/MessageHolder.cpp",
                "native/petari/src/Game/Screen/LayoutActor.cpp", "native/petari/src/Game/System/GameAssets.cpp",
                "native/petari/src/Game/System/ResourceHolder.cpp", "native/host/message_text.h",
                "native/tests/text_string_tests.cpp", "runtime/src/asset_store.cpp", "runtime/src/texture_pack.cpp",
                "runtime/src/ui/menu.cpp", "tools/verify/tours/tour_enterable.txt", "tests/engine/suite.json",
                "tools/gate/gamedata.py", "CMakeLists.txt")
NOT_TEXT = ("docs/plan/native/AGENT.md", "runtime/src/render/vk/renderer_vk.cpp", "native/petari/src/Game/Player/MarioWalk.cpp",
            "platform/sdl/host_window_sdl.cpp", "tools/gate/gate.py")
REGION_CHECKS = {"tour-%s/d3d12" % d for d in ("RMGP01", "RMGJ01")} | {"pictures/tour-%s/d3d12" % d for d in ("RMGP01", "RMGJ01")}


class Paths(unittest.TestCase):
    def test_vulkan_drawing_keeps_the_whole_tablet_tour(self):
        for path in VULKAN:
            self.assertFalse(scope.untouched([path], TABLE, scope.VULKAN_DRAWING, scope.NOT_VULKAN_DRAWING), path)
            self.assertFalse(scope.untouched(["docs/a.md", path], TABLE, scope.VULKAN_DRAWING, scope.NOT_VULKAN_DRAWING), path)
        for path in NOT_VULKAN:
            self.assertTrue(scope.untouched([path], TABLE, scope.VULKAN_DRAWING, scope.NOT_VULKAN_DRAWING), path)

    def test_text_region_and_data_code_keep_the_region_tours(self):
        for path in TEXT_OR_DATA:
            self.assertFalse(scope.untouched([path], TABLE, scope.REGION_CODE), path)
        for path in NOT_TEXT:
            self.assertTrue(scope.untouched([path], TABLE, scope.REGION_CODE), path)

    def test_what_is_not_known_leaves_nothing_out(self):
        for paths in ([], ["installer/x.ps1"], ["docs/a.md", "a/file/no/row/names.bin"]):
            self.assertFalse(scope.untouched(paths, TABLE, scope.VULKAN_DRAWING, scope.NOT_VULKAN_DRAWING), paths)
            self.assertFalse(scope.untouched(paths, TABLE, scope.REGION_CODE), paths)


class Gate(unittest.TestCase):
    def setUp(self):
        self.tree = pathlib.Path(tempfile.mkdtemp())
        self.known, self.planned, _ = gate.read_lists()

    def narrowed(self, paths, section=True, also=()):
        args = gate.parser().parse_args(["--main", "--tablet", "T", "--scope", "auto"])
        gate.narrow_tours(args, list(paths), TABLE, self.tree)
        plan = scope.plan_for(list(paths), TABLE)
        plan = scope.section_plan(plan) if section else scope.step_plan(plan)
        args.mode, args.also = gate.landing_level(plan, list(also)), ",".join(also)
        return args, gate.landing_selection(args, plan, list(also), self.known, self.planned)

    def test_the_tablet_stops(self):
        args, _ = self.narrowed(["native/petari/src/Game/Player/MarioWalk.cpp"])
        stops = gate.tablet_stops_of(args)
        self.assertEqual(len(stops), 4, stops)
        self.assertTrue(set(stops) <= set(gate.QUICK_STOPS), stops)
        args, _ = self.narrowed(["runtime/src/render/vk/renderer_vk.cpp"])
        self.assertEqual(gate.tablet_stops_of(args), gate.QUICK_STOPS)
        self.assertEqual(gate.tablet_stops_of(gate.parser().parse_args(["--main"])), gate.QUICK_STOPS,
                         "a run that is no landing plays the 12")

    def test_a_declared_picture_change_keeps_both(self):
        (self.tree / "PICTURES-CHANGE.txt").write_text("x\n", encoding="utf-8")
        args, got = self.narrowed(["native/petari/src/Game/Player/MarioWalk.cpp"])
        self.assertEqual(gate.tablet_stops_of(args), gate.QUICK_STOPS)
        self.assertTrue(REGION_CHECKS <= got, sorted(REGION_CHECKS - got))

    def test_the_region_tours_by_the_paths(self):
        _, got = self.narrowed(["native/petari/src/Game/Player/MarioWalk.cpp"])
        self.assertFalse(REGION_CHECKS & got, sorted(REGION_CHECKS & got))
        self.assertTrue({"tour/d3d12", "tour/vulkan", "tour/d3d11", "pictures/tour/d3d12", "pictures/tablet", "tour/tablet",
                         "pictures/declared", "engine/d3d12"} <= got, sorted(got))
        _, got = self.narrowed(["native/petari/src/Game/System/MessageHolder.cpp"])
        self.assertTrue(REGION_CHECKS <= got, sorted(REGION_CHECKS - got))
        _, got = self.narrowed(["native/petari/src/Game/Player/MarioWalk.cpp"], also=["tour-RMGP01/d3d12"])
        self.assertIn("tour-RMGP01/d3d12", got, "asked for by name")
        self.assertNotIn("tour-RMGJ01/d3d12", got)

    def test_the_short_tablet_tour_is_not_asked_to_be_complete(self):
        args, _ = self.narrowed(["native/petari/src/Game/Player/MarioWalk.cpp"])
        self.assertEqual(args.mode, "main")
        g = gate.run_checks(args, self.known, self.planned, dry=True)
        self.assertIn(("tour-tablet", "vulkan"), g.partial)
        args, _ = self.narrowed(["runtime/src/render/vk/renderer_vk.cpp"])
        g = gate.run_checks(args, self.known, self.planned, dry=True)
        self.assertNotIn(("tour-tablet", "vulkan"), g.partial)


TEXT = "localization/NebulaText.tsv"
TEXT_SEES = {"build/windows", "build/android", "unit/windows", "unit/game", "rust", "pace/pc", "start/d3d12", "start/vulkan",
             "start/d3d11", "data/RMGE01", "data/RMGP01", "data/RMGJ01", "pictures/tablet", "tour/tablet", "pictures/declared"} | {
    p % r for r in ("d3d12", "vulkan", "d3d11") for p in ("engine/%s", "pictures/engine/%s", "tour/%s", "pictures/tour/%s")}


class Text(unittest.TestCase):
    setUp = Gate.setUp

    def chosen(self, paths, section=False):
        """What the runner and the gate do for these paths: the runner's plan, passed on as groups, and the gate's choice."""
        plan = scope.plan_for(list(paths), TABLE)
        plan = scope.section_plan(plan) if section else scope.step_plan(plan)
        groups, full = scope.groups_from_text(plan.text())
        self.assertFalse(full, plan.text())
        given = scope.Plan(groups, full, [], {})
        args = gate.parser().parse_args(["--main", "--tablet", "T", "--scope", plan.text()])
        gate.narrow_tours(args, list(paths), TABLE, self.tree)
        args.mode, args.also = gate.landing_level(given, []), ""
        return args, given, gate.landing_selection(args, given, [], self.known, self.planned)

    def test_the_text_table_is_no_full_run(self):
        plan = scope.plan_for([TEXT], TABLE)
        self.assertEqual((plan.full, plan.unmatched), (False, []))
        self.assertEqual(scope.github_form(plan), "first", "it waits for GitHub, as before")
        self.assertEqual(scope.github_form(scope.step_plan(plan)), "first")

    def test_a_text_change_plays_the_picture_and_region_tours(self):
        for paths in ([TEXT], [TEXT, "native/petari/src/Game/Player/MarioWalk.cpp"], [TEXT, "docs/a.md"]):
            args, _, got = self.chosen(paths)
            self.assertEqual((args.mode, args.leave_regions), ("main", False), paths)
            must = TEXT_SEES | REGION_CHECKS
            self.assertTrue(must <= got, (paths, sorted(must - got)))
            self.assertFalse(any(n.startswith(("validate/", "measure/")) for n in got), sorted(got))

    def test_a_sections_text_change_keeps_the_whole_check(self):
        args, given, got = self.chosen([TEXT], section=True)
        self.assertTrue(given.is_section)
        must = TEXT_SEES | REGION_CHECKS | {"validate/d3d12", "measure/step/pc"}
        self.assertTrue(must <= got, sorted(must - got))

    def test_a_step_without_the_table_is_as_before(self):
        args, _, got = self.chosen(["native/petari/src/Game/Player/MarioWalk.cpp"])
        self.assertEqual(args.mode, gate.LAND_LEVEL)
        self.assertFalse(REGION_CHECKS & got, sorted(got))

    def test_another_table_of_the_folder_is_still_full(self):
        self.assertTrue(scope.plan_for(["localization/PackageText.tsv"], TABLE).full)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
