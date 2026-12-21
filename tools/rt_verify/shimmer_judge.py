#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""shimmer_judge.py: Audit 05 section 11's consecutive-frame shimmer test. Eight consecutive ray-traced frames of a
target, with the camera still and with it moving a fixed step a frame, measured against the 4096-path reference made at
the very same camera places.

    python -X utf8 -I tools/rt_verify/shimmer_judge.py plan --out DIR [--targets pipe,saucer,shore,waterfall]
    python -X utf8 -I tools/rt_verify/shimmer_judge.py capture --out DIR --bin BIN --pak GAME.PAK [--renderer d3d12]
    python -X utf8 -I tools/rt_verify/shimmer_judge.py judge --out DIR [--renderer d3d12]
    python -X utf8 -I tools/rt_verify/shimmer_judge.py self-test

`plan` writes two harness tests a target (tools/lumacore/luma_test.py): the ray-traced run and the reference run.
`capture` plays them (it takes no lock: run it under orchestrator.py run-with-lock --resources gpu). `judge` reads the
pictures and writes shimmer.json, shimmer.md and a picture of each target's jitter.

The runs (frames count from the stage's first, 60 world steps a second):
    ray traced   200 the camera at its place; 290 the world held; 330-337 `s0`-`s7`, the still frames (the world held,
                 so anything that changes between them is the renderer's own); 340 the world let go; from 350 the camera
                 goes TURN degrees round the place it looks at each frame; 360-367 `m0`-`m7`, the moving frames.
    reference    --diagnostics rt-paths (16 paths a pixel a frame while the world is held, no filter, no upscaler):
                 the same place, the world held at 290, `h0`-`h7` eight frames apart once 4096 paths are in (the
                 reference's own frame-to-frame noise); then for each camera place k of the moving frames the world let go
                 for one step, the camera at round(TURN * k), held again, and `r<k>` 258 frames later.

The figure (`jitter`, in 8-bit luminance levels of the picture as shown): at each pixel of the target's mask, the root
mean square of the frames' second differences over time, (f[i-1] - 2 f[i] + f[i+1]) / sqrt(6), which is the standard
deviation for noise that changes every frame and takes out what changes steadily (a slow drift, a scroll, the camera's
own motion left over after alignment); the score is its mean over the mask.

Moving frames are aligned before they are measured, never by the noisy ray-traced frames themselves: the motion field
from the middle place to each other place is measured on the converged reference pictures of those places (block
matching on a pyramid, sub-pixel), and that one field moves both the ray-traced frame and the reference frame. Whatever
the alignment cannot explain (parallax at edges, what comes into view) is then in both scores alike. Which reference
place each ray-traced frame shows is found, not assumed (`lag`): each frame against the places one step either side;
frames that do not step one place a frame fail (the camera did not move, or moved another way).

The picture itself is judged too (judge_pictures): the whole of it, in colour, HUD left out, against the reference of the place
it shows, by rt_verify.py's own figures and limits (metrics.LIMITS): light and hue of every frame, and of the last still and the last
moving frame also structure, detail, lone bright pixels. Jitter alone rewards a blur, sees no colour and nothing outside the mask.

Pass: jitter(ray traced) <= 1.5 x max(jitter(reference), FLOOR) on the mask, both modes. FLOOR (0.35 levels) is the
smallest figure judged: the 8-bit picture's own rounding gives about 0.29, and it is rt_verify's flicker bound with Ray
Reconstruction. A missing picture, too few frames or two sizes is no pass (exit 2).

Exit 0: every target passes; 1: a target fails; 2: it could not be judged. numpy and Pillow only.
"""
from __future__ import annotations

import argparse
import dataclasses
import json
import math
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import metrics  # noqa: E402

TREE = HERE.parents[1]
# The harness runner's own run lock (it refuses to start while the file exists): one of this tool's, never a
# path another agent's runs share. The card itself is held by the caller (orchestrator.py run-with-lock).
RUN_LOCK = pathlib.Path(os.environ.get("W7_RUN_LOCK", os.path.join(tempfile.gettempdir(), "w7-run.lock")))

FRAMES = 8
RATIO = 1.5
# The surfaces-only figure of a moving camera: a pixel within EDGE_MARGIN of a reference gradient over EDGE_LEVELS levels a
# pixel is left out; judged when SURFACE_SHARE of the mask or more is left.
EDGE_LEVELS, EDGE_MARGIN, SURFACE_SHARE = 6.0, 3, 0.1
FLOOR = 0.35
MEAN_LEVEL_LIMIT = 0.10         # a frame's mean level over the mask may be off the reference's by at most this share
TURN = 0.15                     # degrees round the place looked at, each frame
POSE, HOLD, STILL, LET_GO, MOVE_FROM, MOVE = 200, 290, 330, 340, 350, 360
PREROLL = MOVE - MOVE_FROM      # the camera has moved this many frames before the first moving frame
PATH_FRAMES = 258               # 16 paths a frame: 4096 and two more frames
LUMA = np.array([0.2126, 0.7152, 0.0722])
WINDOW = (3840, 2160)


@dataclasses.dataclass(frozen=True)
class Camera:
    eye: tuple
    at: tuple
    fov: float
    up: tuple = (0.0, 1.0, 0.0)

    def turned(self, degrees: float) -> "Camera":
        """The eye gone this far round the place it looks at, about the camera's up."""
        axis = np.array(self.up, float) / np.linalg.norm(self.up)
        at = np.array(self.at, float)
        v = np.array(self.eye, float) - at
        a = math.radians(degrees)
        v = v * math.cos(a) + np.cross(axis, v) * math.sin(a) + axis * float(axis @ v) * (1.0 - math.cos(a))
        return Camera(tuple(float(x) for x in at + v), self.at, self.fov, self.up)

    def step(self) -> dict:
        return {"eye": [round(float(v), 3) for v in self.eye], "at": [round(float(v), 3) for v in self.at],
                "up": [float(v) for v in self.up], "fov_y": self.fov}


@dataclasses.dataclass(frozen=True)
class Target:
    key: str
    title: str
    stage: str
    camera: Camera
    mask: tuple                 # boxes (x0, y0, x1, y1) in shares of the picture, joined
    player: dict | None = None
    scenario: int = 1
    hud: tuple = ()             # boxes taken out of the mask: the HUD drawn over it, which never moves and would lower the figure
    runs: str = ""              # another target's runs this one is judged on (the same place, a second mask); none of its own
    turn: float = TURN          # degrees a frame: a narrow view turns less, so the picture moves a few pixels a frame as the others'

    @property
    def run_key(self) -> str:
        return self.runs or self.key


# The places of tools/verify/v2_judges/scenes.py (the owner's pictures' cameras), the masks on what Audit 05 names.
TARGETS = (
    Target("pipe", "Good Egg: pipe, grass and rock", "EggStarGalaxy",
           Camera((-16044.82, -11557.917, -10252.774), (-16544.82, -11947.917, -10952.774), 35), ((0.0, 0.2, 0.45, 0.95),),
           {"at": "class:EarthenPipe#1"}),
    Target("saucer", "Battlerock: metal saucer and ship", "BattleShipGalaxy",
           Camera((-17932.059, 8182.48, 4840.677), (-18832.059, 7472.48, 3240.677), 45), ((0.0, 0.5, 0.52, 1.0),),
           {"at": "class:BlueChip#0"}, hud=((0.0, 0.8, 0.17, 0.94),)),
    Target("shore", "Beach Bowl: the sea from the shore", "HeavenlyBeachGalaxy",
           Camera((-6700, -350, 1500), (-7100, -900, 0), 50), ((0.02, 0.4, 0.5, 0.85),), {"position": [-6500, -700, 300]}),
    # The shore's runs again, on the sand and the shallow water over it (the shore's mask is the sky and the water's edge
    # against it).
    Target("shallows", "Beach Bowl: the shallows over the sand", "HeavenlyBeachGalaxy",
           Camera((-6700, -350, 1500), (-7100, -900, 0), 50), ((0.38, 0.25, 0.82, 1.0),), {"position": [-6500, -700, 300]},
           hud=((0.70, 0.38, 0.80, 0.58), (0.82, 0.0, 1.0, 0.32), (0.83, 0.74, 1.0, 0.94)), runs="shore"),
    Target("waterfall", "Honeyhive: the waterfall", "HoneyBeeKingdomGalaxy",
           Camera((-1736, -4685, 6165), (-1467, -4427, 5216), 6), ((0.31, 0.05, 0.69, 0.58),), turn=0.02),
)
BY_KEY = {t.key: t for t in TARGETS}
_STILL = ("GALAXY_DYNAMIC_RESOLUTION=0", "GALAXY_FRAME_GENERATION=0", "GALAXY_MAX_FPS=60")
TRACED = ("GALAXY_RAY_TRACING=1", "GALAXY_RAY_TRACING_QUALITY=high", "GALAXY_UPSCALER=dlss", "GALAXY_TEMPORAL_QUALITY=quality",
          "GALAXY_RAY_TRACING_DENOISER=dlss") + _STILL
REFERENCE = ("GALAXY_RAY_TRACING=1", "GALAXY_RAY_TRACING_QUALITY=high", "GALAXY_UPSCALER=bilinear", "GALAXY_AA=off",
             "GALAXY_RAY_TRACING_DENOISER=built-in") + _STILL


def moving_places() -> list:
    """The camera place (in steps of TURN) each moving frame should show, with one frame between a camera step and its
    picture: frame i shows place PREROLL + i."""
    return [PREROLL + i for i in range(FRAMES)]


def reference_places() -> list:
    first = moving_places()[0] - 1
    return list(range(first, moving_places()[-1] + 2))


# ---- the harness tests -----------------------------------------------------------------------------------------------

def _test(name: str, about: str, target: Target, settings, steps, diagnostics=()) -> dict:
    test = {"harness": 1, "name": name, "about": about, "stage": {"name": target.stage, "scenario": target.scenario},
            "limit_seconds": 3600 if diagnostics else 1200, "window": list(WINDOW), "settings": list(settings), "steps": sorted(steps, key=lambda s: s["at"]),
            "expect": []}
    if target.player:
        test["player"] = dict(target.player)
    if diagnostics:
        test["diagnostics"] = list(diagnostics)
    return test


def traced_test(target: Target) -> dict:
    steps = [{"at": POSE, "camera": target.camera.step()}, {"at": HOLD, "freeze": True}]
    steps += [{"at": STILL + i, "picture": f"s{i}"} for i in range(FRAMES)]
    steps += [{"at": LET_GO, "freeze": False}]
    # The camera's k-th step goes to place k + 1; one frame later it is shown.
    steps += [{"at": MOVE_FROM + k, "camera": target.camera.turned(target.turn * (k + 1)).step()} for k in range(PREROLL + FRAMES + 2)]
    steps += [{"at": MOVE + i, "picture": f"m{i}"} for i in range(FRAMES)]
    steps += [{"at": MOVE + FRAMES + 10, "end": True}]
    return _test(f"shimmer-{target.key}-traced", f"{target.title}: eight still and eight moving frames, ray traced", target, TRACED, steps)


def reference_test(target: Target) -> dict:
    steps = [{"at": POSE, "camera": target.camera.step()}, {"at": HOLD, "freeze": True}]
    held = HOLD + PATH_FRAMES
    steps += [{"at": held + 8 * j, "picture": f"h{j}"} for j in range(FRAMES)]
    t = held + 8 * FRAMES + 2
    # One world step a place, as the traced frames take one a frame: what moves by itself (water, a waterfall, the sky)
    # is then as far along at each place as in the traced frame of that place, and the alignment, measured on the
    # reference, holds for both (with two steps a place the run of 12-15 left Beach Bowl's water edge out of step and
    # read it as 16 levels of jitter). The camera given at the step the world is let go is applied by that one step
    # (the facts' camera.pos, one frame later).
    for k in reference_places():
        steps += [{"at": t, "freeze": False}, {"at": t, "camera": target.camera.turned(target.turn * k).step()}, {"at": t + 1, "freeze": True},
                  {"at": t + 1 + PATH_FRAMES, "picture": f"r{k}"}]
        t += PATH_FRAMES + 4
    steps += [{"at": t + 4, "end": True}]
    return _test(f"shimmer-{target.key}-reference", f"{target.title}: 4096 paths a pixel at each camera place", target, REFERENCE, steps, ("rt-paths",))


def plan(out: pathlib.Path, targets) -> list:
    written = []
    for target in targets:
        if target.runs:
            continue
        for test in (traced_test(target), reference_test(target)):
            folder = out / "tests" / test["name"]
            folder.mkdir(parents=True, exist_ok=True)
            (folder / "test.json").write_text(json.dumps(test, indent=1) + "\n", encoding="utf-8", newline="\n")
            written.append(folder)
    return written


def capture(out: pathlib.Path, bins: pathlib.Path, pak: pathlib.Path, renderer: str, targets, warm: pathlib.Path, looks=("traced", "reference")) -> int:
    failed = 0
    for folder in plan(out, targets):
        if not folder.name.endswith(tuple(f"-{look}" for look in looks)):
            continue
        name = folder.name
        work = out / "runs" / f"{name}-{renderer}"
        shutil.rmtree(work, ignore_errors=True)
        command = [sys.executable, "-B", "-X", "utf8", "-I", str(TREE / "tools" / "lumacore" / "luma_test.py"), "run", str(folder), "--bin", str(bins),
                   "--renderer", renderer, "--work", str(work), "--pak", str(pak), "--who", "a10-shimmer", "--warm", str(warm), "--lock", str(RUN_LOCK)]
        env = {k: v for k, v in os.environ.items() if not k.startswith(("GALAXY_", "NEBULA_", "GIT_"))}
        with open(out / "capture.log", "ab") as log:
            code = subprocess.run(command, stdout=log, stderr=subprocess.STDOUT, env=env).returncode
        played = work / "runs" / name / name / renderer
        pictures = played / "pictures"
        target = out / "shots" / renderer / name
        shutil.rmtree(target, ignore_errors=True)
        if pictures.is_dir():
            shutil.copytree(pictures, target)
            for kept in ("run.log", "facts.jsonl", "result.json"):
                if (played / kept).is_file():
                    shutil.copy2(played / kept, target / kept)
        count = len(list(target.glob("*.png"))) if target.is_dir() else 0
        print(f"{name} {renderer}: exit {code}, {count} pictures")
        failed += code != 0
    return failed


# ---- pictures --------------------------------------------------------------------------------------------------------

def load(path) -> np.ndarray:
    from PIL import Image
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"), np.float32) / 255.0


def levels(rgb: np.ndarray) -> np.ndarray:
    """Luminance of the picture as shown, in 8-bit levels."""
    return (rgb @ LUMA).astype(np.float32) * 255.0


def mask_of(shape, boxes, out=()) -> np.ndarray:
    height, width = shape[:2]
    mask = np.zeros((height, width), bool)
    for x0, y0, x1, y1 in boxes:
        mask[int(y0 * height):int(math.ceil(y1 * height)), int(x0 * width):int(math.ceil(x1 * width))] = True
    for x0, y0, x1, y1 in out:
        mask[int(y0 * height):int(math.ceil(y1 * height)), int(x0 * width):int(math.ceil(x1 * width))] = False
    return mask


def _box_sum(a: np.ndarray, size: int) -> np.ndarray:
    """Sums over size x size blocks (the picture cut to whole blocks)."""
    h, w = a.shape[0] // size, a.shape[1] // size
    return a[:h * size, :w * size].reshape(h, size, w, size).sum(axis=(1, 3))


def _shift(a: np.ndarray, dx: int, dy: int) -> np.ndarray:
    """a moved so that out[y, x] = a[y + dy, x + dx], edges repeated."""
    h, w = a.shape
    ys = np.clip(np.arange(h) + dy, 0, h - 1)
    xs = np.clip(np.arange(w) + dx, 0, w - 1)
    return a[np.ix_(ys, xs)]


def _half(a: np.ndarray) -> np.ndarray:
    h, w = (a.shape[0] // 2) * 2, (a.shape[1] // 2) * 2
    return a[:h, :w].reshape(h // 2, 2, w // 2, 2).mean(axis=(1, 3))


def sample(a: np.ndarray, x: np.ndarray, y: np.ndarray) -> np.ndarray:
    """Bilinear look-up of a 2D or 3D picture at (x, y), edges repeated."""
    h, w = a.shape[:2]
    x = np.clip(x, 0, w - 1.001)
    y = np.clip(y, 0, h - 1.001)
    x0, y0 = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    fx, fy = x - x0, y - y0
    if a.ndim == 3:
        fx, fy = fx[..., None], fy[..., None]
    return ((a[y0, x0] * (1 - fx) + a[y0, x0 + 1] * fx) * (1 - fy) + (a[y0 + 1, x0] * (1 - fx) + a[y0 + 1, x0 + 1] * fx) * fy).astype(np.float32)


def block_flow(a: np.ndarray, b: np.ndarray, block: int = 16, search: int = 6, levels_down: int = 3) -> tuple:
    """The motion from grey picture a to grey picture b, per block of a: (dx, dy) arrays such that a[y, x] ~ b[y + dy, x + dx],
    found coarse to fine (each level half the size, `search` pixels either way at the coarsest, 2 below), sub-pixel by a
    parabola through the best match and its neighbours; and each block's match error against its own contrast (small:
    trusted)."""
    pyramid_a, pyramid_b = [a], [b]
    for _ in range(levels_down):
        pyramid_a.append(_half(pyramid_a[-1]))
        pyramid_b.append(_half(pyramid_b[-1]))
    flow = None
    for level in range(levels_down, -1, -1):
        pa, pb = pyramid_a[level], pyramid_b[level]
        rows, cols = pa.shape[0] // block, pa.shape[1] // block
        if flow is None:
            guess = np.zeros((rows, cols, 2))
            reach = search
        else:
            # The coarser level's field, twice as long, onto this level's blocks.
            up = np.repeat(np.repeat(flow * 2.0, 2, axis=0), 2, axis=1)
            guess = np.zeros((rows, cols, 2))
            r, c = min(rows, up.shape[0]), min(cols, up.shape[1])
            guess[:r, :c] = up[:r, :c]
            if r < rows:
                guess[r:, :c] = up[r - 1:r, :c]
            if c < cols:
                guess[:, c:] = guess[:, c - 1:c]
            reach = 2
        base = np.round(guess).astype(np.int64)
        costs = np.full((2 * reach + 1, 2 * reach + 1, rows, cols), np.inf)
        h, w = pa.shape
        yy, xx = np.mgrid[0:rows * block, 0:cols * block]
        by, bx = base[..., 1], base[..., 0]
        ey = np.repeat(np.repeat(by, block, axis=0), block, axis=1)
        ex = np.repeat(np.repeat(bx, block, axis=0), block, axis=1)
        own = pa[:rows * block, :cols * block]
        for i, dy in enumerate(range(-reach, reach + 1)):
            ys = np.clip(yy + ey + dy, 0, h - 1)
            for j, dx in enumerate(range(-reach, reach + 1)):
                xs = np.clip(xx + ex + dx, 0, w - 1)
                d = own - pb[ys, xs]
                costs[i, j] = _box_sum(d * d, block)
        flat = costs.reshape(-1, rows, cols)
        best = flat.argmin(axis=0)
        bi, bj = best // (2 * reach + 1), best % (2 * reach + 1)
        sub = np.zeros((rows, cols, 2))
        size = 2 * reach + 1
        r_idx, c_idx = np.mgrid[0:rows, 0:cols]
        c1 = costs[bi, bj, r_idx, c_idx]
        for axis, index in ((0, bj), (1, bi)):
            lo, hi = np.clip(index - 1, 0, size - 1), np.clip(index + 1, 0, size - 1)
            if axis == 0:
                c0, c2 = costs[bi, lo, r_idx, c_idx], costs[bi, hi, r_idx, c_idx]
            else:
                c0, c2 = costs[lo, bj, r_idx, c_idx], costs[hi, bj, r_idx, c_idx]
            denom = c0 - 2 * c1 + c2
            ok = (denom > 1e-9) & (index > 0) & (index < size - 1)
            sub[..., axis] = np.where(ok, np.clip(0.5 * (c0 - c2) / np.where(ok, denom, 1.0), -0.5, 0.5), 0.0)
        flow = np.stack([base[..., 0] + bj - reach + sub[..., 0], base[..., 1] + bi - reach + sub[..., 1]], axis=-1)
        # One block that went its own way among neighbours that agree is a wrong match: the neighbours' median.
        flow = _median3(flow)
    best_cost = np.min(costs.reshape(-1, rows, cols), axis=0)
    contrast = _box_sum((own - own.mean()) ** 2, block) + 1e-6
    return flow, best_cost / contrast


def _median3(flow: np.ndarray) -> np.ndarray:
    padded = np.pad(flow, ((1, 1), (1, 1), (0, 0)), mode="edge")
    stack = np.stack([padded[i:i + flow.shape[0], j:j + flow.shape[1]] for i in range(3) for j in range(3)])
    return np.median(stack, axis=0)


def dense(flow: np.ndarray, shape, block: int = 16) -> tuple:
    """A per-block field at every pixel (each block's value at its middle, bilinear between)."""
    h, w = shape
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    bx = (x - (block - 1) / 2.0) / block
    by = (y - (block - 1) / 2.0) / block
    return sample(flow[..., 0], bx, by), sample(flow[..., 1], bx, by)


def warp(picture: np.ndarray, fx: np.ndarray, fy: np.ndarray) -> np.ndarray:
    h, w = picture.shape[:2]
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    return sample(picture, x + fx, y + fy)


def jitter_map(frames: list) -> np.ndarray:
    """Per pixel, the root mean square of the frames' second differences over time / sqrt(6) (the standard deviation of
    noise that is new each frame)."""
    if len(frames) < 3:
        raise ValueError("three frames or more")
    energy = np.zeros(frames[0].shape, np.float64)
    for i in range(1, len(frames) - 1):
        energy += ((frames[i - 1] - 2.0 * frames[i] + frames[i + 1]) ** 2) / 6.0
    return np.sqrt(energy / (len(frames) - 2)).astype(np.float32)


# ---- judging ---------------------------------------------------------------------------------------------------------

@dataclasses.dataclass
class Verdict:
    target: str
    mode: str
    traced: float
    reference: float
    limit: float
    passed: bool
    p95: float = float("nan")
    detail: str = ""
    lag: list = dataclasses.field(default_factory=list)

    def line(self) -> str:
        word = "PASS" if self.passed else "FAIL"
        return (f"{word} {self.target} {self.mode}: jitter {self.traced:.3f} levels (p95 {self.p95:.3f}), reference {self.reference:.3f}, "
                f"limit {self.limit:.3f}{'; ' + self.detail if self.detail else ''}")


class CannotJudge(Exception):
    pass


def _mean_check(traced: list, reference: np.ndarray, mask: np.ndarray) -> str:
    want = float(reference[mask].mean())
    for i, f in enumerate(traced):
        got = float(f[mask].mean())
        if want > 1.0 and abs(got - want) > MEAN_LEVEL_LIMIT * want:
            return f"frame {i}: mean level {got:.1f} against the reference's {want:.1f}"
    return ""


@dataclasses.dataclass
class Picture:
    """The whole pictures of one mode against their references (judge_pictures)."""
    target: str
    mode: str
    figures: dict
    why: list

    @property
    def passed(self) -> bool:
        return not self.why

    def line(self) -> str:
        f = self.figures
        return (f"{'PASS' if self.passed else 'FAIL'} {self.target} {self.mode}: light {f['energy_low']:.3f}, hue {f['chroma_pct']:.2f}%, "
                f"worst tile {f['tile_pct']:.1f}%, ssim {f['ssim']:.3f}, psnr {f['psnr_db']:.1f}, detail {f['detail']:.3f}, "
                f"bright pixels {f['fireflies_ppm']:.1f} a million{'; ' + '; '.join(self.why) if self.why else ''}")


def judge_pictures(traced: list, references: list, hud=(), target: str = "", moving: bool = False) -> Picture:
    """`traced` and the reference of the place each shows, as shown: 8 bits a channel or 0 to 1. The HUD (`hud`, boxes in shares
    of the picture) is drawn over both and judged in neither."""
    mode = "picture, moving" if moving else "picture, still"
    if not traced or len(traced) != len(references) or len({f.shape for f in (*traced, *references)}) != 1 or traced[0].ndim != 3:
        raise CannotJudge(f"{target} {mode}: {len(traced)} pictures and {len(references)} references of sizes {sorted({f.shape for f in (*traced, *references)})}")
    out = ~mask_of(traced[0].shape, ((0.0, 0.0, 1.0, 1.0),), hud)

    def light(picture):
        return metrics.srgb_to_linear(picture.astype(np.float64) / (255.0 if picture.dtype == np.uint8 else 1.0))
    why, found, kept = [], {}, {}
    for i, (test, ref) in enumerate(zip(traced, references)):
        if id(ref) not in kept:
            kept = {id(ref): light(ref)}
        last, a, b = i == len(traced) - 1, light(test), kept[id(ref)]
        a[out] = b[out]
        if not last:                            # light and hue at a quarter of the size: the same sums
            found = metrics.light_figures(metrics.halved(metrics.halved(a)), metrics.halved(metrics.halved(b)))
        else:
            found = metrics.figures(a, b)
        why += [f"frame {i}: {w}" for w in metrics.over_limits(found, moving)]
    return Picture(target, mode, found, why if len(why) <= 6 else [*why[:2], f"{len(why) - 4} more", *why[-2:]])


def judge_still(traced: list, held: list, mask: np.ndarray, target: str = "") -> Verdict:
    """Eight frames of a still camera and a held world, and eight of the reference held."""
    if len(traced) < FRAMES or len(held) < 3:
        raise CannotJudge(f"{target} still: {len(traced)} frames and {len(held)} reference frames")
    sizes = {f.shape for f in traced + held}
    if len(sizes) != 1:
        raise CannotJudge(f"{target} still: frames of {len(sizes)} sizes {sorted(sizes)}")
    t_map, r_map = jitter_map(traced), jitter_map(held)
    t, r = float(t_map[mask].mean()), float(r_map[mask].mean())
    limit = RATIO * max(r, FLOOR)
    off = _mean_check(traced, held[0], mask)
    v = Verdict(target, "still", t, r, limit, t <= limit and not off, float(np.percentile(t_map[mask], 95)), off)
    v.map = t_map
    return v


def judge_moving(traced: list, places: dict, expected: list, mask: np.ndarray, target: str = "", block: int = 16,
                 game_frames: list | None = None) -> Verdict:
    """Eight frames of a moving camera, and the reference at each camera place (`places`: place -> picture in levels);
    `expected[i]`: the place frame i should show. `game_frames`: the game frame each picture was taken at, from the
    run's facts. Where they are known, they decide which place each frame shows (the camera steps once a game frame):
    a guess from the pictures is fooled where the sky and water move by themselves, and is kept as a note only."""
    if len(traced) < FRAMES:
        raise CannotJudge(f"{target} moving: {len(traced)} frames")
    need = sorted(set(expected) | {p + d for p in expected for d in (-1, 1)})
    missing = [p for p in expected if p not in places]
    if missing:
        raise CannotJudge(f"{target} moving: no reference at places {missing}")
    sizes = {f.shape for f in traced} | {places[p].shape for p in need if p in places}
    if len(sizes) != 1:
        raise CannotJudge(f"{target} moving: frames of {len(sizes)} sizes")
    # Which place each frame shows: the nearest of its own and those either side, on a small blurred copy.
    small = lambda a: _half(_half(_half(a)))
    lag, shown = [], []
    for i, frame in enumerate(traced):
        options = [p for p in (expected[i] - 1, expected[i], expected[i] + 1) if p in places]
        errors = {p: float(np.abs(small(frame) - small(places[p])).mean()) for p in options}
        best = min(errors, key=errors.get)
        shown.append(best)
        lag.append(best - expected[i])
    detail = ""
    if game_frames is not None and len(game_frames) >= len(traced) and all(g is not None for g in game_frames[:len(traced)]):
        guessed = shown
        shown = [expected[0] + (game_frames[i] - game_frames[0]) for i in range(len(traced))]
        lag = [s - e for s, e in zip(shown, expected)]
        if guessed != shown:
            detail = f"the pictures alone suggest places {guessed}; the game's frames {game_frames[:len(traced)]} say {shown}"
        missing = [p for p in shown if p not in places]
        if missing:
            raise CannotJudge(f"{target} moving: the frames show places {shown}, no reference at {missing}")
    steps = np.diff(shown)
    if not np.all(steps == 1):
        detail = "; ".join(x for x in (detail, f"the frames show camera places {shown}, not one step a frame") if x)
    middle = FRAMES // 2
    anchor = places[shown[middle]]
    t_aligned, r_aligned = [], []
    trusted = mask.copy()
    for i, frame in enumerate(traced):
        place = places[shown[i]]
        if i == middle:
            t_aligned.append(frame)
            r_aligned.append(place)
            continue
        flow, error = block_flow(anchor, place, block=block)
        fx, fy = dense(flow, anchor.shape, block)
        t_aligned.append(warp(frame, fx, fy))
        r_aligned.append(warp(place, fx, fy))
        # Blocks the reference could not match (what came into view, a thing in front of another) are left out of both.
        bad = np.repeat(np.repeat(error > 0.25, block, axis=0), block, axis=1)
        cut = np.zeros_like(trusted)
        cut[:bad.shape[0], :bad.shape[1]] = bad
        trusted &= ~cut
    if trusted.sum() < 0.2 * mask.sum():
        raise CannotJudge(f"{target} moving: the reference's motion is trusted on {trusted.sum()} of {mask.sum()} pixels")
    t_map, r_map = jitter_map(t_aligned), jitter_map(r_aligned)
    t, r = float(t_map[trusted].mean()), float(r_map[trusted].mean())
    limit = RATIO * max(r, FLOOR)
    off = _mean_check(traced, anchor, mask)
    detail = "; ".join(x for x in (detail, off, f"{100.0 * trusted.sum() / mask.sum():.0f}% of the mask aligned") if x)
    v = Verdict(target, "moving", t, r, limit, t <= limit and not off and bool(np.all(steps == 1)),
                float(np.percentile(t_map[trusted], 95)), detail, lag)
    v.map, v.shown = np.where(trusted, t_map, 0.0), shown
    # The surfaces alone: the pixels near an edge of the reference (where depth moves one side against the other and
    # no flow of blocks holds both) are where the alignment leaves its residue, in the reference as much as the traced
    # frames, and that residue sets the limit above. Away from the edges is where a surface's own shimmer shows: the
    # same rule again on those pixels only.
    gy, gx = np.gradient(anchor.astype(np.float32))
    edge = np.hypot(gx, gy) > EDGE_LEVELS
    near = edge.copy()
    for dy in range(-EDGE_MARGIN, EDGE_MARGIN + 1):
        for dx in range(-EDGE_MARGIN, EDGE_MARGIN + 1):
            near |= _shift(edge, dx, dy)
    surface = trusted & ~near
    if surface.sum() < SURFACE_SHARE * mask.sum():
        v.surface = None
        v.surface_why = f"{100.0 * surface.sum() / mask.sum():.0f}% of the mask is away from the reference's edges"
    else:
        ts, rs = float(t_map[surface].mean()), float(r_map[surface].mean())
        limit_s = RATIO * max(rs, FLOOR)
        # Tile by tile as well: a shimmering panel over part of the target is diluted in one mean over all of it.
        worst = _worst_tile(t_map, r_map, surface)
        tile_ok = worst is None or worst[0] <= worst[2]
        tile_text = "" if worst is None else (f"worst tile at {worst[3]}: {worst[0]:.3f} against {worst[1]:.3f}, limit {worst[2]:.3f}")
        v.surface = Verdict(target, "moving, surfaces", ts, rs, limit_s,
                            ts <= limit_s and tile_ok and not off and bool(np.all(steps == 1)),
                            float(np.percentile(t_map[surface], 95)),
                            "; ".join(x for x in (f"{100.0 * surface.sum() / mask.sum():.0f}% of the mask, away from edges", tile_text) if x), lag)
        v.surface.map = np.where(surface, t_map, 0.0)
    return v


def _worst_tile(t_map: np.ndarray, r_map: np.ndarray, where: np.ndarray):
    """The tile (a thirtieth of the picture's width, at least 32 pixels) whose traced jitter is furthest over its own
    limit, among tiles half or more in `where`: (traced, reference, limit, (x, y) of its corner in pixels), None
    without such a tile."""
    h, w = t_map.shape
    size = max(32, w // 30)
    worst = None
    for y in range(0, h - size + 1, size):
        for x in range(0, w - size + 1, size):
            cell = where[y:y + size, x:x + size]
            if cell.mean() < 0.5:
                continue
            tt = float(t_map[y:y + size, x:x + size][cell].mean())
            rr = float(r_map[y:y + size, x:x + size][cell].mean())
            limit = RATIO * max(rr, FLOOR)
            if worst is None or tt - limit > worst[0] - worst[2]:
                worst = (tt, rr, limit, (x, y))
    return worst


def picture_frames(facts: pathlib.Path, names) -> list | None:
    """The game frame each named picture was taken at (the harness's facts: picture.<name> -> game_frame), None without
    the facts."""
    if not facts.is_file():
        return None
    found = {}
    for line in facts.read_text(encoding="utf-8", errors="replace").splitlines():
        try:
            fact = json.loads(line)
        except ValueError:
            continue
        key = str(fact.get("key", ""))
        if key.startswith("picture.") and isinstance(fact.get("value"), dict):
            found[key[len("picture."):]] = fact["value"].get("game_frame")
    return [found.get(n) for n in names]


def read_run(folder: pathlib.Path, names) -> list:
    """The pictures as shown, in colour."""
    out = []
    for name in names:
        path = folder / f"{name}.png"
        if not path.is_file():
            raise CannotJudge(f"no picture {path}")
        out.append(load(path))
    return out


def run_faults(folder: pathlib.Path) -> list:
    """Why the run a folder's pictures come from is no passed run, from what was kept beside them."""
    faults = []
    log, result = folder / "run.log", folder / "result.json"
    if log.is_file() and re.search(r"DEVICE REMOVED|DEVICE LOST|VK_ERROR_DEVICE_LOST|device was removed", log.read_text(encoding="utf-8", errors="replace"), re.I):
        faults.append("its run lost the graphics device")
    if result.is_file():
        try:
            said = json.loads(result.read_text(encoding="utf-8"))
        except ValueError:
            said = {}
        if said.get("verdict") != "pass" or said.get("kind", "pass") != "pass":
            faults.append(f"its run ended {said.get('verdict')} ({said.get('kind')})")
    return faults


def drawn_once_each(frames: list, reference: np.ndarray, target: str) -> None:
    """A traced frame has noise of its own, so two alike are one picture kept twice; a band the window cut off is no picture."""
    for a, b in zip(frames, frames[1:]):
        if np.array_equal(a, b):
            raise CannotJudge(f"{target}: two frames in a row are the same picture to the last bit")
    cut = (frames[0].max(1) <= 0.5) & (reference.max(1) > 0.5) if frames[0].shape == reference.shape else np.zeros(1, bool)
    if cut.any():
        raise CannotJudge(f"{target}: {int(cut.sum())} rows of the traced picture are black and the reference's are not")


def save_map(path: pathlib.Path, jitter: np.ndarray, scale: float = 4.0) -> None:
    from PIL import Image
    value = np.clip(jitter / scale, 0.0, 1.0)
    rgb = np.stack([value, value ** 2, 0.2 * (1 - value)], axis=-1)
    Image.fromarray((rgb * 255).astype(np.uint8)).save(path)


def judge(out: pathlib.Path, renderer: str, targets) -> int:
    results, cannot = [], []
    for target in targets:
        traced_dir = out / "shots" / renderer / f"shimmer-{target.run_key}-traced"
        reference_dir = out / "shots" / renderer / f"shimmer-{target.run_key}-reference"
        try:
            still_rgb = read_run(traced_dir, [f"s{i}" for i in range(FRAMES)])
            held_rgb = read_run(reference_dir, [f"h{i}" for i in range(FRAMES)])
            still, held = [levels(f) for f in still_rgb], [levels(f) for f in held_rgb]
            if faults := run_faults(traced_dir) + [f"the reference: {f}" for f in run_faults(reference_dir)]:
                raise CannotJudge("; ".join(faults))
            drawn_once_each(still, held[0], f"{target.key} still")
            results.append(judge_pictures(still_rgb, [held_rgb[0]] * FRAMES, target.hud, target.key))
            mask = mask_of(still[0].shape, target.mask, target.hud)
            # The black bands of a clipped window are no part of the target.
            mask &= held[0] > 0.5
            v = judge_still(still, held, mask, target.key)
            results.append(v)
            save_map(out / f"jitter-{renderer}-{target.key}-still.png", v.map)
            moving_rgb = read_run(traced_dir, [f"m{i}" for i in range(FRAMES)])
            moving = [levels(f) for f in moving_rgb]
            drawn_once_each(moving, held[0], f"{target.key} moving")
            places_rgb = {k: read_run(reference_dir, [f"r{k}"])[0] for k in reference_places()}
            places = {k: levels(f) for k, f in places_rgb.items()}
            v = judge_moving(moving, places, moving_places(), mask, target.key,
                             game_frames=picture_frames(traced_dir / "facts.jsonl", [f"m{i}" for i in range(FRAMES)]))
            results.append(judge_pictures(moving_rgb, [places_rgb[p] for p in v.shown], target.hud, target.key, moving=True))
            results.append(v)
            save_map(out / f"jitter-{renderer}-{target.key}-moving.png", v.map)
            if v.surface is not None:
                results.append(v.surface)
                save_map(out / f"jitter-{renderer}-{target.key}-moving-surfaces.png", v.surface.map)
            else:
                cannot.append(f"{target.key} moving, surfaces: {v.surface_why}")
        except CannotJudge as error:
            cannot.append(f"{target.key}: {error}")
    report = {"renderer": renderer, "ratio": RATIO, "floor": FLOOR, "frames": FRAMES, "turn_degrees": {x.key: x.turn for x in targets},
              "verdicts": [{k: v for k, v in dataclasses.asdict(r).items()} for r in results], "not_judged": cannot}
    (out / f"shimmer-{renderer}.json").write_text(json.dumps(report, indent=1), encoding="utf-8", newline="\n")
    lines = [f"# Shimmer, {renderer}", "", "| target | mode | jitter (levels) | p95 | reference | limit | verdict | detail |", "|---|---|---:|---:|---:|---:|---|---|"]
    for r in results:
        if isinstance(r, Picture):
            lines.insert(1, f"\n{r.line()}")
            continue
        lines.append(f"| {r.target} | {r.mode} | {r.traced:.3f} | {r.p95:.3f} | {r.reference:.3f} | {r.limit:.3f} | {'PASS' if r.passed else 'FAIL'} | {r.detail} |")
    lines += [f"- not judged: {c}" for c in cannot]
    (out / f"shimmer-{renderer}.md").write_text("\n".join(lines) + "\n", encoding="utf-8", newline="\n")
    for r in results:
        print(r.line())
    for c in cannot:
        print(f"NOT JUDGED {c}")
    if cannot or not results:
        return 2
    return 0 if all(r.passed for r in results) else 1


# ---- planted faults --------------------------------------------------------------------------------------------------

def _texture(rng, height: int, width: int) -> np.ndarray:
    """A picture with edges, gradients and fine detail at every scale, in levels."""
    base = np.zeros((height, width))
    for scale in (64, 24, 8, 3):
        coarse = rng.random((height // scale + 2, width // scale + 2))
        y, x = np.mgrid[0:height, 0:width] / scale
        base += sample(coarse.astype(np.float32), x.astype(np.float32), y.astype(np.float32)) * scale ** 0.5
    base = (base - base.min()) / (base.max() - base.min())
    yy, xx = np.mgrid[0:height, 0:width]
    base += 0.3 * ((xx // 40 + yy // 40) % 2)       # hard edges, as a model's
    return (40 + 170 * base / base.max()).astype(np.float32)


def _scene(rng, size=(270, 480), shift=(1.3, 0.4), plateau=False):
    """Reference frames of a camera that moves `shift` pixels a frame, at 12 places; a still held reference. `plateau`: a
    smooth surface (a slow ramp, as a lit metal panel) over the middle of the world, with hard edges round it."""
    h, w = size
    world = _texture(rng, h + 80, w + 80)
    if plateau:
        yy, xx = np.mgrid[0:120, 0:300].astype(np.float32)
        world[110:230, 130:430] = 120.0 + 0.05 * xx + 0.03 * yy
    y, x = np.mgrid[0:h, 0:w].astype(np.float32)
    places = {k: sample(world, x + 40 + shift[0] * k, y + 40 + shift[1] * k) for k in range(12)}
    return world, places


def self_test() -> int:
    rng = np.random.default_rng(7)
    _, places = _scene(rng)
    h, w = places[0].shape
    mask = mask_of((h, w), ((0.1, 0.1, 0.9, 0.9),))
    expected = list(range(2, 2 + FRAMES))
    still_ref = [places[2] + rng.normal(0, 0.05, (h, w)).astype(np.float32) for _ in range(FRAMES)]
    refused, checks = [], 0

    def still_of(noise: float, fixed: float = 0.0, flicker: float = 0.0, black: bool = False) -> list:
        pattern = rng.normal(0, fixed, (h, w)).astype(np.float32) if fixed else 0.0
        frames = []
        for i in range(FRAMES):
            f = places[2] + pattern + rng.normal(0, noise, (h, w)).astype(np.float32)
            if flicker:
                f = f.copy()
                f[60:140, 100:260] += flicker * (1 if i % 2 else -1)
            frames.append(np.zeros_like(f) if black and i == 5 else f)
        return frames

    def moving_of(noise: float, frozen: bool = False, flicker: float = 0.0) -> list:
        frames = []
        for i, k in enumerate(expected):
            f = places[expected[0] if frozen else k] + rng.normal(0, noise, (h, w)).astype(np.float32)
            if flicker:
                f = f.copy()
                f[60:140, 100:260] += flicker * (1 if i % 2 else -1)
            frames.append(f)
        return frames

    # What must pass: a renderer as steady as the reference (a fixed error, the same each frame, is no shimmer), and
    # the reference itself.
    for name, verdict in (("still, steady", judge_still(still_of(0.1, fixed=3.0), still_ref, mask)),
                          ("still, the reference itself", judge_still(still_ref, still_ref, mask)),
                          ("moving, steady", judge_moving(moving_of(0.1), places, expected, mask)),
                          ("moving, the reference itself", judge_moving([places[k] for k in expected], places, expected, mask))):
        checks += 1
        if not verdict.passed:
            print(f"shimmer_judge self-test: '{name}' fails: {verdict.line()}")
            return 1
    # Planted faults: each must fail, and loudly (a verdict, not a crash).
    planted = (("still, noise new each frame (2 levels)", lambda: judge_still(still_of(2.0), still_ref, mask)),
               ("still, a patch that flickers 3 levels", lambda: judge_still(still_of(0.1, flicker=3.0), still_ref, mask)),
               ("still, one black frame", lambda: judge_still(still_of(0.1, black=True), still_ref, mask)),
               ("moving, noise new each frame (2 levels)", lambda: judge_moving(moving_of(2.0), places, expected, mask)),
               ("moving, a patch that flickers 3 levels", lambda: judge_moving(moving_of(0.1, flicker=3.0), places, expected, mask)),
               ("moving, a camera that never moved", lambda: judge_moving(moving_of(0.1, frozen=True), places, expected, mask)))
    for name, run in planted:
        checks += 1
        verdict = run()
        if verdict.passed:
            print(f"shimmer_judge self-test: planted fault '{name}' passes: {verdict.line()}")
            return 1
        refused.append(f"{name}: {verdict.line()}")
    # The surfaces-only figure: on a world with a smooth panel, a steady renderer passes it, and a faint shimmer on
    # the panel alone (1 level, new each frame), the size the edges' residue can hide in the whole mask, fails it.
    _, flat = _scene(np.random.default_rng(11), plateau=True)
    panel = np.zeros((h, w), bool)
    panel[90:170, 110:340] = True

    def flat_moving(noise: float, on_panel: float = 0.0) -> list:
        frames = []
        for k in expected:
            f = flat[k] + rng.normal(0, noise, (h, w)).astype(np.float32)
            if on_panel:
                f = f + np.where(panel, rng.normal(0, on_panel, (h, w)), 0.0).astype(np.float32)
            frames.append(f)
        return frames

    checks += 1
    steady = judge_moving(flat_moving(0.1), flat, expected, mask)
    if steady.surface is None or not steady.surface.passed:
        print(f"shimmer_judge self-test: a steady renderer's surfaces fail or are not judged: "
              f"{steady.surface.line() if steady.surface else steady.surface_why}")
        return 1
    checks += 1
    shimmer = judge_moving(flat_moving(0.1, on_panel=1.0), flat, expected, mask)
    if shimmer.surface is None or shimmer.surface.passed:
        print(f"shimmer_judge self-test: a panel that shimmers passes its surfaces: "
              f"{shimmer.surface.line() if shimmer.surface else shimmer.surface_why}")
        return 1
    refused.append(f"moving, a smooth panel shimmering 1 level (whole mask {'passes' if shimmer.passed else 'fails'}): {shimmer.surface.line()}")
    # The game's frames decide the places: consecutive frames over a scene whose pictures alone mislead pass, and a
    # skipped game frame (two steps between pictures) fails.
    checks += 1
    told = judge_moving(moving_of(0.1), places, expected, mask, game_frames=list(range(500, 500 + FRAMES)))
    if not told.passed:
        print(f"shimmer_judge self-test: consecutive game frames fail: {told.line()}")
        return 1
    checks += 1
    skipped = judge_moving([places[k] for k in expected[:4]] + [places[k + 1] for k in expected[4:7]] + [places[expected[7] + 1]],
                           places, expected, mask, game_frames=[500, 501, 502, 503, 505, 506, 507, 508])
    if skipped.passed:
        print(f"shimmer_judge self-test: a skipped game frame passes: {skipped.line()}")
        return 1
    refused.append(f"moving, a game frame skipped between pictures: {skipped.line()}")
    # The whole picture, in colour: a traced picture with its own noise passes, and each fault that jitter in a mask is blind to fails.
    from PIL import Image, ImageFilter
    tint = np.array([1.0, 0.75, 0.5], np.float32)
    truth = np.clip(places[2][..., None] * tint / 255.0, 0.0, 1.0).astype(np.float32)

    def coloured(change=lambda a: a) -> list:
        return [np.clip(change(truth + rng.normal(0, 0.003, truth.shape).astype(np.float32)), 0.0, 1.0) for _ in range(FRAMES)]

    def blurred(a):
        return np.asarray(Image.fromarray((np.clip(a, 0, 1) * 255 + 0.5).astype(np.uint8)).filter(ImageFilter.GaussianBlur(2)), np.float32) / 255.0

    def outside(a):
        return np.where(mask[..., None], a, 0.0)

    sound = judge_pictures(coloured(), [truth] * FRAMES)
    checks += 1
    if not sound.passed:
        print(f"shimmer_judge self-test: a sound picture fails: {sound.line()}")
        return 1
    for name, change in (("a blur of 2 pixels", blurred), ("red and blue swapped", lambda a: a[..., ::-1]), ("black outside the mask", outside),
                         ("no display encode", lambda a: metrics.srgb_to_linear(np.clip(a, 0, 1))), ("55 hundredths of the light", lambda a: a * 0.75)):
        checks += 1
        verdict = judge_pictures(coloured(change), [truth] * FRAMES)
        if verdict.passed:
            print(f"shimmer_judge self-test: the picture with {name} passes: {verdict.line()}")
            return 1
        refused.append(f"the picture with {name}: {verdict.line()}")
    # What cannot be judged is never a pass.
    for name, run in (("too few frames", lambda: judge_still(still_ref[:3], still_ref, mask)),
                      ("no reference for a place", lambda: judge_moving(moving_of(0.1), {k: v for k, v in places.items() if k != 5}, expected, mask)),
                      ("two sizes", lambda: judge_still(still_of(0.1)[:7] + [places[2][:-2]], still_ref, mask))):
        checks += 1
        try:
            run()
        except CannotJudge:
            refused.append(f"{name}: not judged")
            continue
        print(f"shimmer_judge self-test: '{name}' was judged")
        return 1
    # The plan's runs are harness tests the runner reads, and the pictures the judge reads are in them.
    with tempfile.TemporaryDirectory() as folder:
        written = plan(pathlib.Path(folder), TARGETS)
        sys.path.insert(0, str(TREE / "tools" / "lumacore"))
        try:
            import luma_test  # noqa: E402
            for test_folder in written:
                test = json.loads((test_folder / "test.json").read_text(encoding="utf-8"))
                # The runner's own reading of the test (a class by name needs the game's types: the steps are read
                # without the player's place).
                bare = pathlib.Path(folder) / "bare" / test["name"]
                bare.mkdir(parents=True)
                (bare / "test.json").write_text(json.dumps({k: v for k, v in test.items() if k != "player"}), encoding="utf-8")
                luma_test.read_test(bare)
                names = {s["picture"] for s in test["steps"] if "picture" in s}
                want = ({f"s{i}" for i in range(FRAMES)} | {f"m{i}" for i in range(FRAMES)}) if test["name"].endswith("traced") else \
                    ({f"h{i}" for i in range(FRAMES)} | {f"r{k}" for k in reference_places()})
                if names != want:
                    print(f"shimmer_judge self-test: {test['name']} takes {sorted(names)}, the judge reads {sorted(want)}")
                    return 1
                checks += 1
        finally:
            sys.path.pop(0)
    for line in refused:
        print(f"  refused: {line}")
    print(f"shimmer_judge self-test: pass ({checks} checks, {len(refused)} planted faults refused)")
    return 0


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="what", required=True)
    for name in ("plan", "capture", "judge"):
        p = sub.add_parser(name)
        p.add_argument("--out", required=True)
        p.add_argument("--targets", default=",".join(t.key for t in TARGETS))
        p.add_argument("--renderer", default="d3d12")
        if name == "capture":
            p.add_argument("--bin", required=True)
            p.add_argument("--pak", required=True)
            p.add_argument("--warm", required=True, help="a folder whose Nebula/vendor holds the upscaler's libraries")
            p.add_argument("--looks", default="traced,reference", help="which of each target's runs: traced, reference or both")
    sub.add_parser("self-test")
    args = parser.parse_args(argv)
    if args.what == "self-test":
        return self_test()
    out = pathlib.Path(args.out).resolve()
    keys = [k for k in args.targets.split(",") if k]
    if not keys or any(k not in BY_KEY for k in keys):
        parser.error(f"--targets {args.targets!r}: names of {', '.join(BY_KEY)} are needed")
    targets = [BY_KEY[k] for k in keys]
    if args.what == "plan":
        for folder in plan(out, targets):
            print(folder)
        return 0
    if args.what == "capture":
        return 1 if capture(out, pathlib.Path(args.bin).resolve(), pathlib.Path(args.pak).resolve(), args.renderer, targets, pathlib.Path(args.warm).resolve(),
                                tuple(x for x in args.looks.split(",") if x)) else 0
    return judge(out, args.renderer, targets)


if __name__ == "__main__":
    sys.exit(main())
