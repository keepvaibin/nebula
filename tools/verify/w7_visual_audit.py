#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""w7_visual_audit.py: live pictures for the 16 hard visual release gates (D:/NebulaWork/v2-overhaul/
MASTER-100PCT-COVERAGE-LEDGER.md section 2), taken by the proof harness, then every judge of
tools/verify/v2_judges that can be made from them, and crops for a person to look at.

    python -X utf8 -I tools/verify/w7_visual_audit.py plan --out DIR
    python -X utf8 -I tools/verify/w7_visual_audit.py capture --out DIR --bin BIN --pak GAME.PAK --warm DIR [--only NAME,NAME]
    python -X utf8 -I tools/verify/w7_visual_audit.py judge --out DIR
    python -X utf8 -I tools/verify/w7_visual_audit.py self-test

`capture` takes no lock: run it under orchestrator.py run-with-lock --resources gpu. The runs (RUNS):
    scene-NN-*      the 16 scenes of scenes.py, ray traced (DLSS Quality, Ray Reconstruction), their still, moving, cut and
                    held pictures (gates 3-11 and 15)
    scene-NN-*-original  the same held world in the Original look, for the checks that compare with the game's drawing
    title, settings the title screen, and Nebula's own pages over it (gate 1, the disc's fonts; gate 16)
    file-select-*   the file select in six shapes of window, ray traced (gates 15 and 16)
    mario-*         Mario near, from four sides, ray traced and in the Original look (gate 15)
    seq-*           the sequences of scenes.py: the way into first person on three stages at 16:9, and on one stage at
                    21:9 and 32:9; the Star Bits for a second; the waterfall (gates 4, 12, 13)
A hidden test window of 3840 x 2160 is cut to 3840 x 2130 by this desktop (150 % of 3840 x 2160): the windows here are
sizes under 2130 lines, of the exact shape.

