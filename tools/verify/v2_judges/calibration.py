# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""What the judges are held to: the owner's 21 pictures of defects, the audits' pairs, captures of the same places with
and without each defect, and made scenes with one fault planted. One table; test_judges.py holds every row, README.md's
tables come from it (`python calibration.py --markdown`).

The game's pictures are not in the repository. They are read from
  NEBULA_V2_ISSUES    the owner's pictures (default: nebulaissues in this user's Pictures folder), read only;
  NEBULA_V2_EVIDENCE  audits/05-evidence of the overhaul (default: the nearest one above this tree), with its
                      calibration folder."""
from __future__ import annotations

import os
import pathlib
import sys
from dataclasses import dataclass

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import imaging  # noqa: E402
import judge_geometry as geometry  # noqa: E402
import judge_lighting_pbr as lighting  # noqa: E402
import judge_milestones as added  # noqa: E402
import judge_motion_temporal as motion  # noqa: E402
import judge_water as water  # noqa: E402
import synthetic as made  # noqa: E402
from verdict import SCENE, WHOLE, Finding, Region  # noqa: E402

PASS_MARGIN, FAIL_MARGIN = 1.25, 1.2    # how far a clean picture must be inside a limit, and a faulty one outside

# Where a share of two numbers says nothing of how clear a pass is: what a clean value must be.
CLEAR = {"lighting.furnace_most": 1.005, "lighting.furnace_least": 0.99, "water.waves_cover": 1.0, "lighting.skin_warm": 0.99,
         "interface.rows": 8.0}

# Every limit, once more. A judge whose limit moved is judged against pictures nobody looked at again: change both, and
# README.md's tables, after measuring.
LIMITS = {
    "geometry.facets": 0.04, "geometry.fallback": 0.002, "geometry.speckle": 0.02, "geometry.card": 0.08, "geometry.outline": 0.0012,
    "water.squares": 0.07, "water.seam": 0.14, "water.streaks": 0.085, "water.fall_still": (0.75, 0.5), "water.fall_flow": 2.0,
    "water.waves_far": 0.012, "water.waves_cover": 0.9, "water.containment": 0.01, "water.clarity": 0.6, "water.blocks": 1.35,
    "lighting.sun_fixed": 0.5, "lighting.sun_views": 0.25, "lighting.hot_spots": 0.015, "lighting.baked_highlight": 0.04,
    "lighting.unlit": 2.0, "lighting.foreign": 0.10, "lighting.overshoot": 0.004, "lighting.furnace_most": 1.02,
    "lighting.furnace_least": 0.95, "lighting.fireflies": 20.0, "lighting.bloom_pulse": 0.05, "lighting.banding": 0.10,
    "lighting.skin_warm": 0.95, "lighting.skin_saturation": (0.25, 0.15), "lighting.cap_red": 0.35,
    "motion.shimmer": 0.02, "motion.twinkle": 0.5, "motion.entry_stretch": 0.03, "motion.entry_back": 0.01, "motion.entry_jump": 4.0,
    "motion.entry_lost": 0.2, "motion.entry_closes": 0.1, "motion.sharpness": 0.45, "motion.shot_id": 0.0, "motion.history_reset": 0.0, "motion.after_cut": 0.02,
    "interface.rows": 8.0, "interface.row_pitch": 0.04, "interface.text_edge": 0.45, "interface.pages_apart": 0.02,
    "display.past_white": 0.0002, "display.interface_white": 0.0005, "display.hdr": 0.0, "display.bars": 0.0,
    "effects.surfaces": 1000.0, "effects.hole_place": 0.5, "effects.hole_bends": 0.2, "effects.hole_dark": 0.02, "effects.fur": 1.0, "effects.spheres": 0.0,
    "effects.beams": 1.0, "effects.film": 6.0, "effects.classic_draws": 0.0,
}


def _evidence() -> pathlib.Path:
    named = os.environ.get("NEBULA_V2_EVIDENCE")
    if named:
        return pathlib.Path(named)
    for above in HERE.parents:
        if (above / "audits" / "05-evidence").is_dir():
            return above / "audits" / "05-evidence"
    return HERE / "no-evidence-folder"


ISSUES = pathlib.Path(os.environ.get("NEBULA_V2_ISSUES") or pathlib.Path.home() / "Pictures" / "nebulaissues")
EVIDENCE = _evidence()


def issue(clock: str) -> imaging.np.ndarray:
    return imaging.load(issue_path(clock))


def issue_path(clock: str) -> pathlib.Path:
    return ISSUES / f"Screenshot 2026-12-12 {clock}.png"


def capture(name: str) -> imaging.np.ndarray:
    return imaging.load(EVIDENCE / "calibration" / f"{name}.png")


def run(tag: str, names) -> list:
    return [capture(f"{tag}-{n}") for n in names]


def sun(name: str) -> Finding:
    """The sun of one run's log, as a scene judges it."""
    directions, steps = lighting.suns_of_a_test((EVIDENCE / "calibration" / f"{name}.log").read_text(encoding="utf-8"))
    return lighting.sun_fixed(directions, steps=steps)


