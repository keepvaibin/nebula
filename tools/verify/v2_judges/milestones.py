# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The milestones: short runs of their own for what the overhaul added and none of the 16 motion scenes shows. The settings
menu, light past white, the bars round the picture, the effects the tracer counts, the console's shading gone from the
other looks, and living skin and Mario's cap in their own colours in any light.

They are numbered on from the scenes. Each place comes from the stage's own placement in the game's data, so where a thing
stands in the picture is worked out, not read off a capture. No picture of these exists from before: their judges were set
on made pictures and made log lines (calibration.py says which), and the first live run's pictures are to be looked at.

The HDR ones need the display in HDR before the run starts: a hidden game never switches it. A capture is always the SDR
picture, so light past white is judged in the game's own view of it and the bars as they are captured."""
from __future__ import annotations

import math
from dataclasses import dataclass

import numpy as np

import judge_lighting_pbr as lighting
import judge_milestones as judge
import synthetic
from scenes import DRAWN, ENHANCED, LOOKS, ORIGINAL, RAYS, TRACED, Camera, Check
from synthetic import CAP, SKIN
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
    save: dict | None = None
    ready: str = ""         # what the stage waits for: the harness's own word, none: play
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
        test["stage"] = {"name": m.stage, "scenario": m.scenario} | ({"ready": m.ready} if m.ready else {})
    else:
        test["bare"] = True
    if m.player:
        test["player"] = dict(m.player)
    if m.save:
        test["save"] = dict(m.save)
    if m.diagnostics:
        test["diagnostics"] = list(m.diagnostics)
    return test


def _view(camera: Camera) -> tuple:
    """The camera at its place, then the world held."""
    return {"at": 200, "camera": camera.step()}, {"at": 400, "freeze": True}


def _log(name: str, looks: tuple, judged, *needs) -> Check:
    return Check((name,), ("log",) + needs, looks, judged)


def _skin(picture: str, looks: tuple, box: tuple, least: float = lighting.SKIN_LEAST) -> Check:
    return Check(("lighting.skin_warm", "lighting.skin_saturation"), (picture,), looks, lambda s: lighting.skin(s.picture(picture), Region(box), saturated=least))


def _cap(picture: str, looks: tuple, box: tuple) -> Check:
    return Check(("lighting.cap_red",), (picture,), looks, lambda s: lighting.red_cap(s.picture(picture), Region(box)))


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
# Mario in Good Egg after a short step: on the planet's far side from its sun, his face to the eye. The Observatory's
# plaza after the same: Mario turned from its light, then Rosalina where she stands.
SHADE_VIEW = Camera((-2876.0, -13081.0, -14883.0), (-3097.0, -13140.0, -15127.0), 40.0)
PLAZA_VIEW = Camera((3193.0, 960.0, -4266.0), (3002.0, 880.0, -3999.0), 40.0)
ROSALINA_VIEW = Camera((1596.0, 985.0, -2123.0), (1325.0, 960.0, -1764.0), 40.0)
HDR = ("GALAXY_HDR=1", "GALAXY_HDR_PEAK=1000")

MILESTONES = (
    Milestone(17, "menu", "The settings menu, Display and Accessibility", "", LOOKS, ({"at": 400, "settings": "display"}, {"at": 540, "settings": "accessibility"}),
              ((520, "display"), (660, "accessibility")), (
                  Check(("interface.rows", "interface.row_pitch"), ("display",), LOOKS, lambda s: judge.menu_rows(s.picture("display"))),
                  Check(("interface.rows", "interface.row_pitch"), ("accessibility",), LOOKS, lambda s: judge.menu_rows(s.picture("accessibility"))),
                  Check(("interface.text_edge",), ("display",), LOOKS, lambda s: judge.text_edge(s.picture("display"))),
                  Check(("interface.text_edge",), ("accessibility",), LOOKS, lambda s: judge.text_edge(s.picture("accessibility"))),
                  Check(("interface.pages_apart",), ("display", "accessibility"), LOOKS, lambda s: judge.pages_apart(s.picture("display"), s.picture("accessibility"))),
              ), diagnostics=(), end=690, about="eight rows at 16:9, every letter drawn from its shape"),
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
    Milestone(25, "select", "The file select, Mario's face and cap", "FileSelect", DRAWN, ({"at": 500, "hold": ["A"], "frames": 4},), ((840, "face"),), (
                  _skin("face", DRAWN, (0.396, 0.680, 0.408, 0.697)), _skin("face", DRAWN, (0.342, 0.700, 0.356, 0.730)),
                  _cap("face", DRAWN, (0.385, 0.585, 0.415, 0.615)),
              ), save={"spin": True}, ready="loaded", diagnostics=(), end=870, about="before the violet nebula, where his face went grey and his cap pink"),
    Milestone(26, "shade", "Good Egg, Mario in the planet's own shade", "EggStarGalaxy", RAYS, ({"at": 1500, "stick": [0, -1], "frames": 60}, {"at": 1700, "camera": SHADE_VIEW.step()}),
              ((1790, "face"),), (
                  _skin("face", RAYS, (0.516, 0.500, 0.532, 0.524)), _skin("face", RAYS, (0.449, 0.477, 0.465, 0.501)), _cap("face", RAYS, (0.501, 0.344, 0.517, 0.368)),
              ), diagnostics=(), end=1820, about="no sun on his face: the sky's blue light and the ground's alone"),
    Milestone(27, "plaza", "The Observatory, Mario and Rosalina", "AstroGalaxy", RAYS,
              ({"at": 600, "stick": [0, -1], "frames": 40}, {"at": 700, "camera": PLAZA_VIEW.step()}, {"at": 800, "camera": ROSALINA_VIEW.step()}),
              ((790, "mario"), (890, "rosalina")), (
                  _skin("mario", RAYS, (0.474, 0.545, 0.488, 0.565)), _skin("mario", RAYS, (0.540, 0.521, 0.556, 0.545)), _cap("mario", RAYS, (0.470, 0.374, 0.486, 0.398)),
                  _skin("rosalina", RAYS, (0.501, 0.483, 0.517, 0.507), lighting.FAIR_LEAST),
              ), diagnostics=(), end=920, about="night over the plaza"),
)
BY_MILESTONE = {m.key: m for m in MILESTONES}


