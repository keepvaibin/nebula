#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""gate.py OUT visible|hidden: the live gate's real-clock tests (Revision 3's Mandatory Live Gate, steps 2 and 3), into the folder OUT.
The declared configuration that must hold 60 pictures a second is live-switch's and live-builtin's; live-ultra and ultra-beach are the two
the owner exempts from the rate, and from nothing else (live_judge.py SMOOTH, RATE_REPORTED). Each run's receipt, then live_judge.py --all.
Direct3D 12, the display's own window (display mode 1) at 3840x2160, scale 100%, no upscaling, frame generation or dynamic
resolution, HDR off, immediate, cap 60, High (the folder ultra: Ultra). "visible" is for an owner-authorized foreground session only; "hidden" is the same
play for iteration and never counts as the gate (live_judge.py says which it was).
  cold/live-cold  a player's first switch, no pipeline cache yet: Ray Traced chosen in play keeps the raster's picture (the menu says it
                starts at the next area load: picture "told"), compiles nothing in play, and starts after the next load. Run first, in a
                suite of its own: hidden.sh gives its cache to the others (--warm), where the switch must start on the spot.
  live-switch   the Observatory in the raster; Nebula Settings opened, LOOK to Ray Traced, applied; then three minutes of play with
                the camera moving: standing by the particles, arcs past the curtains and gold, stairs, stop, reverse.
  live-builtin  the same with the denoiser set to Built-in before the start.
  live-cycle    in play: traced, back to the raster, traced again, a request taken back before it starts, three fast changes, the
                window resized, each named preset, then each of the six parts by itself (the mode is Custom).
  live-custom   the next start of the same player (--run-after): Custom and its six parts are still there, and traced from the start.
  ultra/live-ultra  live-builtin at Ultra: the switch in play and three minutes at the Observatory.
  ultra/ultra-*     the other four benchmark stages at Ultra with the built-in filters, traced from the start, over two minutes of play each,
                    Mario running in small circles about where the stage starts him. Ultra is a gate beside High's, not in its place; the
                    uncapped pictures a second and the card's times are the matrix's (wave7_perf_matrix.py 4k-native-ultra, webtable.py)."""
import json
import pathlib
import sys

ROUTE = [([0.0, 0.0], 240), ([0.0, 1.0], 160), ([0.9, 0.45], 300), ([1.0, 0.0], 180), ([0.5, -0.85], 260), ([0.0, 0.0], 60),
         ([-0.9, -0.4], 280), ([-1.0, 0.0], 160), ([-0.4, 0.9], 300), ([0.0, -1.0], 160)]
CIRCLE = [([0.0, 1.0], 22), ([0.7, 0.7], 22), ([1.0, 0.0], 22), ([0.7, -0.7], 22), ([0.0, -1.0], 22), ([-0.7, -0.7], 22), ([-1.0, 0.0], 22), ([-0.7, 0.7], 22),
          ([0.0, 0.0], 40)]
ULTRA = (("egg", "EggStarGalaxy"), ("beach", "HeavenlyBeachGalaxy"), ("buoy", "OceanFloaterLandGalaxy"), ("battlerock", "BattleShipGalaxy"))
PLAN = ("\\[rt\\] plan: \\{\"mode\": \"%s\", \"integrator\": \"real-time\", \"part_word\": \"0x%s\", \"internal\": \\[3840, 2160\\], "
        "\"output\": \\[3840, 2160\\], \"reconstruction\": \"built-in\", \"frame_generation\": \"off\"\\}")
WORDS = {"high": "00FFF", "ultra": "3F1FFF"}
# The menu's DENOISER as config.ini names it (kRtDenoiserNames): another word, "builtin" too, is read as auto.
BUILT_IN = ("GALAXY_RT_DENOISER=built_in",)
PARTS = ("  SUN SHADOWS", "  LOCAL AND EMISSIVE LIGHTS", "  SKY AND INDIRECT LIGHTING", "  REFLECTIONS", "  WATER, GLASS AND CRYSTALS", "  VOLUMETRICS")
CLEAN = [{"no_log": "stopped responding"}, {"no_log": "made no frame for"}, {"no_log": "NEB-N05"}, {"no_log": "DEVICE REMOVED"},
         {"no_log": "a Present in play waited [0-9]{6,} us"}]


def route(first, last, way=ROUTE):
    steps, at = [], first
    while True:
        for stick, frames in way:
            if at + frames > last:
                return steps
            if stick != [0.0, 0.0]:
                steps.append({"at": at, "stick": stick, "frames": frames})
            at += frames


class Menu:
    """Settings changes one after another: the page opened, a row chosen, keys, Enter, Escape."""

    def __init__(self, at):
        self.at, self.steps = at, []

    def add(self, gap=30, **step):
        self.steps.append({"at": self.at, **step})
        self.at += gap

    def change(self, row, *keys, close=True):
        self.add(settings="graphics")
        self.add(row=row)
        for key in keys:
            self.add(15, key=key)
        self.add(key="enter")
        if close:
            self.add(key="esc")


def test(name, about, steps, expect, visible, settings=(), preset="high", look="enhanced", **more):
    out = {"harness": 1, "name": name, "about": about, "renderers": ["d3d12"], "systems": ["windows"], "time": "real",
           "save": {"spin": True}, "stage": {"name": "AstroGalaxy", "scenario": 1}, "window": [3840, 2160], "limit_seconds": 500,
           "settings": ["GALAXY_RT_PRESET=" + preset, "GALAXY_MAX_FPS=60", "GALAXY_VSYNC_INTERVAL=0", "GALAXY_UPSCALER=off",
                        "GALAXY_FRAME_GENERATION=off", "GALAXY_DYNAMIC_RESOLUTION=0", "GALAXY_HDR=0", "GALAXY_DISPLAY_MODE=1",
                        "GALAXY_LOOK=" + look, *settings],
           "diagnostics": ["timeline", "present-stats"], "steps": sorted(steps, key=lambda s: s["at"]), "expect": expect + CLEAN}
    if visible:
        out["visible"] = True
    out.update(more)
    return out


def main():
    out, visible = pathlib.Path(sys.argv[1]), {"visible": True, "hidden": False}[sys.argv[2]]
    tests, ultra = [], []
    for name, extra, word, preset in (("live-switch", (), "Auto", "high"), ("live-builtin", BUILT_IN, "Built-in", "high"), ("live-ultra", BUILT_IN, "Built-in", "ultra")):
        menu = Menu(800)
        menu.change("LOOK", "right")
        steps = route(130, 780) + menu.steps + route(menu.at + 30, 12200) + [{"at": 12300, "end": True}]
        (ultra if preset == "ultra" else tests).append(test(name, f"Ray Traced at {preset.capitalize()} chosen in play, then three minutes of moving play (the denoiser {word}).", steps,
                          [{"log": "\\[rt\\] ray tracing started"},
                           {"log": PLAN % (preset, WORDS[preset])}],
                          visible, extra, preset))
    for name, stage in ULTRA:
        ultra.append(test("ultra-" + name, f"{stage} at Ultra from the start, 3840 x 2160 without an upscaler, the built-in filters, over two minutes of play.",
                          route(130, 8400, CIRCLE) + [{"at": 8400, "end": True}],
                          [{"log": "\\[rt\\] ray tracing started"}, {"log": PLAN % ("ultra", WORDS["ultra"])}], visible, BUILT_IN, "ultra", "ray_traced",
                          stage={"name": stage, "scenario": 1}))
    menu = Menu(400)
    menu.change("LOOK", "right"); menu.at += 900
    menu.change("LOOK", "left"); menu.at += 300
    menu.change("LOOK", "right"); menu.at += 600
    menu.change("LOOK", "left"); menu.at += 120
    menu.change("LOOK", "right", "enter", "left"); menu.at += 240  # taken back before it can start
    for key in ("right", "left", "right"):
        menu.change("LOOK", key)
    menu.at += 600
    for size in ([2560, 1440], [3200, 1800], [3840, 2160]):
        menu.add(240, window=size)
    for keys in (("left",), ("left",), ("right", "right", "right")):  # High to Medium, Low, then Ultra
        menu.change("RAY TRACING PRESET", *keys); menu.at += 300
    for part in PARTS:
        menu.change(part, "left"); menu.at += 240
    tests.append(test("live-cycle", "Every change a player can make to ray tracing, in play, one after the other.", menu.steps + [{"at": menu.at + 200, "end": True}],
                      [{"log": "\\[rt\\] ray tracing started"}, {"log": "\\[rt\\] ray tracing is off"},
                       {"log": "\\[rt\\] parts: preset medium"}, {"log": "\\[rt\\] parts: preset low"}, {"log": "\\[rt\\] parts: preset ultra"},
                       {"log": "\\[rt\\] parts: preset custom"}], visible))
    tests.append(test("live-custom", "The start after live-cycle: the player's Custom parts are kept, and play goes on with them.", route(130, 8400) + [{"at": 8400, "end": True}],
                      [{"log": "\\[rt\\] ray tracing started"}, {"log": "\\[rt\\] parts: preset custom"}], visible,
                      continue_from="live-cycle"))
    tests[-1]["settings"] = []
    menu = Menu(800)
    menu.change("LOOK", "right", close=False)
    menu.add(60, picture="told"); menu.add(key="esc")
    cold = test("live-cold", "A first switch to Ray Traced in play with no pipeline cache: the raster stays, the menu says when it starts, "
                "nothing is compiled in play, and it starts after the next area load.",
                route(130, 780) + menu.steps + route(menu.at + 30, 2000) + [{"at": 2100, "stage": {"name": "EggStarGalaxy", "scenario": 1}}]
                + [{"at": 3600, "picture": "traced"}, {"at": 4800, "end": True}],
                [{"log": "the next scene load makes what the cache does not hold"}, {"log": "\\[rt\\] ray tracing started"}], visible)
    for folder, some in (("cold", [cold]), ("", tests), ("ultra", ultra)):
        write(out / folder, some)


def write(out, tests):
    for one in tests:
        (out / one["name"]).mkdir(parents=True, exist_ok=True)
        (out / one["name"] / "test.json").write_text(json.dumps(one, indent=1) + "\n", encoding="utf-8", newline="\n")
    (out / "suite.json").write_text(json.dumps({"harness": 1, "tests": [t["name"] for t in tests]}, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(", ".join(t["name"] for t in tests))


if __name__ == "__main__":
    main()
