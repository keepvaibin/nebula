# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The 16 motion scenes: where each is, how its run goes, and which judge looks at what in it.

One run of a scene holds all its pictures. Frames count from the stage's first one, 60 a second:

    200        the camera goes to its place (a scene without one keeps the game's)
    300 - 307  still:  the camera stands, the world goes on
    320 - 327  moved:  the camera goes round what it looks at, a little each frame
    340 - 350  cut:    the camera looks the other way, then back: the last picture of the one shot, the first of the next
    380        cut:    the same view once its history has filled again
    400        the world is held
    470        held:   one picture of the held world; the same world in every look, so looks and reference compare pixel by pixel

The path tracer's reference is the same run with --diagnostics rt-paths: 16 paths a pixel a frame, kept while the world is
held, so 256 frames make 4096.

Sequences are runs of their own where a fault shows only over many frames: the way into first person, the Star Bits'
twinkle, the waterfall's flow."""
from __future__ import annotations

import math
import pathlib
from dataclasses import dataclass

import numpy as np

import imaging
import judge_geometry as geometry
import judge_lighting_pbr as lighting
import judge_motion_temporal as motion
import judge_water as water
from verdict import SCENE, WHOLE, Finding, Region

ORIGINAL, ENHANCED, TRACED, BUILT_IN = "original", "enhanced", "traced", "built-in"
LOOKS = (ORIGINAL, ENHANCED, TRACED)
RAYS = (TRACED, BUILT_IN)
DRAWN = (ENHANCED,) + RAYS
RENDERERS = ("d3d12", "vulkan")

POSE, STILL, MOVE, AWAY, BACK, FRESH, HOLD, HELD, END = 200, 300, 320, 340, 350, 380, 400, 470, 490
STILLS, MOVES = 8, 8
PATHS_A_FRAME, PATHS = 16, 4096
REFERENCE = HOLD + PATHS // PATHS_A_FRAME + 30      # the hold's own frames and the first shot's are not counted in
TURN = 0.15                                         # degrees round the place looked at, each frame of the move


@dataclass(frozen=True)
class Camera:
    eye: tuple
    at: tuple
    fov: float
    up: tuple = (0.0, 1.0, 0.0)

    def step(self) -> dict:
        return {"eye": [round(float(v), 3) for v in self.eye], "at": [round(float(v), 3) for v in self.at],
                "up": [float(v) for v in self.up], "fov_y": self.fov}

    def _turned(self, vector: np.ndarray, degrees: float) -> np.ndarray:
        axis = np.array(self.up, float) / np.linalg.norm(self.up)
        a = math.radians(degrees)
        return vector * math.cos(a) + np.cross(axis, vector) * math.sin(a) + axis * float(axis @ vector) * (1.0 - math.cos(a))

    def seen(self, point, aspect: float = 16.0 / 9.0) -> tuple:
        """Where a place of the world stands in the picture: across and down in shares of it, how far off the view's
        middle line and how far ahead in the world's units."""
        eye = np.array(self.eye, float)
        ahead = np.array(self.at, float) - eye
        ahead /= np.linalg.norm(ahead)
        right = np.cross(ahead, np.array(self.up, float))
        right /= np.linalg.norm(right)
        way = np.array(point, float) - eye
        depth, across, up = float(way @ ahead), float(way @ right), float(way @ np.cross(right, ahead))
        half = math.tan(math.radians(self.fov) * 0.5)
        return 0.5 + across / (2.0 * depth * half * aspect), 0.5 - up / (2.0 * depth * half), math.hypot(across, up), depth

    def round(self, degrees: float) -> "Camera":
        """The eye gone this far round the place it looks at."""
        at = np.array(self.at, float)
        return Camera(tuple(at + self._turned(np.array(self.eye, float) - at, degrees)), self.at, self.fov, self.up)


@dataclass(frozen=True)
class Check:
    names: tuple            # what it finds, as verdict.Finding names it
    needs: tuple            # the pictures it looks at: still, moved, cut, held, reference, source, original, log
    looks: tuple            # the looks it holds for
    judge: object           # (Shots) -> Finding or a list of them


@dataclass(frozen=True)
class Scene:
    number: int
    key: str
    title: str
    stage: str
    issues: tuple           # the owner's pictures this scene takes again, by their clock
    checks: tuple
    camera: Camera | None = None
    scenario: int = 1
    player: dict | None = None
    curved: bool = False    # another run with --diagnostics rt-view-source: where each pixel came from
    before: str = ""        # the owner's picture its before-and-after sheet shows
    about: str = ""


@dataclass(frozen=True)
class Sequence:
    """Many frames of one thing, at a size at which that many are quick to take."""
    key: str
    scene: str
    stage: str
    window: tuple
    steps: tuple            # everything but the pictures and the end
    pictures: tuple         # (frame, name)
    looks: tuple
    names: tuple
    judge: object           # (list of pictures) -> Finding or a list
    about: str = ""


class Shots:
    """One run's pictures and its log, each picture read when a judge asks for it. `find(name)` gives a picture's file or
    array, `original` and `reference` another run's held picture."""

    def __init__(self, find, log: str = "", original=None, reference=None, source=None):
        self._find, self.log = find, log
        self._others = {"original": original, "reference": reference, "source": source}
        self._kept = {}

    def picture(self, name: str) -> np.ndarray:
        if name not in self._kept:
            got = self._others[name] if name in self._others else self._find(name)
            if got is None:
                raise FileNotFoundError(2, "no such picture", name)
            self._kept[name] = got if isinstance(got, np.ndarray) else imaging.load(got)
        return self._kept[name]

    held = property(lambda self: self.picture("held"))
    original = property(lambda self: self.picture("original"))
    reference = property(lambda self: self.picture("reference"))
    source = property(lambda self: self.picture("source"))
    still = property(lambda self: [self.picture(f"s{i}") for i in range(STILLS)])
    moved = property(lambda self: [self.picture(f"m{i}") for i in range(MOVES)])

    def half(self, name: str, longest: int = 1920) -> np.ndarray:
        """A sequence's frame at half size for the checks that follow things through many frames."""
        picture = self.picture(name)
        divide = max(1, round(picture.shape[1] / longest))
        return imaging.resize(picture, picture.shape[1] // divide, picture.shape[0] // divide)


PHASES = {"still": tuple(f"s{i}" for i in range(STILLS)), "moved": tuple(f"m{i}" for i in range(MOVES)),
          "cut": ("away", "back0", "back1", "back2", "fresh"), "held": ("held",)}


def step_frames(scene: Scene) -> list:
    """(frame, name) of each picture a scene's run takes."""
    shots = [(STILL + i, f"s{i}") for i in range(STILLS)]
    if scene.camera is not None:
        shots += [(MOVE + i, f"m{i}") for i in range(MOVES)]
        shots += [(BACK - 1, "away"), (BACK, "back0"), (BACK + 1, "back1"), (BACK + 2, "back2"), (FRESH, "fresh")]
    return shots + [(HELD, "held")]


def _camera_steps(camera: Camera | None) -> list:
    """The camera of a scene's run. The game cuts where a held camera is first shown and where its own shows again; a held
    one that moves, however far, never cuts (LumaMainCameraCuts.hpp). So the other shot is the game's own camera."""
    if camera is None:
        return []
    steps = [(POSE, camera)]
    steps += [(MOVE + i, camera.round(TURN * (i + 1))) for i in range(MOVES)]
    steps += [(MOVE + MOVES + 2, camera), (AWAY, None), (BACK, camera)]
    return [{"at": frame, "camera": False if c is None else c.step()} for frame, c in steps]


def _test(name: str, about: str, stage: str, scenario: int, player, window, settings, steps, diagnostics) -> dict:
    test = {"harness": 1, "name": name, "about": about, "stage": {"name": stage, "scenario": scenario}, "limit_seconds": 600,
            "window": list(window), "settings": list(settings), "steps": sorted(steps, key=lambda s: s["at"]), "expect": []}
    if player:
        test["player"] = dict(player)
    if diagnostics:
        test["diagnostics"] = list(diagnostics)
    return test


def scene_test(scene: Scene, look: str, settings, window) -> dict:
    steps = _camera_steps(scene.camera) + [{"at": f, "picture": n} for f, n in step_frames(scene)]
    steps += [{"at": HOLD, "freeze": True}, {"at": END, "end": True}]
    return _test(f"v2-{scene.number:02}-{scene.key}-{look}", f"{scene.title}, {look}", scene.stage, scene.scenario, scene.player, window, settings, steps, ())


def reference_test(scene: Scene, settings, window) -> dict:
    """The held world again, 4096 paths a pixel, nothing filtered."""
    steps = _camera_steps(scene.camera) + [{"at": HOLD, "freeze": True}, {"at": REFERENCE, "picture": "reference"}, {"at": REFERENCE + 20, "end": True}]
    return _test(f"v2-{scene.number:02}-{scene.key}-reference", f"{scene.title}, {PATHS} paths a pixel", scene.stage, scene.scenario, scene.player, window,
                 settings, steps, ("rt-paths",))


def source_test(scene: Scene, settings, window) -> dict:
    steps = _camera_steps(scene.camera) + [{"at": HOLD, "freeze": True}, {"at": HELD, "picture": "source"}, {"at": END, "end": True}]
    return _test(f"v2-{scene.number:02}-{scene.key}-source", f"{scene.title}, where each pixel came from", scene.stage, scene.scenario, scene.player, window,
                 settings, steps, ("rt-view-source",))


def sequence_test(sequence: Sequence, look: str, settings) -> dict:
    steps = list(sequence.steps) + [{"at": f, "picture": n} for f, n in sequence.pictures] + [{"at": sequence.pictures[-1][0] + 20, "end": True}]
    return _test(f"v2-{sequence.key}-{look}", f"{sequence.about}, {look}", sequence.stage, 1, None, sequence.window, settings, steps, ())


# ---- checks every scene has ------------------------------------------------------------------------------------------

def cut_record(log: str, first: int, last: int, taken: tuple, given: tuple = ()) -> tuple:
    """From a run's log, each frame's shot id and frames of history between `first` and `last` (the test's frames), and the
    places of the cuts the test made, as motion.shot_resets takes them. A camera `taken` shows one frame after its step; one
    `given` back to the game cuts with the step itself, which the next picture's list may carry: in that frame or the next."""
    zero = lighting.START_LINE.search(log)
    if zero is None:
        return [], [], []
    start = int(zero.group(1))
    seen = sorted(int(m) - start for m in lighting.CUT_LINE.findall(log))
    shots, history = [], []
    for frame in range(first, last + 1):
        before = [c for c in seen if c <= frame]
        shots.append(len(before))
        history.append(frame - before[-1] if before else frame + start)
    cuts = [c + 1 for c in taken] + [c if c in seen else c + 1 for c in given]
    return shots, history, [c - first for c in sorted(cuts)]


def _cuts(s: Shots) -> list:
    return motion.shot_resets(*cut_record(s.log, STILL, HOLD, (BACK,), (AWAY,)))


def _one_sun(s: Shots) -> Finding:
    directions, steps = lighting.suns_of_a_test(s.log)
    return lighting.sun_fixed(directions, steps=steps)


def _after_cut(s: Shots) -> Finding:
    """The first picture of the new shot: of the three after the step, the first that is nearer to the new than to the old."""
    old, new = s.half("away"), s.half("fresh")
    for name in ("back0", "back1", "back2"):
        one = s.half(name)
        if float(np.abs(one - new).mean()) < float(np.abs(one - old).mean()):
            return motion.after_cut(one, old, new)
    return Finding("motion.after_cut", 1.0, motion.MIX_LIMIT, "of the old shot", detail="the old shot is still shown three frames after the cut",
                   advice="the old shot shows through after the cut")


def _steady(region: Region) -> Check:
    return Check(("motion.shimmer",), ("still",), DRAWN, lambda s: motion.shimmer([s.half(f"s{i}") for i in range(STILLS)], region))


def _steady_moving(region: Region) -> Check:
    return Check(("motion.shimmer",), ("moved",), DRAWN, lambda s: motion.shimmer(motion.follow([s.half(f"m{i}") for i in range(MOVES)]), region))


def _common(calm: Region | None, sky: Region | None = SCENE, camera: bool = True, glints: bool = False) -> tuple:
    """`calm`: a surface that stands still, where nothing may boil. `sky`: where bands would show. `glints`: what glows
    here flashes by itself (Star Bits), so its glow may go up and down."""
    checks = [Check(("lighting.fireflies",), ("still",), RAYS, lambda s: lighting.fireflies(s.still, SCENE)),
              Check(("lighting.overshoot",), ("held", "reference"), RAYS, lambda s: lighting.overshoot(s.held, s.reference, SCENE))]
    if not glints:
        checks.append(Check(("lighting.bloom_pulse",), ("still",), DRAWN, lambda s: lighting.bloom_pulse([s.half(f"s{i}") for i in range(STILLS)], SCENE)))
    if sky is not None:
        checks.append(Check(("lighting.banding",), ("held",), DRAWN, lambda s: lighting.banding(s.held, sky)))
    if calm is not None:
        checks.append(_steady(calm))
    if camera:
        checks.append(Check(("motion.after_cut",), ("cut",), LOOKS + (BUILT_IN,), _after_cut))
        checks.append(Check(("motion.shot_id", "motion.history_reset"), ("log",), RAYS, _cuts))
        checks.append(Check(("lighting.sun_fixed",), ("log",), RAYS, _one_sun))
        if calm is not None:
            checks.append(_steady_moving(calm))
    return tuple(checks)


def _facets(region: Region = SCENE) -> Check:
    """Straight-sided pieces that the game's own drawing of the same held world does not have."""
    return Check(("geometry.facets",), ("held", "original"), DRAWN, lambda s: geometry.facets(s.held, region, s.original))


def _fallback(region: Region) -> Check:
    return Check(("geometry.fallback",), ("source",), RAYS, lambda s: geometry.fallback(s.source, region))


def _held(names, looks, judge, *more) -> Check:
    return Check((names,) if isinstance(names, str) else names, ("held",) + more, looks, judge)


def beside(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    """Two pictures side by side, so that a check that compares a place with its surroundings can take them from another."""
    return np.concatenate([a, imaging.resize(b, a.shape[1], a.shape[0])], axis=1)


# ---- the places ------------------------------------------------------------------------------------------------------

UPSIDE_DOWN = (0.0, -1.0, 0.0)      # the castle hangs under the first planet
TURQUOISE = dict(hue=(180, 200), saturation=(0.7, 1.0))
OPEN_SEA = Region(polygon=((0.02, 0.46), (0.5, 0.36), (0.2, 0.8), (0.02, 0.85)))
SHORE_MARIO = (0.755, 0.49)
RIM = Region(polygon=((0.02, 0.3), (0.25, 0.43), (0.5, 0.47), (0.75, 0.43), (0.98, 0.3), (0.98, 0.5), (0.75, 0.66), (0.5, 0.72), (0.25, 0.66), (0.02, 0.5)))
RIM_CURVE = dict(centre=(0.5, -0.2), angles=(60, 120), radii=(0.8, 1.25))
HULL = Region(polygon=((0.27, 0.05), (0.82, 0.05), (0.82, 0.45), (0.55, 0.5), (0.4, 0.4)))
PEEL_CURVE = dict(centre=(0.47, 0.5), angles=(69, 117), radii=(0.25, 0.6))
LEAF = Region((0.2, 0.5, 0.84, 0.8), hue=(75, 125), saturation=(0.5, 1.0), light=(0.15, 1.0))
FALL, FALL_PART = (0.31, 0.05, 0.69, 0.58), (0.33, 0.06, 0.67, 0.55)

SCENES = (
    Scene(1, "shore", "Beach Bowl, shore", "HeavenlyBeachGalaxy", ("100007", "100014", "100033"),
          _common(Region((0.8, 0.56, 0.97, 0.72)), Region((0.0, 0.0, 0.65, 0.28), hud=True)) + (
              _held("water.squares", DRAWN, lambda s: water.squares(s.held, Region((0.2, 0.2, 0.8, 1.0), **TURQUOISE))),
              _held("water.seam", DRAWN, lambda s: water.seam(s.held, OPEN_SEA)),
              _held("water.containment", DRAWN, lambda s: water.containment(s.held, OPEN_SEA, Region((0.82, 0.5, 0.98, 0.72)), s.original), "original"),
              _facets(Region((0.5, 0.4, 0.97, 0.75))),
              Check(("water.waves_far", "water.waves_cover"), ("still",), DRAWN,
                    lambda s: water.waves([s.half(f"s{i}") for i in range(STILLS)], OPEN_SEA, SHORE_MARIO)),
          ), Camera((-6700, -350, 1500), (-7100, -900, 0), 50), player={"position": [-6500, -700, 300]}, before="100007"),
    Scene(2, "under-water", "Beach Bowl, under water", "HeavenlyBeachGalaxy", ("100134", "100226"),
          _common(None) + (
              _facets(Region((0.0, 0.1, 1.0, 0.9), hud=True)),
              _held("water.squares", RAYS, lambda s: water.squares(s.held, Region((0.0, 0.5, 1.0, 0.9), hud=True))),
              _held("water.blocks", DRAWN, lambda s: water.blocks(s.held, Region((0.0, 0.5, 1.0, 0.9), hud=True))),
              _held("water.clarity", RAYS, lambda s: water.clarity(s.held, s.reference, Region((0.0, 0.2, 1.0, 0.9), hud=True)), "reference"),
          ), Camera((-3500, -1600, 0), (-7200, -1100, 0), 60), player={"at": "class:Shellfish#0"}, before="100226"),
    Scene(3, "wooden-rim", "Good Egg, wooden rim", "EggStarGalaxy", ("100329",),
          _common(Region((0.3, 0.5, 0.48, 0.6)), None) + (
              _facets(RIM), _fallback(RIM), _held("geometry.outline", DRAWN, lambda s: geometry.outline(s.held, **RIM_CURVE)),
          ), Camera((-2350, -12350, -14400), (-2900, -13150, -14950), 50), curved=True, before="100329"),
    Scene(4, "pipe", "Good Egg, pipe, grass and path", "EggStarGalaxy", ("100358", "100405"),
          _common(Region((0.02, 0.3, 0.24, 0.7)), None) + (
              _facets(Region((0.0, 0.2, 0.4, 0.95), hud=True)),
              _held("geometry.speckle", DRAWN, lambda s: geometry.speckle(s.held, Region((0.27, 0.45, 0.38, 0.85)))),
          ), Camera((-16044.82, -11557.917, -10252.774), (-16544.82, -11947.917, -10952.774), 35), player={"at": "class:EarthenPipe#1"}, before="100405"),
    Scene(5, "butterflies", "Good Egg, butterflies over the flowers", "EggStarGalaxy", ("100346",),
          _common(None) + (
              _held("geometry.card", DRAWN, lambda s: geometry.card(s.held, Region((0.42, 0.0, 0.6, 0.3), hue=(300, 20), saturation=(0.35, 1.0), light=(0.1, 1.0)),
                                                                    s.original), "original"),
              _facets(),
          ), Camera((-4116.7, -12820, -15678), (-4376.7, -12890, -15908), 35), before="100346"),
    Scene(6, "rock", "Good Egg, hollow planet and black hole", "EggStarGalaxy", ("100450",),
          _common(None, Region((0.0, 0.2, 0.25, 0.8))) + (
              _facets(Region((0.25, 0.1, 0.75, 0.98))), _fallback(Region((0.36, 0.72, 0.48, 0.9))),
              _held("geometry.outline", DRAWN, lambda s: geometry.outline(s.held, **PEEL_CURVE)),
              _held("lighting.hot_spots", DRAWN, lambda s: lighting.hot_spots(s.held, Region((0.25, 0.1, 0.75, 0.98)))),
          ), Camera((-12710, -11882, -10802), (-17926, -11990, -9404), 45), curved=True, before="100450",
          about="the camera comes from the planet's own model, fitted to the owner's picture"),
    Scene(7, "saucers", "Battlerock, saucers from above", "BattleShipGalaxy", ("101118", "101133", "101139"),
          _common(Region((0.1, 0.72, 0.3, 0.85))) + (
              _facets(Region((0.0, 0.5, 0.52, 1.0), hud=True)),
              _held("lighting.hot_spots", DRAWN, lambda s: lighting.hot_spots(s.held, Region((0.0, 0.5, 0.52, 1.0), hud=True))),
              Check(("lighting.sun_views",), ("moved",), RAYS, lambda s: lighting.sun_between_views(s.picture("m0"), s.picture(f"m{MOVES - 1}"), divide=8)),
          ), Camera((-17932.059, 8182.48, 4840.677), (-18832.059, 7472.48, 3240.677), 45), player={"at": "class:BlueChip#0"}, before="101118"),
    Scene(8, "underside", "Battlerock, the saucer's underside", "BattleShipGalaxy", ("101205",),
          _common(Region((0.5, 0.1, 0.8, 0.35))) + (_facets(HULL), _fallback(HULL)),
          Camera((-18650, 6750, 4500), (-17200, 7200, 3300), 50), player={"at": "class:BlueChip#0"}, curved=True, before="101205"),
    Scene(9, "waterfall", "Honeyhive, waterfall", "HoneyBeeKingdomGalaxy", ("100828",),
          _common(None, None) + (
              _held("water.streaks", DRAWN, lambda s: water.streaks(s.held, FALL)),
              Check(("water.fall_still", "water.fall_flow"), ("still",), DRAWN, lambda s: water.fall_flow(s.still, FALL_PART)),
          ), Camera((-1736, -4685, 6165), (-1467, -4427, 5216), 6), before="100828"),
    Scene(10, "bee", "Honeyhive, Bee Mario", "HoneyBeeKingdomGalaxy", ("100741",),
          _common(None) + (
              # The wings may bend and tint what is behind them, not show what is nowhere in the scene.
              _held("lighting.foreign", DRAWN, lambda s: lighting.foreign(beside(s.held, s.original), Region((0.17, 0.25, 0.33, 0.6)),
                                                                          Region((0.5, 0.0, 1.0, 1.0))), "original"),
          ), Camera((-1525.4, -4752.9, 5583.4), (-1455.4, -4752.9, 5323.4), 40), player={"form": "bee"}, before="100741"),
    Scene(11, "leaves", "Gusty Garden, leaves in the wind", "CosmosGardenGalaxy", ("101410",),
          _common(None) + (
              _held("geometry.speckle", DRAWN, lambda s: geometry.speckle(s.held, LEAF)),
              _facets(Region((0.2, 0.45, 0.84, 0.95), hud=True)),
          ), Camera((150, 850, 450), (0, 800, 0), 40), before="101410"),
    Scene(12, "castle", "Good Egg, castle bridge", "EggStarGalaxy", ("100535", "100544"),
          _common(Region((0.5, 0.45, 0.6, 0.6)), Region((0.28, 0.0, 0.38, 0.2))) + (
              _facets(Region((0.0, 0.2, 1.0, 0.8), hud=True)),
              Check(("lighting.sun_views",), ("moved",), RAYS, lambda s: lighting.sun_between_views(s.picture("m0"), s.picture(f"m{MOVES - 1}"), divide=8)),
          ), Camera((-2288, -15489, -16911), (-3126, -15129, -17321), 36.4, UPSIDE_DOWN), player={"position": [-4519, -14780, -18499]}, before="100535",
          about="the camera comes from the planet's own model, fitted to the owner's picture"),
    Scene(13, "first-person", "Good Egg, first person", "EggStarGalaxy", ("100928",), _common(None, camera=False) + (
              _held("motion.sharpness", LOOKS + (BUILT_IN,), lambda s: motion.sharpness(s.held, SCENE)),), before="100928",
          about="its ways in, on three stages, are sequences"),
    Scene(14, "star-bits", "Star Bits on the grass", "EggStarGalaxy", ("101357",),
          _common(None, glints=True) + (
              _held("lighting.baked_highlight", DRAWN, lambda s: lighting.baked_highlight(s.held, Region((0.36, 0.25, 0.64, 0.75)))),
              _held("lighting.unlit", RAYS, lambda s: lighting.unlit(s.held, Region((0.0, 0.0, 0.35, 0.35)), SCENE)),
          ), Camera((-6140.2, -14599.3, -15920.8), (-6310.2, -14689.3, -15980.8), 40), before="101357"),
    Scene(15, "observatory", "Comet Observatory, terrace", "AstroGalaxy", (),
          _common(None) + (_held("lighting.hot_spots", DRAWN, lambda s: lighting.hot_spots(s.held, SCENE)),),
          Camera((3120, 842, 2140), (2420, 642, 1440), 45)),
    Scene(16, "lava", "Melty Molten, lava and glow", "HellProminenceGalaxy", (),
          _common(None, camera=False) + (_held("water.blocks", DRAWN, lambda s: water.blocks(s.held, SCENE)),),
          about="seen with the game's own camera"),
)


def _way_in(stage: str, key: str) -> Sequence:
    return Sequence(f"first-person-{key}", "first-person", stage, (1280, 720),
                    ({"at": 240, "stick": [0.0, 1.0], "frames": 30}, {"at": 400, "hold": ["UP"], "frames": 4}),
                    tuple((402 + i, f"f{i:02}") for i in range(0, 22, 2)), LOOKS + (BUILT_IN,),
                    ("motion.entry_stretch", "motion.entry_back", "motion.entry_jump", "motion.entry_lost", "motion.entry_closes", "motion.sharpness"),
                    lambda frames: motion.first_person(frames, SCENE), f"the way into first person, {stage}")


SEQUENCES = (
    _way_in("EggStarGalaxy", "egg"), _way_in("HoneyBeeKingdomGalaxy", "honey"), _way_in("CosmosGardenGalaxy", "garden"),
    Sequence("twinkle", "star-bits", "EggStarGalaxy", (960, 540), ({"at": 292, "camera": SCENES[13].camera.step()},),
             tuple((300 + i, f"f{i:02}") for i in range(60)), LOOKS + (BUILT_IN,), ("motion.twinkle",),
             lambda frames: motion.twinkle(motion.lights(frames, [(0.36, 0.25, 0.64, 0.75), (0.82, 0.25, 0.97, 0.6)])), "two Star Bits for a second"),
    Sequence("fall", "waterfall", "HoneyBeeKingdomGalaxy", (1920, 1080), ({"at": 200, "camera": SCENES[8].camera.step()},),
             tuple((240 + i, f"f{i:02}") for i in range(12)), DRAWN, ("water.fall_still", "water.fall_flow", "water.streaks"),
             lambda frames: water.fall_flow(frames, FALL_PART) + [water.streaks(frames[0], FALL)], "the waterfall over twelve frames"),
)

BY_KEY = {s.key: s for s in SCENES}
BY_SEQUENCE = {s.key: s for s in SEQUENCES}


def judge_scene(scene: Scene, look: str, shots: Shots) -> list:
    """Every check a scene has for a look. A picture that is missing fails its check, it never skips it."""
    findings = []
    for check in scene.checks:
        if look not in check.looks:
            continue
        try:
            found = check.judge(shots)
            findings.extend(found if isinstance(found, list) else [found])
        except (OSError, ValueError) as error:
            findings.extend(not_judged(name, error) for name in check.names)
    return findings


def not_judged(name: str, error: Exception) -> Finding:
    """A check that could not be made: no number, and so no pass."""
    why = f"no picture {pathlib.Path(error.filename).name}" if isinstance(error, OSError) and error.filename else str(error)
    return Finding(name, float("nan"), float("nan"), "", detail=f"not judged: {why}")


def judge_sequence(sequence: Sequence, frames: list) -> list:
    try:
        found = sequence.judge(frames)
        return found if isinstance(found, list) else [found]
    except (OSError, ValueError) as error:
        return [not_judged(name, error) for name in sequence.names]