# ---- made pictures and logs of them, for the dry run -----------------------------------------------------------------

# The fault planted in each (a word of synthetic.py's makers), and the one check that must tell it.
FAULTS = {"menu": ("few", "interface.rows"), "light": ("cut", "display.past_white"), "bars": ("lifted", "display.bars"), "hole": ("straight", "effects.hole_bends"),
          "film": ("glass", "effects.film"), "fur": ("skin", "effects.fur"), "spheres": ("flat", "effects.spheres"), "beams": ("dark", "effects.beams"),
          "select": ("pink", "lighting.cap_red"), "shade": ("grey", "lighting.skin_saturation"), "plaza": ("violet", "lighting.skin_warm")}


def _faces(key: str, fault: str) -> dict:
    """A milestone's pictures with Mario's made face: its skin and its cap laid where each of its checks looks for them."""
    laid = {"select": {"face": ((SKIN, (0.30, 0.64, 0.45, 0.76)), (CAP, (0.36, 0.55, 0.44, 0.63)))},
            "shade": {"face": ((SKIN, (0.42, 0.45, 0.56, 0.55)), (CAP, (0.48, 0.32, 0.54, 0.39)))},
            "plaza": {"mario": ((SKIN, (0.45, 0.50, 0.58, 0.59)), (CAP, (0.45, 0.35, 0.51, 0.42))), "rosalina": ((SKIN, (0.46, 0.45, 0.56, 0.54)),)}}[key]
    face = synthetic.mario(fault, 0.12 if key == "shade" else 0.5)
    height, width = face.shape[:2]
    pictures = {}
    for name, parts in laid.items():
        rgb = np.full((540, 960, 3), synthetic.imaging.encode(np.array([0.02, 0.015, 0.06])))
        for source, to in parts:
            cut = face[int(source[1] * height):int(source[3] * height), int(source[0] * width):int(source[2] * width)]
            top, bottom, left, right = (round(v) for v in (to[1] * 540, to[3] * 540, to[0] * 960, to[2] * 960))
            ys, xs = np.linspace(0, cut.shape[0] - 1, bottom - top).astype(int), np.linspace(0, cut.shape[1] - 1, right - left).astype(int)
            rgb[top:bottom, left:right] = cut[ys][:, xs]
        pictures[name] = rgb
    return pictures


def made(key: str, fault: str = "") -> tuple:
    """({picture's name: picture}, log) of one milestone as a right game leaves them, or with one fault."""
    if key == "menu":
        return {"display": synthetic.menu(fault), "accessibility": synthetic.menu(fault, 1)}, ""
    if key == "light":
        return {"scene": synthetic.highlights(fault), "menu": synthetic.highlights(menu_open=True, height=1080)}, synthetic.hdr_lines()
    if key == "bars":
        return {"held": synthetic.barred(bool(fault))}, synthetic.hdr_lines()
    if key in ("select", "shade", "plaza"):
        return _faces(key, fault), ""
    if key == "film":
        return {"held": synthetic.soap(bool(fault))}, ""
    radius = 1700.0                 # of the made hole, in the world's units
    size = radius / HOLE_DEPTH / math.tan(math.radians(HOLE_VIEW.fov) * 0.5) * 0.5      # and in the picture's height
    log = synthetic.tracer_lines(fault, (HOLE_SIDE, 0.0, -HOLE_DEPTH), radius, round(0.4 * math.pi * (3.0 * size * 540) ** 2))
    return {"held": synthetic.black_hole(False, (HOLE_X, HOLE_Y), size) if key == "hole" else synthetic.soap(False)}, log