def cell(name: str, column: int, row: int) -> imaging.np.ndarray:
    """One picture of an evidence sheet of two by two, its label's and border's pixels left out."""
    sheet = imaging.load(EVIDENCE / name)
    height, width = sheet.shape[0] // 2, sheet.shape[1] // 2
    return sheet[row * height + 8:(row + 1) * height - 4, column * width + 4:(column + 1) * width - 4]


@dataclass(frozen=True)
class Case:
    name: str
    judge: object               # () -> Finding or a list of them
    fails: tuple = ()           # the checks that must fail; none: every one must pass
    issues: tuple = ()          # the owner's pictures it judges, by their clock
    source: str = "made"        # "issues", "evidence" or "made"
    shows: str = ""

    def findings(self) -> list:
        found = self.judge()
        return found if isinstance(found, list) else [found]


WATER = dict(hue=(185, 215), saturation=(0.6, 1.0))
TURQUOISE = dict(hue=(180, 200), saturation=(0.7, 1.0))
PURPLE = dict(saturation=(0.35, 1.0), light=(0.1, 1.0))
LEAF = Region((0.2, 0.5, 0.84, 0.8), hue=(75, 125), saturation=(0.5, 1.0), light=(0.15, 1.0))
PIPE = Region((0.35, 0.45, 0.6, 0.8))
OPEN_SEA = Region(polygon=((0.02, 0.46), (0.5, 0.36), (0.2, 0.8), (0.02, 0.85)))
SHALLOW = Region(polygon=((0.01, 0.46), (0.3, 0.46), (0.14, 0.63), (0.2, 0.72), (0.01, 0.75)))
DEEP = Region((0.6, 0.2, 1.0, 0.75), hud=True, **WATER)
STRIP = Region(polygon=((0.6, 0.0), (0.9, 0.0), (0.6, 0.75), (0.3, 0.75)), hue=(185, 205), saturation=(0.6, 1.0))
FALL, FALL_PART = (0.31, 0.05, 0.69, 0.58), (0.33, 0.06, 0.67, 0.55)
RIM_PAIR, SLAB_PAIR, SAUCER_PAIR = ("p15-100329-rim-level4-vs-level6.png", "p15-100358-level3-vs-level6.png",
                                    "p15-101205-saucer-level4-vs-level6.png")
RIM_WOOD = Region((0.0, 0.4, 0.85, 1.0), hue=(25, 65), saturation=(0.3, 1.0), grow=0.02)
RIM_TRACED = Region(polygon=((0.05, 0.12), (0.5, 0.3), (0.95, 0.12), (0.85, 0.5), (0.5, 0.75), (0.15, 0.5)))
RIM_CURVE = dict(centre=(0.5, -0.4), angles=(50, 125), radii=(0.9, 1.7))
# Points that name the same stones in both pictures: x, y in the first, x, y in the second.
BRIDGE_TIES = ((440, 660, 1010, 720), (1150, 450, 1660, 562), (1670, 460, 2184, 602), (720, 170, 1280, 272), (1440, 236, 1960, 362), (1960, 290, 2510, 448))
SAUCER_TIES = ((0, 0, 408, 200), (400, 0, 868, 156), (0, 400, 340, 584))
STAR_BIT = Region(polygon=((0.38, 0.42), (0.477, 0.371), (0.52, 0.475), (0.507, 0.597), (0.433, 0.658), (0.374, 0.557)))


def _issue(clock, check, judge, shows) -> Case:
    return Case(f"{clock} {check}", judge, (check,), (clock,), "issues", shows)


