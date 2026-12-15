# SPDX-License-Identifier: GPL-3.0-only
"""The milestones: short runs of their own for what the overhaul added and none of the 16 motion scenes shows. The settings
menu, light past white, the bars round the picture, the effects the tracer counts, and the console's shading gone from the
other looks.

They are numbered on from the scenes. Each place comes from the stage's own placement in the game's data, so where a thing
stands in the picture is worked out, not read off a capture. No picture of these exists from before: their judges were set
on made pictures and made log lines (calibration.py says which), and the first live run's pictures are to be looked at.

The HDR ones need the display in HDR before the run starts: a hidden game never switches it. A capture is always the SDR
picture, so light past white is judged in the game's own view of it and the bars as they are captured."""
from __future__ import annotations

import math
from dataclasses import dataclass

import judge_milestones as judge
import synthetic
from scenes import DRAWN, ENHANCED, LOOKS, ORIGINAL, RAYS, TRACED, Camera, Check
from verdict import Region

HELD, LAST = 470, 900       # the tracer tells its figures each 300 frames: two times at the least before the end


@dataclass(frozen=True)
class Milestone:
    number: int
    key: str
    title: str
    stage: str              # "" before any stage: the title's screen
    looks: tuple
    steps: tuple            # everything but the pictures and the end
    pictures: tuple         # (frame, name)
    checks: tuple
    scenario: int = 1
    player: dict | None = None
    window: tuple | None = None     # none: the size every scene has
    settings: tuple = ()            # besides the look's own
    diagnostics: tuple = ("rt-items",)
    end: int = LAST
    about: str = ""


def milestone_test(m: Milestone, look: str, settings, window) -> dict:
    own = {s.partition("=")[0] for s in m.settings}         # a milestone's value stands for the look's
    steps = list(m.steps) + [{"at": f, "picture": n} for f, n in m.pictures] + [{"at": m.end, "end": True}]
    test = {"harness": 1, "name": f"v2-{m.number:02}-{m.key}-{look}", "about": f"{m.title}, {look}", "limit_seconds": 600, "window": list(m.window or window),
            "settings": [s for s in settings if s.partition("=")[0] not in own] + list(m.settings), "steps": sorted(steps, key=lambda s: s["at"]), "expect": []}
    if m.stage:
        test["stage"] = {"name": m.stage, "scenario": m.scenario}
    else:
        test["bare"] = True
    if m.player:
        test["player"] = dict(m.player)
    if m.diagnostics:
        test["diagnostics"] = list(m.diagnostics)
    return test


def _view(camera: Camera) -> tuple:
    """The camera at its place, then the world held."""
    return {"at": 200, "camera": camera.step()}, {"at": 400, "freeze": True}


def _log(name: str, looks: tuple, judged, *needs) -> Check:
    return Check((name,), ("log",) + needs, looks, judged)


SURFACES = _log("effects.surfaces", RAYS, lambda s: judge.surfaces(s.log))

# BattleShipGalaxy's common zone, BlackHole, scale 10; no switch holds it back.
HOLE = (-2607.0, -13802.0, 28198.0)
HOLE_VIEW = Camera((-2607.0, -10802.0, 48198.0), (-1107.0, -13302.0, 28198.0), 45.0)
HOLE_X, HOLE_Y, HOLE_SIDE, HOLE_DEPTH = HOLE_VIEW.seen(HOLE)
# ReverseKingdomGalaxy, scenario 2, its ForestHomeZone: a BigBubbleGenerator, which sends a bubble of 200 % (300 units) when
# the player is within 1500 units of it.
BUBBLE = (7470.0, -4000.0, -210.0)
BUBBLE_VIEW = Camera((8370.0, -3500.0, 690.0), (7470.0, -3700.0, -210.0), 45.0)
# TransformationExGalaxy, its WaterRoadCaveExZone: the first of the river's lamps, which sways over the sand.
LAMP_VIEW = Camera((0.0, 900.0, -1800.0), (-200.0, 900.0, -3300.0), 50.0)
BEE_VIEW = Camera((-1525.4, -4752.9, 5583.4), (-1455.4, -4752.9, 5323.4), 40.0)
WATER_VIEW = Camera((-3500.0, -1600.0, 0.0), (-7200.0, -1100.0, 0.0), 60.0)
HDR = ("GALAXY_HDR=1", "GALAXY_HDR_PEAK=1000")