`judge` writes audit.json and audit.md: each check, its figure, its limit and PASS/FAIL, or NOT JUDGED with why (a check
whose pictures are missing never passes).
"""
from __future__ import annotations

import argparse
import json
import os
import tempfile
import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[1]
sys.path.insert(0, str(HERE / "v2_judges"))

import numpy as np  # noqa: E402

import imaging  # noqa: E402
import judge_lighting_pbr as lighting  # noqa: E402
import judge_motion_temporal as motion  # noqa: E402
import scenes  # noqa: E402

# The harness runner's own run lock (it refuses to start while the file exists): one of this tool's, never a
# path another agent's runs share. The card itself is held by the caller (orchestrator.py run-with-lock).
RUN_LOCK = pathlib.Path(os.environ.get("W7_RUN_LOCK", os.path.join(tempfile.gettempdir(), "w7-run.lock")))
_STILL = ("GALAXY_DYNAMIC_RESOLUTION=0", "GALAXY_FRAME_GENERATION=0", "GALAXY_MAX_FPS=60")
TRACED = ("GALAXY_RAY_TRACING=1", "GALAXY_RAY_TRACING_QUALITY=high", "GALAXY_UPSCALER=dlss", "GALAXY_TEMPORAL_QUALITY=quality",
          "GALAXY_RAY_TRACING_DENOISER=dlss") + _STILL
ORIGINAL = ("GALAXY_RAY_TRACING=0", "GALAXY_ENHANCED_LIGHTING=0", "GALAXY_AMBIENT_OCCLUSION=0", "GALAXY_BLOOM=100", "GALAXY_AA=off",
            "GALAXY_UPSCALER=bilinear") + _STILL
WIDE = (3712, 2088)         # 16:9 under 2130 lines
SHAPES = {"4x3": (2800, 2100), "3x2": (3150, 2100), "16x10": (3360, 2100), "16x9": WIDE, "21x9": (3780, 1620), "32x9": (3840, 1080)}
MARIO_AT = (-6500.0, -700.0, 300.0)     # scene 1's place for Mario on Beach Bowl's shore (up is +y there)


def _test(name, about, stage, window, settings, steps, player=None, save=None, diagnostics=()) -> dict:
    test = {"harness": 1, "name": name, "about": about, "limit_seconds": 900, "window": list(window), "settings": list(settings),
            "steps": sorted(steps, key=lambda s: s["at"]), "expect": []}
    if stage:
        test["stage"] = {"name": stage, "scenario": 1} if isinstance(stage, str) else stage
    if player:
        test["player"] = player
    if save:
        test["save"] = save
    if diagnostics:
        test["diagnostics"] = list(diagnostics)
    return test


def mario_views(look: str, settings) -> dict:
    """Mario on the shore from four sides, 260 units off and a little above, looking at his chest. He lands below the
    place he is put at (the sand there is near y -810, read from where his cap showed when aimed at y -610)."""
    at = (MARIO_AT[0], MARIO_AT[1] - 30.0, MARIO_AT[2])
    steps = []
    for i, (dx, dz) in enumerate(((1, 0), (0, 1), (-1, 0), (0, -1))):
        eye = (at[0] + 260.0 * dx, at[1] + 40.0, at[2] + 260.0 * dz)
        frame = 300 + 60 * i
        steps += [{"at": frame, "camera": {"eye": list(eye), "at": list(at), "up": [0.0, 1.0, 0.0], "fov_y": 30.0}},
                  {"at": frame + 40, "picture": f"side{i}"}]
    steps.insert(0, {"at": 240, "picture": "game-camera"})
    steps += [{"at": 560, "end": True}]
    return _test(f"mario-{look}", f"Mario near, four sides, {look}", "HeavenlyBeachGalaxy", WIDE, settings, steps,
                 player={"position": list(MARIO_AT)}, save={"spin": True})


def runs() -> list:
    """(name, test, renderer) of every run of the audit."""
    out = []
    for scene in scenes.SCENES:
        test = scenes.scene_test(scene, scenes.TRACED, TRACED, WIDE)
        test["name"] = f"scene-{scene.number:02}-{scene.key}"
        out.append((test["name"], test))
    # The same held world in the Original look: what the checks that compare with the game's own drawing need.
    for scene in scenes.SCENES:
        steps = scenes._camera_steps(scene.camera) + [{"at": scenes.HOLD, "freeze": True}, {"at": scenes.HELD, "picture": "held"},
                                                      {"at": scenes.END, "end": True}]
        name = f"scene-{scene.number:02}-{scene.key}-original"
        out.append((name, _test(name, f"{scene.title}, the held world in the Original look", {"name": scene.stage, "scenario": scene.scenario},
                                WIDE, ORIGINAL, steps, player=dict(scene.player) if scene.player else None)))
    # The title, then Nebula's own pages over it: the disc's fonts in every text (gate 1), the pages at 16:9 and 4:3.
    for shape in ("16x9", "4x3"):
        steps = [{"at": 300, "picture": "title"}, {"at": 420, "picture": "title2"}]
        frame = 480
        for page in ("general", "display", "graphics", "audio", "controls", "system"):
            steps += [{"at": frame, "settings": page}, {"at": frame + 50, "picture": f"settings-{page}"}, {"at": frame + 60, "key": "esc"}]
            frame += 90
        steps += [{"at": frame + 30, "end": True}]
        out.append((f"title-{shape}", _test(f"title-{shape}", f"the title and the settings pages, {shape}", None, SHAPES[shape], TRACED, steps)))
    for shape, window in SHAPES.items():
        # The stage opens on its title page: one press shows the files.
        steps = [{"at": 240, "picture": "early"}, {"at": 300, "key": "enter"}, {"at": 480, "picture": "files"},
                 {"at": 600, "picture": "files2"}, {"at": 640, "end": True}]
        out.append((f"file-select-{shape}", _test(f"file-select-{shape}", f"the file select at {shape}, ray traced",
                                                   {"name": "FileSelect", "scenario": 1, "ready": "loaded"}, window, TRACED, steps, save={"spin": True})))
    out.append(("mario-traced", mario_views("traced", TRACED)))
    out.append(("mario-original", mario_views("original", ORIGINAL)))
    for sequence in scenes.SEQUENCES:
        test = scenes.sequence_test(sequence, scenes.TRACED, TRACED)
        test["name"] = f"seq-{sequence.key}"
        if sequence.key.startswith("first-person"):
            test["window"] = list(WIDE)     # gate 13 is judged on 4K pictures, not the sequences' small window
        out.append((test["name"], test))
    for shape in ("21x9", "32x9"):
        sequence = scenes.BY_SEQUENCE["first-person-egg"]
        test = scenes.sequence_test(sequence, scenes.TRACED, TRACED)
        test["name"] = f"seq-first-person-egg-{shape}"
        test["window"] = list(SHAPES[shape])
        out.append((test["name"], test))
    return out


def plan(out: pathlib.Path, only=None) -> list:
    written = []
    for name, test in runs():
        if only and name not in only:
            continue
        folder = out / "tests" / name
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "test.json").write_text(json.dumps(test, indent=1) + "\n", encoding="utf-8", newline="\n")
        written.append(folder)
    return written


def capture(out: pathlib.Path, bins: pathlib.Path, pak: pathlib.Path, warm: pathlib.Path, renderer: str, only=None) -> int:
    failed = 0
    for folder in plan(out, only):
        name = folder.name
        work = out / "runs" / name
        shutil.rmtree(work, ignore_errors=True)
        command = [sys.executable, "-B", "-X", "utf8", "-I", str(TREE / "tools" / "lumacore" / "luma_test.py"), "run", str(folder), "--bin", str(bins),
                   "--renderer", renderer, "--work", str(work), "--pak", str(pak), "--who", "a10-audit", "--warm", str(warm), "--lock", str(RUN_LOCK)]
        env = {k: v for k, v in os.environ.items() if not k.startswith(("GALAXY_", "NEBULA_", "GIT_"))}
        with open(out / "capture.log", "ab") as log:
            log.write(f"\n=== {name}\n".encode())
            code = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, env=env).returncode
        played = work / "runs" / name / name / renderer
        target = out / "shots" / name
        shutil.rmtree(target, ignore_errors=True)
        target.mkdir(parents=True)
        if (played / "pictures").is_dir():
            for p in (played / "pictures").glob("*.png"):
                shutil.copy2(p, target / p.name)
        for extra in ("run.log", "result.json"):
            if (played / extra).is_file():
                shutil.copy2(played / extra, target / extra)
        lost = 0
        if (target / "run.log").is_file():
            lost = (target / "run.log").read_text(encoding="utf-8", errors="replace").count("DEVICE REMOVED")
        count = len(list(target.glob("*.png")))
        print(f"{name}: exit {code}, {count} pictures, {lost} DEVICE REMOVED lines", flush=True)
        failed += code != 0 or lost > 0
    return failed


# ---- judging ---------------------------------------------------------------------------------------------------------

def _finding_row(gate: str, run: str, f) -> dict:
    judged = bool(np.isfinite(f.value))
    return {"gate": gate, "run": run, "check": f.check, "value": round(float(f.value), 4) if judged else None,
            "limit": round(float(f.limit), 4) if np.isfinite(f.limit) else None, "at_most": f.at_most, "unit": f.unit,
            "verdict": ("PASS" if f.ok else "FAIL") if judged else "NOT JUDGED", "box": None if f.box is None else [int(v) for v in f.box],
            "detail": f.detail, "advice": "" if f.ok else f.advice}


GATE_OF_SCENE = {"shore": "3", "under-water": "3", "wooden-rim": "6", "pipe": "5", "butterflies": "8", "rock": "5/6", "saucers": "7/9",
                 "underside": "7/6", "waterfall": "4", "bee": "10", "leaves": "11", "castle": "9", "first-person": "13", "star-bits": "12",
                 "observatory": "—", "lava": "—"}


def run_faults(folder: pathlib.Path) -> list:
    """Why the run a folder's pictures come from is no passed run (its result.json and run.log, kept by capture)."""
    try:
        said = json.loads((folder / "result.json").read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return ["no result.json of its run"]
    faults = [] if said.get("verdict") == "pass" and said.get("kind", "pass") == "pass" else [f"its run ended {said.get('verdict')} ({said.get('kind')})"]
    log = folder / "run.log"
    if log.is_file() and re.search(r"DEVICE REMOVED|DEVICE LOST|VK_ERROR_DEVICE_LOST|device was removed", log.read_text(encoding="utf-8", errors="replace"), re.I):
        faults.append("its run lost the graphics device")
    return faults


def judge(out: pathlib.Path) -> int:
    rows = []
    shot = [f for f in sorted((out / "shots").glob("*")) if f.is_dir()] if (out / "shots").is_dir() else []
    for folder in shot:
        for fault in run_faults(folder):
            rows.append({"gate": "-", "run": folder.name, "check": "the run itself", "value": None, "limit": None, "unit": "", "verdict": "NOT JUDGED", "detail": fault})
    shots = out / "shots"
    for scene in scenes.SCENES:
        name = f"scene-{scene.number:02}-{scene.key}"
        folder = shots / name
        log = (folder / "run.log").read_text(encoding="utf-8", errors="replace") if (folder / "run.log").is_file() else ""
        original = shots / f"{name}-original" / "held.png"
        s = scenes.Shots(lambda n, f=folder: (f / f"{n}.png") if (f / f"{n}.png").is_file() else None, log,
                         original=original if original.is_file() else None)
        for f in scenes.judge_scene(scene, scenes.TRACED, s):
            rows.append(_finding_row(GATE_OF_SCENE.get(scene.key, "?"), name, f))
    for sequence in scenes.SEQUENCES:
        names = [f"seq-{sequence.key}"] + ([f"seq-{sequence.key}-{shape}" for shape in ("21x9", "32x9")] if sequence.key == "first-person-egg" else [])
        for name in names:
            folder = shots / name
            frames = [folder / f"{n}.png" for _, n in sequence.pictures]
            if not all(p.is_file() for p in frames):
                for check in sequence.names:
                    rows.append({"gate": "12/13/4", "run": name, "check": check, "value": None, "limit": None, "unit": "", "verdict": "NOT JUDGED",
                                 "detail": f"{sum(not p.is_file() for p in frames)} of {len(frames)} pictures missing"})
                continue
            pictures = [imaging.load(p) for p in frames]
            for f in scenes.judge_sequence(sequence, pictures):
                rows.append(_finding_row("12/13/4", name, f))
            if sequence.key == "twinkle":
                rows.append(twinkle_speed(name, pictures))
    (out / "audit.json").write_text(json.dumps(rows, indent=1), encoding="utf-8", newline="\n")
    lines = ["| gate | run | check | value | limit | unit | verdict | detail |", "|---|---|---|---:|---:|---|---|---|"]
    for r in rows:
        lines.append(f"| {r['gate']} | {r['run']} | {r['check']} | {r['value']} | {r['limit']} | {r['unit']} | {r['verdict']} | {r['detail']} |")
    (out / "audit.md").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    counts = {v: sum(r["verdict"] == v for r in rows) for v in ("PASS", "FAIL", "NOT JUDGED")}
    print(f"w7_visual_audit: {counts}; {out / 'audit.md'}")
    return 0 if counts["PASS"] and counts["FAIL"] == 0 and counts["NOT JUDGED"] == 0 else 1


def twinkle_speed(name: str, frames: list) -> dict:
    """How often a Star Bit's glint comes back, in flashes a second at 60 frames a second: the strongest period of each
    light's brightness over the second, the median over the lights. A frantic twinkle is one over 6 a second."""
    series = motion.lights(frames, [(0.36, 0.25, 0.64, 0.75), (0.82, 0.25, 0.97, 0.6)])
    rates = []
    for row in series:
        flat = row - np.polyval(np.polyfit(np.arange(len(row)), row, 1), np.arange(len(row)))
        if flat.std() < 0.01 * max(row.mean(), 1e-6):
            continue
        spectrum = np.abs(np.fft.rfft(flat))
        k = int(np.argmax(spectrum[1:]) + 1)
        rates.append(k * 60.0 / len(row))
    value = float(np.median(rates)) if rates else None
    return {"gate": "12", "run": name, "check": "twinkle.rate", "value": None if value is None else round(value, 2), "limit": 6.0, "unit": "flashes a second",
            "verdict": "NOT JUDGED" if value is None else ("PASS" if value <= 6.0 else "FAIL"), "detail": f"{len(rates)} lights"}


def self_test() -> int:
    """Every run's test is one the harness's runner reads, and the judges find every picture they read in their run."""
    import tempfile
    sys.path.insert(0, str(TREE / "tools" / "lumacore"))
    import luma_test
    checked = 0
    with tempfile.TemporaryDirectory() as folder:
        for path in plan(pathlib.Path(folder)):
            test = json.loads((path / "test.json").read_text(encoding="utf-8"))
            bare = pathlib.Path(folder) / "bare" / test["name"]
            bare.mkdir(parents=True)
            (bare / "test.json").write_text(json.dumps({k: v for k, v in test.items() if k != "player" or "at" not in v}), encoding="utf-8")
            try:
                luma_test.read_test(bare)
            except luma_test.HarnessError as error:
                print(f"w7_visual_audit self-test: {test['name']}: the runner refuses it: {error}")
                return 1
            if max(test["window"][1], 0) > 2130:
                print(f"w7_visual_audit self-test: {test['name']}: a window this desktop cuts")
                return 1
            checked += 1
    # A missing picture is never a pass.
    with tempfile.TemporaryDirectory() as folder:
        code = judge(pathlib.Path(folder))
        rows = json.loads((pathlib.Path(folder) / "audit.json").read_text(encoding="utf-8"))
        if code == 0 or any(r["verdict"] == "PASS" for r in rows):
            print("w7_visual_audit self-test: an audit with no pictures passes something")
            return 1
    # A twinkle in step at 15 a second fails, at 2 a second passes.
    t = np.arange(60)
    for rate, want in ((15.0, "FAIL"), (2.0, "PASS")):
        frames = []
        for i in t:
            f = np.full((54, 96, 3), 0.2, np.float32)
            f[15:40, 35:61] = 0.5 + 0.4 * np.sin(2 * np.pi * rate * i / 60.0)
            f[15:32, 79:93] = 0.5 + 0.4 * np.sin(2 * np.pi * rate * i / 60.0 + 1.0)
            frames.append(f)
        got = twinkle_speed("t", frames)["verdict"]
        if got != want:
            print(f"w7_visual_audit self-test: a twinkle of {rate} a second is {got}")
            return 1
    print(f"w7_visual_audit self-test: pass ({checked} runs read by the runner, a missing picture never passes, the twinkle rate holds)")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="what", required=True)
    for name in ("plan", "capture", "judge"):
        p = sub.add_parser(name)
        p.add_argument("--out", required=True)
        p.add_argument("--only", default="")
        if name == "capture":
            p.add_argument("--bin", required=True)
            p.add_argument("--pak", required=True)
            p.add_argument("--warm", required=True)
            p.add_argument("--renderer", default="d3d12")
    sub.add_parser("self-test")
    args = parser.parse_args(argv)
    if args.what == "self-test":
        return self_test()
    out = pathlib.Path(args.out).resolve()
    only = {x for x in args.only.split(",") if x}
    if unknown := only - {name for name, _ in runs()}:
        parser.error(f"--only: no run is called {', '.join(sorted(unknown))}")
    if args.what == "plan":
        for folder in plan(out, only):
            print(folder)
        return 0
    if args.what == "capture":
        return 1 if capture(out, pathlib.Path(args.bin).resolve(), pathlib.Path(args.pak).resolve(), pathlib.Path(args.warm).resolve(), args.renderer, only) else 0
    return judge(out)


if __name__ == "__main__":
    sys.exit(main())