ISSUE_CASES = [
    _issue("100007", "water.squares", lambda: water.squares(issue("100007"), Region(**TURQUOISE)), "turquoise squares at the rim"),
    _issue("100014", "water.squares", lambda: water.squares(issue("100014"), Region((0, 0.35, 0.6, 1), **TURQUOISE)), "squares on the bed"),
    _issue("100014", "geometry.facets", lambda: geometry.facets(issue("100014"), Region((0.65, 0.15, 0.97, 0.31))), "dark triangles on the sand"),
    _issue("100033", "water.seam", lambda: water.seam(issue("100033"), Region(polygon=((0.55, 0.44), (0.99, 0.44), (0.99, 0.74), (0.9, 0.73), (0.62, 0.64)))),
           "a straight line between pale and deep water"),
    _issue("100134", "geometry.facets", lambda: geometry.facets(issue("100134"), Region((0, 0.3, 1, 1))), "flat panels under water"),
    _issue("100226", "water.squares", lambda: water.squares(issue("100226"), Region(polygon=((0.45, 0.38), (0.97, 0.42), (0.97, 0.97), (0.56, 0.97)))),
           "world cells on the sea bed"),
    _issue("100329", "geometry.facets", lambda: geometry.facets(issue("100329"), Region((0, 0.45, 1, 1))), "black diamonds on the wooden rim"),
    _issue("100346", "geometry.card", lambda: geometry.card(issue("100346"), Region((0.2, 0.6, 0.75, 0.9), hue=(230, 330), **PURPLE)), "the lower butterfly's card"),
    Case("100346 geometry.card, the upper one", lambda: geometry.card(issue("100346"), Region((0.68, 0.2, 0.85, 0.5), hue=(230, 20), **PURPLE)),
         ("geometry.card",), ("100346",), "issues", "the upper butterfly's card"),
    _issue("100358", "geometry.facets", lambda: geometry.facets(issue("100358"), Region((0.45, 0.7, 1, 1))), "white quads on the stone"),
    Case("100358 geometry.facets, the grass", lambda: geometry.facets(issue("100358"), Region((0.1, 0.28, 0.55, 0.6))), ("geometry.facets",), ("100358",), "issues",
         "neon polygons on the grass"),
    _issue("100405", "geometry.speckle", lambda: geometry.speckle(issue("100405"), Region((0.3, 0.3, 0.7, 0.8))), "grain along the pipe's shadow"),
    _issue("100450", "geometry.outline", lambda: geometry.outline(issue("100450"), (0.36, 0.5), (65, 150), (0.2, 0.45)), "flat sides on a round planet"),
    Case("100535 and 100544 lighting.sun_views", lambda: lighting.sun_between_views(issue("100535"), issue("100544"), BRIDGE_TIES), ("lighting.sun_views",),
         ("100535", "100544"), "issues", "the castle bridge under two suns"),
    _issue("100741", "lighting.foreign", lambda: lighting.foreign(issue("100741"), Region((0.38, 0.32, 0.53, 0.5)), Region((0, 0, 1, 0.3))), "the left wing is a solid lens"),
    Case("100741 lighting.foreign, the right wing", lambda: lighting.foreign(issue("100741"), Region((0.63, 0.34, 0.74, 0.5)), Region((0, 0, 1, 0.3))),
         ("lighting.foreign",), ("100741",), "issues", "the right wing is a solid lens"),
    _issue("100828", "water.streaks", lambda: water.streaks(issue("100828"), (0.15, 0.05, 0.8, 0.75)), "chrome ribs over the waterfall"),
    _issue("100928", "motion.sharpness", lambda: motion.sharpness(issue("100928"), Region((0, 0, 0.64, 1))), "the swoop's blur over the whole picture"),
    _issue("101118", "lighting.hot_spots", lambda: lighting.hot_spots(issue("101118"), WHOLE), "highlights burnt to white"),
    _issue("101118", "geometry.facets", lambda: geometry.facets(issue("101118"), Region((0.62, 0.66, 0.78, 0.99))), "hexagons at the saucer's rim"),
    _issue("101133", "lighting.hot_spots", lambda: lighting.hot_spots(issue("101133"), WHOLE), "highlights burnt to white"),
    Case("101133 and 101139 lighting.sun_views", lambda: lighting.sun_between_views(issue("101133"), issue("101139"), SAUCER_TIES), ("lighting.sun_views",),
         ("101133", "101139"), "issues", "the same saucer under two suns"),
    _issue("101205", "geometry.facets", lambda: geometry.facets(issue("101205"), Region((0.1, 0, 0.62, 0.5))), "black polygons at the saucer's rim"),
    _issue("101357", "lighting.baked_highlight", lambda: lighting.baked_highlight(issue("101357"), STAR_BIT), "a painted highlight on the Star Bit"),
    _issue("101357", "lighting.unlit", lambda: lighting.unlit(issue("101357"), Region((0, 0.4, 0.25, 0.8)), Region((0, 0, 0.5, 0.4))), "a fern at full light in the shade"),
    _issue("101410", "geometry.speckle", lambda: geometry.speckle(issue("101410"), Region(hue=(75, 125), saturation=(0.4, 1), light=(0.15, 1))), "dark dots on the leaves"),
]


def _bad(name, check, judge, shows) -> Case:
    return Case(name, judge, (check,) if isinstance(check, str) else check, (), "evidence", shows)


def _good(name, judge, shows) -> Case:
    return Case(name, judge, (), (), "evidence", shows)