MILESTONES = (
    Milestone(17, "menu", "The settings menu, Display and Accessibility", "", LOOKS, ({"at": 400, "settings": "display"}, {"at": 540, "settings": "accessibility"}),
              ((520, "display"), (660, "accessibility")), (
                  Check(("interface.rows", "interface.row_pitch"), ("display",), LOOKS, lambda s: judge.menu_rows(s.picture("display"))),
                  Check(("interface.rows", "interface.row_pitch"), ("accessibility",), LOOKS, lambda s: judge.menu_rows(s.picture("accessibility"))),
                  Check(("interface.text_edge",), ("display",), LOOKS, lambda s: judge.text_edge(s.picture("display"))),
                  Check(("interface.text_edge",), ("accessibility",), LOOKS, lambda s: judge.text_edge(s.picture("accessibility"))),
                  Check(("interface.pages_apart",), ("display", "accessibility"), LOOKS, lambda s: judge.pages_apart(s.picture("display"), s.picture("accessibility"))),
              ), diagnostics=(), end=690, about="nine rows at 16:9, every letter drawn from its shape"),
    Milestone(18, "light", "Light past white, and the menu over it", "HellProminenceGalaxy", (ENHANCED, TRACED), ({"at": 340, "settings": "display"},),
              ((300, "scene"), (460, "menu")), (
                  _log("display.hdr", (ENHANCED, TRACED), lambda s: judge.hdr_log(s.log)),
                  Check(("display.past_white",), ("scene",), (ENHANCED, TRACED), lambda s: judge.past_white(s.picture("scene"))),
                  Check(("display.interface_white",), ("menu",), (ENHANCED, TRACED), lambda s: judge.interface_white(s.picture("menu"))),
              ), settings=HDR, diagnostics=("hdr-highlights",), end=490, about="lava in HDR10: what is brighter than white is marked by its strength"),
    Milestone(19, "bars", "The bars round a narrow window", "AstroGalaxy", (ORIGINAL, TRACED), (), ((300, "held"),), (
                  Check(("display.bars",), ("held",), (ORIGINAL, TRACED), lambda s: judge.bars(s.picture("held"))),
                  _log("display.hdr", (ORIGINAL, TRACED), lambda s: judge.hdr_log(s.log)),
              ), window=(640, 1920), settings=HDR + ("GALAXY_HDR_BLACK=127",), diagnostics=(), end=330, about="a black level as high as it goes must not lift them"),
    Milestone(20, "hole", "Battlerock, the black hole's lens", "BattleShipGalaxy", RAYS, _view(HOLE_VIEW), ((HELD, "held"),), (
                  SURFACES,
                  _log("effects.hole_place", RAYS, lambda s: judge.hole_place(s.log, HOLE_SIDE, HOLE_DEPTH)),
                  _log("effects.hole_bends", RAYS, lambda s: judge.hole_bends(s.log, HOLE_DEPTH, HOLE_VIEW.fov, s.picture("held").shape[0]), "held"),
                  _log("effects.hole_dark", RAYS, lambda s: judge.hole_dark(s.picture("held"), s.log, (HOLE_X, HOLE_Y), HOLE_DEPTH, HOLE_VIEW.fov), "held"),
              ), about="seen from beyond it, the galaxy behind"),
    Milestone(21, "film", "Honeyhive's forest at night, a big bubble's film", "ReverseKingdomGalaxy", DRAWN, ({"at": 40, "camera": BUBBLE_VIEW.step()}, {"at": 75, "freeze": True}),
              ((140, "held"),), (
                  Check(("effects.film",), ("held",), DRAWN, lambda s: judge.film(s.picture("held"), Region((0.28, 0.1, 0.72, 0.9)))),
              ), scenario=2, player={"at": "class:BigBubbleGenerator#0"}, diagnostics=(), end=170,
              about="taken early: it rises faster and faster, a hundred units in its first second"),
    Milestone(22, "fur", "Honeyhive, Bee Mario's fur and no console shading", "HoneyBeeKingdomGalaxy", DRAWN, _view(BEE_VIEW), ((HELD, "held"),), (
                  SURFACES,
                  _log("effects.fur", RAYS, lambda s: judge.fur(s.log)),
                  _log("effects.classic_draws", DRAWN, lambda s: judge.classic_draws(s.log)),
              # The game tells native-draws with its present statistics, and only while it draws pictures between its own steps.
              ), player={"form": "bee"}, settings=("GALAXY_MAX_FPS=120",), diagnostics=("rt-items", "present-stats")),
    Milestone(23, "spheres", "Beach Bowl, bubbles under water", "HeavenlyBeachGalaxy", RAYS, _view(WATER_VIEW), ((HELD, "held"),), (
                  _log("effects.spheres", RAYS, lambda s: judge.spheres(s.log)),
              ), player={"at": "class:Shellfish#0"}),
    Milestone(24, "beams", "Sling Pod's river, its lamps' beams", "TransformationExGalaxy", RAYS, _view(LAMP_VIEW), ((HELD, "held"),), (
                  _log("effects.beams", RAYS, lambda s: judge.beams(s.log)),
              )),
)
BY_MILESTONE = {m.key: m for m in MILESTONES}


# ---- made pictures and logs of them, for the dry run -----------------------------------------------------------------

# The fault planted in each (a word of synthetic.py's makers), and the one check that must tell it.
FAULTS = {"menu": ("few", "interface.rows"), "light": ("cut", "display.past_white"), "bars": ("lifted", "display.bars"), "hole": ("straight", "effects.hole_bends"),
          "film": ("glass", "effects.film"), "fur": ("skin", "effects.fur"), "spheres": ("flat", "effects.spheres"), "beams": ("dark", "effects.beams")}


def made(key: str, fault: str = "") -> tuple:
    """({picture's name: picture}, log) of one milestone as a right game leaves them, or with one fault."""
    if key == "menu":
        return {"display": synthetic.menu(fault), "accessibility": synthetic.menu(fault, 1)}, ""
    if key == "light":
        return {"scene": synthetic.highlights(fault), "menu": synthetic.highlights(menu_open=True, height=1080)}, synthetic.hdr_lines()
    if key == "bars":
        return {"held": synthetic.barred(bool(fault))}, synthetic.hdr_lines()
    if key == "film":
        return {"held": synthetic.soap(bool(fault))}, ""
    radius = 1700.0                 # of the made hole, in the world's units
    size = radius / HOLE_DEPTH / math.tan(math.radians(HOLE_VIEW.fov) * 0.5) * 0.5      # and in the picture's height
    log = synthetic.tracer_lines(fault, (HOLE_SIDE, 0.0, -HOLE_DEPTH), radius, round(0.4 * math.pi * (3.0 * size * 540) ** 2))
    return {"held": synthetic.black_hole(False, (HOLE_X, HOLE_Y), size) if key == "hole" else synthetic.soap(False)}, log