EVIDENCE_CASES = [
    # One view with the surfaces at two levels (left) and at one (right), and the view of what each pixel came from.
    _good("rim, one level", lambda: geometry.facets(cell(RIM_PAIR, 0, 0), RIM_WOOD), "the wooden rim as it must be"),
    _bad("rim, two levels", "geometry.facets", lambda: geometry.facets(cell(RIM_PAIR, 1, 0), RIM_WOOD), "black diamonds"),
    _bad("rim, two levels, with a reference", "geometry.facets", lambda: geometry.facets(cell(RIM_PAIR, 1, 0), SCENE, cell(RIM_PAIR, 0, 0)), "black diamonds"),
    _good("rim's outline, one level", lambda: geometry.outline(cell(RIM_PAIR, 0, 0), **RIM_CURVE), "a round rim"),
    _bad("rim's outline, two levels", "geometry.outline", lambda: geometry.outline(cell(RIM_PAIR, 1, 0), **RIM_CURVE), "corners on the rim"),
    _good("rim's source, one level", lambda: geometry.fallback(cell(RIM_PAIR, 0, 1), RIM_TRACED), "all of the rim is traced"),
    _bad("rim's source, two levels", "geometry.fallback", lambda: geometry.fallback(cell(RIM_PAIR, 1, 1), RIM_TRACED), "a quarter of it is the raster's"),
    _good("slab, one level", lambda: geometry.facets(cell(SLAB_PAIR, 0, 0), Region((0.06, 0.65, 0.85, 1))), "the stone as it must be"),
    _bad("slab, two levels", "geometry.facets", lambda: geometry.facets(cell(SLAB_PAIR, 1, 0), Region((0.06, 0.65, 0.85, 1))), "white quads"),
    _good("slab's source, one level", lambda: geometry.fallback(cell(SLAB_PAIR, 0, 1), Region((0.08, 0.25, 0.6, 0.97))), "all of the stone is traced"),
    _bad("slab's source, two levels", "geometry.fallback", lambda: geometry.fallback(cell(SLAB_PAIR, 1, 1), Region((0.08, 0.25, 0.6, 0.97))), "the raster's quads"),
    _good("saucer, one level", lambda: geometry.facets(cell(SAUCER_PAIR, 0, 0), SCENE), "the saucer as it must be"),
    _bad("saucer, two levels", "geometry.facets", lambda: geometry.facets(cell(SAUCER_PAIR, 1, 0), SCENE), "black polygons"),
    _good("saucer's source, one level", lambda: geometry.fallback(cell(SAUCER_PAIR, 0, 1), Region((0.35, 0.02, 0.75, 0.5))), "all of the rim is traced"),
    _bad("saucer's source, two levels", "geometry.fallback", lambda: geometry.fallback(cell(SAUCER_PAIR, 1, 1), Region((0.35, 0.02, 0.75, 0.5))), "the raster's polygons"),
    _good("saucer from above", lambda: geometry.facets(capture("p2-s-n"), Region((0.24, 0.7, 0.3, 0.95))), "a clean rim"),
    _good("leaf, ray tracing off", lambda: geometry.speckle(capture("p3-leaf-off"), LEAF), "no dots"),
    _bad("leaf, ray tracing on", "geometry.speckle", lambda: geometry.speckle(capture("p3-leaf-on"), LEAF), "dark dots"),
    _good("pipe, ray tracing off", lambda: geometry.speckle(capture("n5-pipe-off"), PIPE), "no grain"),
    _good("pipe, path traced", lambda: geometry.speckle(capture("n5-pipe-paths-p0"), PIPE), "no grain"),
    _bad("rim's water", "water.squares", lambda: water.squares(capture("p3-rim-on"), Region((0.2, 0.2, 0.8, 1), **TURQUOISE)), "squares at the rim"),
    _good("deep water, ray traced", lambda: water.squares(capture("a5-beach-q"), DEEP), "waves and no squares"),
    _good("deep water, ray tracing off", lambda: water.squares(capture("a5-beach-off"), DEEP), "waves and no squares"),
    _good("sun on the beach", lambda: sun("sun-beach-steady"), "it stands while the camera steps"),
    _good("sun in Gusty Garden", lambda: sun("sun-garden-steady"), "it stands while the camera steps"),
    _bad("sun over Good Egg", "lighting.sun_fixed", lambda: sun("sun-egg-with-mario"), "it turns where Mario is put down"),
    _bad("sun over Battlerock", "lighting.sun_fixed", lambda: sun("sun-battlerock-walks"), "it walks across the sky"),
    _bad("cache cells on the bed", "water.squares", lambda: water.squares(cell("p15-C3-squares-by-term.png", 0, 0), STRIP), "the world cache's cells"),
    _good("the bed without the cache", lambda: water.squares(cell("p15-C3-squares-by-term.png", 1, 1), STRIP), "no cells"),
    _good("open sea", lambda: water.seam(capture("p3-rim-on"), OPEN_SEA), "no line across it"),
    _good("open sea, path traced", lambda: water.seam(capture("p3-rim-paths"), OPEN_SEA), "no line across it"),
    _good("shallow water", lambda: water.seam(capture("a5-beach-q"), SHALLOW), "no line across it"),
    _bad("waterfall, ray tracing on", "water.streaks", lambda: water.streaks(capture("p3-fall-on-f00"), FALL), "chrome ribs"),
    _good("waterfall, ray tracing off", lambda: water.streaks(capture("p3-fall-off-f00"), FALL), "soft water"),
    _bad("waterfall over 3 frames, ray tracing on", ("water.fall_still", "water.fall_flow"),
         lambda: water.fall_flow(run("p3-fall-on", ("f00", "f01", "f02")), FALL_PART), "the mirror stands still"),
    _good("waterfall over 3 frames, ray tracing off", lambda: water.fall_flow(run("p3-fall-off", ("f00", "f01", "f02")), FALL_PART), "48 lines a frame"),
    _bad("waterfall over 12 frames, ray tracing on", ("water.fall_still", "water.fall_flow"),
         lambda: water.fall_flow(run("p3-fall-on", [f"f{i:02}" for i in range(12)]), FALL_PART), "the mirror stands still"),
    _good("waterfall over 12 frames, ray tracing off", lambda: water.fall_flow(run("p3-fall-off", [f"f{i:02}" for i in range(12)]), FALL_PART), "48 lines a frame"),
    _good("under water", lambda: water.clarity(capture("p3-und-on"), capture("p3-und-paths"), Region((0, 0.2, 1, 0.9), hud=True)), "the bed against the path tracer's"),
    _good("under water, blocks", lambda: water.blocks(capture("p3-und-on"), Region((0, 0.5, 1, 0.9), hud=True)), "no grid"),
    _good("saucers' sun", lambda: lighting.sun_between_views(capture("m6-chip-move-p0"), capture("m6-chip-move-p4"), divide=8), "one sun over a camera's move"),
    _good("Observatory's sun", lambda: lighting.sun_between_views(capture("p2-a-n-s10"), capture("p2-a-n-s11"), divide=8), "one sun over a camera's move"),
    _good("saucers' highlights", lambda: lighting.hot_spots(capture("p2-s-n"), SCENE), "no lobe burnt to white"),
    _good("saucers' highlights, path traced", lambda: lighting.hot_spots(capture("n5-chip-paths"), SCENE), "no lobe burnt to white"),
    _good("a bee's body", lambda: lighting.foreign(issue("100741"), Region((0.45, 0.6, 0.65, 0.8)), WHOLE), "only the scene's colours"),
    _good("night sky, Observatory", lambda: lighting.banding(capture("p2-a-n-s10")), "no bands"),
    _good("night sky, saucers", lambda: lighting.banding(capture("p3-fly-paths")), "no bands"),
    _good("pipe over 4 frames, path traced", lambda: motion.shimmer(run("n5-pipe-paths", ("p0", "p1", "p2", "p3")), PIPE), "it stands still"),
    _bad("pipe over 4 frames, not filtered", "motion.shimmer", lambda: motion.shimmer(run("n5-pipe-raw", ("p0", "p1", "p2", "p3")), PIPE), "it boils"),
    _bad("saucers over 4 frames, not filtered", "lighting.fireflies", lambda: lighting.fireflies(run("n5-chip-raw", ("p0", "p1", "p2", "p3")), SCENE), "single bright samples"),
    _good("pipe's fireflies, path traced", lambda: lighting.fireflies(run("n5-pipe-paths", ("p0", "p1", "p2", "p3")), SCENE), "none"),
    _good("pipe's bloom, path traced", lambda: lighting.bloom_pulse(run("n5-pipe-paths", ("p0", "p1", "p2", "p3")), SCENE), "a steady glow"),
    _good("the way into first person", lambda: motion.first_person(run("p9-fp169-off", [f"f{i:02}" for i in range(4, 25, 2)]), SCENE), "smooth, inward, sharp"),
    _good("two Star Bits", lambda: motion.twinkle(motion.lights(run("p9-glint", glints()), [(0.36, 0.25, 0.64, 0.75), (0.82, 0.25, 0.97, 0.6)])), "each with its own phase"),
    _bad("the menu before its new design", ("interface.rows", "interface.row_pitch"), lambda: added.menu_rows(capture("p0-menu-before")), "six rows of unequal height"),
    _good("the menu's letters, as the game drew them", lambda: added.text_edge(capture("p0-menu-before")), "sharp at 1280 x 720"),
    _bad("the menu's letters, a quarter as large and stretched", "interface.text_edge", lambda: added.text_edge(stretched(capture("p0-menu-before"), 4)), "soft letters"),
]


def stretched(rgb, times: int):
    """The picture made `times` smaller and large again, as letters read from too small a picture are."""
    small = imaging.resize(rgb, rgb.shape[1] // times, rgb.shape[0] // times)
    return imaging.resize(small, rgb.shape[1], rgb.shape[0])


def glints() -> list:
    """The names of the 60 frames two Star Bits were captured over, in order."""
    names = [p.stem.removeprefix("p9-glint-") for p in sorted((EVIDENCE / "calibration").glob("p9-glint-*.png"))]
    if len(names) < 48:
        raise FileNotFoundError(2, "the Star Bits' frames", str(EVIDENCE / "calibration" / "p9-glint-*.png"))
    return names


def _pair(name, judge, checks, fault, shows) -> list:
    """The same made scene clean and with its fault."""
    checks = (checks,) if isinstance(checks, str) else checks
    return [Case(f"{name}, clean", lambda: judge(type(fault)()), (), (), "made", "clean"), Case(f"{name}, planted", lambda: judge(fault), checks, (), "made", shows)]


CURVE = dict(centre=(0.5, 0.5), angles=(20, 160), radii=(0.2, 0.45))
MARIO = (0.25, 0.5)
# The made black hole: where it is in the picture, the hole's distance off the view's middle and ahead, the view's angle.
HOLE, HOLE_SIDE, HOLE_DEPTH, HOLE_FOV = (0.45, 0.53), 1700.0, 20000.0, 45.0


def _hole(fault: bool):
    radius = 1700.0 / HOLE_DEPTH / imaging.np.tan(imaging.np.radians(HOLE_FOV) * 0.5) * 0.5
    return added.hole_dark(made.black_hole(fault, HOLE, radius), made.tracer_lines(), HOLE, HOLE_DEPTH, HOLE_FOV)


MADE_CASES = [case for pair in (
    _pair("curved rim", lambda f: geometry.facets(made.curved_rim(f), WHOLE), "geometry.facets", True, "dark diamonds"),
    _pair("grass", lambda f: geometry.facets(made.curved_rim(f, 2.2), WHOLE), "geometry.facets", True, "neon diamonds"),
    _pair("grass against a reference", lambda f: geometry.facets(made.curved_rim(f, 2.2), WHOLE, made.curved_rim(False)), "geometry.facets", True, "neon diamonds"),
    _pair("traced source", lambda f: geometry.fallback(made.traced_source(f), WHOLE), "geometry.fallback", True, "one raster diamond"),
    _pair("leaf", lambda f: geometry.speckle(made.leaf(f), WHOLE), "geometry.speckle", True, "front and back mixed"),
    _pair("butterfly", lambda f: geometry.card(made.butterfly(f), Region(hue=(270, 330), **PURPLE)), "geometry.card", True, "its card"),
    _pair("planet", lambda f: geometry.outline(made.round_planet(f), **CURVE), "geometry.outline", True, "24 sides"),
    _pair("sea, squares", lambda f: water.squares(made.sea(f), WHOLE), "water.squares", "squares", "a coarse texture"),
    _pair("sea, seam", lambda f: water.seam(made.sea(f), WHOLE), "water.seam", "seam", "two bodies of water"),
    _pair("sea, grid", lambda f: water.blocks(made.sea(f), WHOLE), "water.blocks", "blocks", "an 8 pixel grid"),
    _pair("waves, a ring", lambda f: water.waves(made.wave_frames(f), WHOLE, MARIO), ("water.waves_far", "water.waves_cover"), "ring", "waves about Mario alone"),
    _pair("waves, none", lambda f: water.waves(made.wave_frames(f), WHOLE, MARIO), ("water.waves_far", "water.waves_cover"), "still", "still water"),
    _pair("bowl", lambda f: water.containment(made.bowl(f), Region((0.35, 0.35, 0.65, 0.65)), Region((0.82, 0.1, 1, 0.9))), "water.containment", True, "water past the rim"),
    _pair("sea bed", lambda f: water.clarity(made.sea_bed(f), made.sea_bed(False), WHOLE), "water.clarity", True, "murk and blur"),
    _pair("fall over 3 frames", lambda f: water.fall_flow(made.fall_frames(f), (0.05, 0.05, 0.95, 0.95)), ("water.fall_still", "water.fall_flow"), True, "a mirror that stands still"),
    _pair("fall over 12 frames", lambda f: water.fall_flow(made.fall_frames(f, 12), (0.05, 0.05, 0.95, 0.95)), ("water.fall_still", "water.fall_flow"), True, "a mirror that stands still"),
    _pair("fall's ribs", lambda f: water.streaks(made.fall_ribs(f), (0.05, 0.05, 0.95, 0.95), 1080), "water.streaks", True, "chrome ribs"),
    _pair("sun in the log", lambda f: lighting.sun_fixed(lighting.sun_directions(made.sun_log(made.sun_turns(f)))), "lighting.sun_fixed", "turns", "it goes with the camera"),
    _pair("sun over a turn", lambda f: lighting.sun_fixed(made.sun_turns(f)), "lighting.sun_fixed", "two", "a second sun in one view"),
    _pair("stone in two views", lambda f: lighting.sun_between_views(*made.stone_views(f), divide=1), "lighting.sun_views", True, "lit from the other side"),
    _pair("ball's lobe", lambda f: lighting.hot_spots(made.metal_ball(f), WHOLE), "lighting.hot_spots", "lobe", "burnt to white"),
    _pair("ball's paint", lambda f: lighting.baked_highlight(made.metal_ball(f), Region((0.1, 0.1, 0.9, 0.9))), "lighting.baked_highlight", "paint", "a painted highlight"),
    _pair("ball against a reference", lambda f: lighting.overshoot(made.metal_ball(f), made.metal_ball()), "lighting.overshoot", "lobe", "a lobe too many"),
    _pair("fern", lambda f: lighting.unlit(made.fern(f), Region((0.5, 0, 1, 1)), Region((0, 0, 0.5, 1))), "lighting.unlit", True, "art at full light"),
    _pair("a face, grey", lambda f: lighting.skin(made.mario(f), Region(made.SKIN)), "lighting.skin_saturation", "grey", "its skin has no colour"),
    _pair("a face, violet", lambda f: lighting.skin(made.mario(f), Region(made.SKIN)), "lighting.skin_warm", "violet", "the sky's hue lies on it"),
    _pair("a face in the shade", lambda f: lighting.skin(made.mario(f, 0.05), Region(made.SKIN)), "lighting.skin_saturation", "grey", "dim, and with no colour"),
    _pair("a fair face", lambda f: lighting.skin(made.mario(f or "fair"), Region(made.SKIN), saturated=lighting.FAIR_LEAST), "lighting.skin_saturation", "pale", "fair skin with its colour washed out"),
    _pair("a red cap", lambda f: lighting.red_cap(made.mario(f), Region(made.CAP)), "lighting.cap_red", "pink", "the sky is mirrored over it"),
    _pair("wing", lambda f: lighting.foreign(made.wing(f), Region((0.3, 0.2, 0.7, 0.8)), WHOLE), "lighting.foreign", True, "a room that is not there"),
    _pair("furnace, light lost", lambda f: lighting.white_furnace(made.furnace(f)), "lighting.furnace_least", "lost", "one scatter alone"),
    _pair("furnace, light gained", lambda f: lighting.white_furnace(made.furnace(f)), "lighting.furnace_most", "gained", "a lobe twice"),
    _pair("lamp's samples", lambda f: lighting.fireflies(made.lamp_frames(f), WHOLE), "lighting.fireflies", "fireflies", "bright samples shown"),
    _pair("lamp's bloom", lambda f: lighting.bloom_pulse(made.lamp_frames(f), WHOLE), "lighting.bloom_pulse", "plain", "a plain average"),
    _pair("night sky", lambda f: lighting.banding(made.night_sky(f), WHOLE), "lighting.banding", True, "rounded without noise"),
    _pair("pipe's shade", lambda f: motion.shimmer(made.pipe_frames(f), WHOLE), "motion.shimmer", True, "new noise each frame"),
    _pair("Star Bits", lambda f: motion.twinkle(made.star_bits(f)), "motion.twinkle", True, "one counter for all"),
    _pair("swoop, stretched", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.entry_stretch", "stretch", "one step wider than tall"),
    _pair("swoop, a jump", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.entry_jump", "jump", "one step eight times the others"),
    _pair("swoop, back out", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.entry_back", "back", "one step outward"),
    _pair("swoop, smeared", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.sharpness", "smear", "six pictures in one"),
    _pair("swoop, one picture blurred", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.sharpness", "blur", "one picture of twelve"),
    _pair("swoop, no way in", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.entry_closes", "still", "the view never closes in"),
    _pair("swoop, lost", lambda f: motion.first_person(made.swoop(f), WHOLE), "motion.entry_lost", "lost", "pictures of another place"),
    _pair("shots, history kept", lambda f: motion.shot_resets(*made.shot_record(f)), "motion.history_reset", "kept", "over a cut"),
    _pair("shots, history lost", lambda f: motion.shot_resets(*made.shot_record(f)), "motion.history_reset", "lost", "with no cut"),
    _pair("shots, two ids a cut", lambda f: motion.shot_resets(*made.shot_record(f)), "motion.shot_id", "twice", "the id goes up twice"),
    _pair("shots, no id for a cut", lambda f: motion.shot_resets(*made.shot_record(f)), "motion.shot_id", "missed", "the id stays"),
    _pair("menu, few rows", lambda f: added.menu_rows(made.menu(f)), "interface.rows", "few", "five high rows"),
    _pair("menu, a row out of its place", lambda f: added.menu_rows(made.menu(f)), "interface.row_pitch", "uneven", "two units low"),
    _pair("menu, letters", lambda f: added.text_edge(made.menu(f)), "interface.text_edge", "soft", "a small picture of them, stretched"),
    _pair("menu, letters at 4K", lambda f: added.text_edge(made.menu(f, height=2160)), "interface.text_edge", "soft", "a small picture of them, stretched"),
    _pair("menu, its pages", lambda f: added.pages_apart(made.menu(), made.menu(page=0 if f else 1)), "interface.pages_apart", True, "the page asked for is not known"),
    _pair("lava in HDR", lambda f: added.past_white(made.highlights(f)), "display.past_white", "cut", "cut off at white"),
    _pair("menu in HDR", lambda f: added.interface_white(made.highlights(f, menu_open=True)), "display.interface_white", "glow", "drawn in the scene's light"),
    _pair("HDR10, off", lambda f: added.hdr_log(made.hdr_lines(f)), "display.hdr", "off", "it never goes on"),
    _pair("HDR10, refused", lambda f: added.hdr_log(made.hdr_lines(f)), "display.hdr", "refused", "the swap chain takes none"),
    _pair("HDR10, no layer", lambda f: added.hdr_log(made.hdr_lines(f)), "display.hdr", "layer", "the interface has no picture of its own"),
    _pair("HDR10, ten bits", lambda f: added.hdr_log(made.hdr_lines(f)), "display.hdr", "narrow", "no light past white is kept"),
    _pair("bars", lambda f: added.bars(made.barred(f)), "display.bars", True, "one level of grey"),
    _pair("surfaces", lambda f: added.surfaces(made.tracer_lines(f)), "effects.surfaces", "surfaces", "the game's data has none"),
    _pair("black hole, its place", lambda f: added.hole_place(made.tracer_lines(f), HOLE_SIDE, HOLE_DEPTH), "effects.hole_place", "elsewhere", "two radii beside it"),
    _pair("black hole, its lens", lambda f: added.hole_bends(made.tracer_lines(f), HOLE_DEPTH, HOLE_FOV, 1080), "effects.hole_bends", "straight", "light goes by it straight"),
    _pair("black hole, its horizon", _hole, "effects.hole_dark", True, "what is behind it shows"),
    _pair("fur", lambda f: added.fur(made.tracer_lines(f)), "effects.fur", "skin", "lit as a smooth skin"),
    _pair("bubbles", lambda f: added.spheres(made.tracer_lines(f)), "effects.spheres", "flat", "the game's flat pictures"),
    _pair("lamps", lambda f: added.beams(made.tracer_lines(f)), "effects.beams", "dark", "a cone that lights nothing"),
    _pair("a big bubble's film", lambda f: added.film(made.soap(f), Region((0.3, 0.15, 0.7, 0.85))), "effects.film", True, "clear glass"),
    _pair("the console's shading", lambda f: added.classic_draws(made.tracer_lines(f)), "effects.classic_draws", "classic", "it still draws"),
    _pair("cut", lambda f: motion.after_cut(*made.cut_pictures(f)), "motion.after_cut", True, "a tenth of the old shot"),
) for case in pair]

CASES = {case.name: case for case in ISSUE_CASES + EVIDENCE_CASES + MADE_CASES}


def judged(name: str) -> tuple:
    """One row by name, in any process: its findings, or the pictures it misses."""
    try:
        return name, CASES[name].findings(), ""
    except FileNotFoundError as missing:
        return name, [], str(missing.filename)


def judge_all(names=None, workers: int | None = None) -> dict:
    """Every row's findings by name; a process each, since each works alone. {name: (findings, missing picture)}"""
    import concurrent.futures
    names = list(CASES if names is None else names)
    count = workers or int(os.environ.get("NEBULA_V2_WORKERS") or 0) or max(1, min(12, (os.cpu_count() or 2) - 2))
    if count == 1:
        return {name: (found, missing) for name, found, missing in map(judged, names)}
    with concurrent.futures.ProcessPoolExecutor(count) as pool:
        return {name: (found, missing) for name, found, missing in pool.map(judged, names)}


def markdown(results: dict) -> str:
    lines = []
    for title, cases in (("The owner's pictures", ISSUE_CASES), ("Audit evidence and captures", EVIDENCE_CASES), ("Planted faults", MADE_CASES)):
        lines += [f"### {title}", "", "| Case | Shows | Check | Value | Limit | Verdict | Margin |", "|---|---|---|---|---|---|---|"]
        for case in cases:
            found, missing = results[case.name]
            if missing:
                lines.append(f"| {case.name} | {case.shows} | | | | picture missing | |")
            for f in found:
                if case.fails and f.check not in case.fails:
                    continue        # of a sequence's checks, the one the fault is planted for
                far = f.margin if f.ok else (1.0 / f.margin if f.margin else float("inf"))
                lines.append(f"| {case.name} | {case.shows} | `{f.check}` | {f.value:.3g} | {'≤' if f.at_most else '≥'} {f.limit:g} | "
                             f"{'pass' if f.ok else 'FAIL'} | {'∞' if far == float('inf') else f'{far:.1f}x'} |")
        lines.append("")
    return "\n".join(lines)


if __name__ == "__main__":
    sys.stdout.reconfigure(encoding="utf-8")
    results = judge_all()
    if "--markdown" in sys.argv:
        print(markdown(results))
    else:
        for name, (found, missing) in results.items():
            right = not missing and ({f.check for f in found if not f.ok} >= set(CASES[name].fails) if CASES[name].fails else all(f.ok for f in found))
            print("ok " if right else "NOT", name, "|", missing or "; ".join(f.line() for f in found))
