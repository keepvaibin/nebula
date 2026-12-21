# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Motion: boiling, lights that twinkle together, the way into first person, and history that starts again once a cut."""
from __future__ import annotations


import numpy as np

import imaging
from judge_lighting_pbr import matched
from verdict import SCENE, Finding, Region

BOIL_LIMIT = 0.02
LOCKSTEP_LIMIT = 0.5
SHARP_LEAST = 0.45
STRETCH_LIMIT = 0.03
JUMP_LIMIT = 4.0
BACK_LIMIT = 0.01
CLOSES_LEAST = 0.1     # how far in the view goes at the least, in log scale: less is no way in at all
LOST_LIMIT = 0.2
MIX_LIMIT = 0.02


def shimmer(frames: list, region: Region = SCENE, limit: float = BOIL_LIMIT, tile: int = 32) -> Finding:
    """Boiling: the part of a pixel's light that goes up and down from frame to frame, with what changes steadily taken
    out, |before - 2 now + after| / 4 in log light; the 95th percentile of the tiles' root mean squares. The camera is
    still, or the frames were moved onto one another before (`follow`)."""
    if len(frames) < 3:
        raise ValueError("shimmer needs three frames or more")
    mask = region.mask(frames[0])
    light = [imaging.log_light(f, 0.02) @ imaging.LUMA for f in frames]
    energy = np.zeros(mask.shape)
    for i in range(1, len(light) - 1):
        energy += ((light[i - 1] - 2.0 * light[i] + light[i + 1]) / 4.0) ** 2
    energy /= len(light) - 2
    height, width = mask.shape
    rows, columns = height // tile, width // tile
    cut = (slice(0, rows * tile), slice(0, columns * tile))
    inside = mask[cut].reshape(rows, tile, columns, tile).sum(axis=(1, 3))
    sums = (energy * mask)[cut].reshape(rows, tile, columns, tile).sum(axis=(1, 3))
    use = inside >= 0.5 * tile * tile
    if not use.any():
        return Finding("motion.shimmer", float("nan"), limit, "log light", detail="no tile in the region")
    values = np.where(use, np.sqrt(sums / np.maximum(inside, 1)), -1.0)
    y, x = np.unravel_index(int(values.argmax()), values.shape)
    return Finding("motion.shimmer", float(np.percentile(values[use], 95)), limit, "log light", box=(x * tile, y * tile, (x + 1) * tile, (y + 1) * tile),
                   detail=f"worst tile {values[y, x]:.3f}, {int(use.sum())} tiles", advice="the surface boils while nothing on it moves")


def follow(frames: list, patch: int = 28, search: int = 14) -> list:
    """Each frame moved onto the middle one, by an affine fit to patches found in both: a slow camera's motion out."""
    middle = len(frames) // 2
    grey = [imaging.log_light(f, 0.01) @ imaging.LUMA for f in frames]
    out = []
    for i, frame in enumerate(frames):
        if i == middle:
            out.append(frame)
            continue
        onto, _ = affine(grey[middle], grey[i], patch, search)
        height, width = grey[i].shape
        y, x = np.mgrid[0:height, 0:width].astype(np.float64)
        to = np.stack([x, y, np.ones_like(x)], axis=-1) @ onto
        out.append(imaging.sample(frame, to[..., 0], to[..., 1]).astype(np.float32))
    return out


def affine(a: np.ndarray, b: np.ndarray, patch: int = 28, search: int = 14, guess: np.ndarray | None = None) -> tuple[np.ndarray, int]:
    """The affine map (3 x 2) from grey picture a to b that most patches agree on, by least squares with the farthest
    tenth left out three times over, and how many patches it rests on."""
    onto = np.array([[1.0, 0.0], [0.0, 1.0], [0.0, 0.0]]) if guess is None else guess
    pairs = matched(a, b, onto, patch, patch, search)
    if len(pairs) < 8:
        return onto, 0
    for _ in range(4):
        points = np.c_[pairs[:, :2], np.ones(len(pairs))]
        fit = np.linalg.lstsq(points, pairs[:, 2:], rcond=None)[0]
        miss = np.hypot(*(points @ fit - pairs[:, 2:]).T)
        keep = miss <= max(1.5, float(np.percentile(miss, 85)))
        if keep.all() or keep.sum() < 8:
            break
        pairs = pairs[keep]
    return fit, len(pairs)


def lights(frames: list, boxes: list) -> np.ndarray:
    """The light of each small thing over time: `boxes` in shares of the picture, one a light; its brightest tenth."""
    series = []
    height, width = frames[0].shape[:2]
    for x0, y0, x1, y1 in boxes:
        part = (slice(int(y0 * height), int(np.ceil(y1 * height))), slice(int(x0 * width), int(np.ceil(x1 * width))))
        values = [np.sort(imaging.luminance(f[part]), axis=None) for f in frames]
        series.append([float(v[-max(1, len(v) // 10):].mean()) for v in values])
    return np.array(series)


def twinkle(series: np.ndarray, limit: float = LOCKSTEP_LIMIT) -> Finding:
    """Star Bits that flash as one: the middle of the correlations between every two lights over time, each with its
    slow drift taken out. One counter for all gives 1; phases of their own give about 0."""
    series = np.asarray(series, np.float64)
    if series.ndim != 2 or series.shape[0] < 2 or series.shape[1] < 12:
        return Finding("motion.twinkle", float("nan"), limit, "correlation", detail="two lights and twelve frames at least")
    t = np.linspace(-1.0, 1.0, series.shape[1])
    flat = series - np.stack([np.polyval(np.polyfit(t, row, 1), t) for row in series])
    moves = flat.std(axis=1) > 0.01 * np.maximum(series.mean(axis=1), 1e-6)
    if moves.sum() < 2:
        return Finding("motion.twinkle", float("nan"), limit, "correlation", detail="the lights do not twinkle at all")
    flat = flat[moves]
    unit = flat / np.linalg.norm(flat, axis=1, keepdims=True)
    both = (unit @ unit.T)[np.triu_indices(len(unit), 1)]
    return Finding("motion.twinkle", float(np.median(both)), limit, "correlation", detail=f"{len(unit)} lights", advice="the Star Bits flash in step")


def sharpness(rgb: np.ndarray, region: Region = SCENE, least: float = SHARP_LEAST) -> Finding:
    """A picture smeared as a whole has no edge left: the steepest thousandth of its steps from pixel to pixel, in log
    light."""
    grey = imaging.log_light(rgb) @ imaging.LUMA
    wide = np.pad(grey, 1, mode="edge")
    slope = np.hypot((wide[1:-1, 2:] - wide[1:-1, :-2]) / 2, (wide[2:, 1:-1] - wide[:-2, 1:-1]) / 2)
    mask = imaging.lowest(region.mask(rgb).astype(np.uint8), 3) > 0
    value = float(np.percentile(slope[mask], 99.9)) if mask.any() else float("nan")
    return Finding("motion.sharpness", value, least, "log light a pixel", at_most=False, advice="the whole picture is smeared (a blur over the swoop, or the last picture mixed in)")


def first_person(frames: list, region: Region = SCENE, stretch: float = STRETCH_LIMIT, jump: float = JUMP_LIMIT, least: float = SHARP_LEAST) -> list:
    """The way in: the view closes in on one point, always inward, at a pace without a jerk, with one scale both ways,
    and every frame sharp. The scale from each frame to the next comes from patches found in both."""
    if len(frames) < 4:
        raise ValueError("the way into first person needs four frames or more")
    divide = max(1, frames[0].shape[0] // 360)
    grey = [imaging.log_light(imaging.resize(f, f.shape[1] // divide, f.shape[0] // divide), 0.01) @ imaging.LUMA for f in frames]
    wide, tall, held = [], [], []
    last = None
    for a, b in zip(grey, grey[1:]):
        fit, count = affine(a, b, guess=last)
        if count < 8 and last is not None:
            fit, count = affine(a, b)
        if count < 8:
            held.append(len(wide))
            wide.append(np.nan)
            tall.append(np.nan)
            last = None
            continue
        last = fit
        wide.append(float(np.hypot(*fit[0])))
        tall.append(float(np.hypot(*fit[1])))
    pace = np.log(np.sqrt(np.array(wide) * np.array(tall)))
    # Going forward over a floor scales up and down more than across, a little more each step. A stretch is what one
    # step has beyond the two beside it.
    aspect = np.abs(np.log(np.array(wide) / np.array(tall)))
    beside = np.pad(np.nan_to_num(aspect), 1, mode="edge")
    ratio = aspect - np.maximum(beside[:-2], beside[2:])
    if len(ratio) > 1:      # the ends have one neighbour
        ratio[0], ratio[-1] = aspect[0] - beside[2], aspect[-1] - beside[-3]
    moving = pace[np.isfinite(pace)]
    findings = []
    lost = len(held) / len(pace)
    findings.append(Finding("motion.entry_stretch", max(0.0, float(np.nanmax(ratio))) if len(moving) else float("nan"), stretch, "of one way against the other",
                            detail=f"frame {int(np.nanargmax(ratio)) + 1}" if len(moving) else "", advice="the picture is stretched on the way in"))
    back = float(-np.minimum(moving, 0.0).sum()) if len(moving) else float("nan")
    findings.append(Finding("motion.entry_back", back, BACK_LIMIT, "log scale", advice="the view goes back out on the way in"))
    findings.append(Finding("motion.entry_closes", float(moving.sum()) if len(moving) else float("nan"), CLOSES_LEAST, "log scale", at_most=False,
                            advice="the view never closes in: first person was not entered"))
    # A pace without a jerk: no step many times the two beside it.
    beside = [(abs(moving[i]), max(abs(moving[i - 1]), abs(moving[i + 1]), 0.004)) for i in range(1, len(moving) - 1)]
    worst = max((m / n for m, n in beside), default=float("nan"))
    findings.append(Finding("motion.entry_jump", float(worst), jump, "times the steps beside it", advice="the view jumps on the way in"))
    findings.append(Finding("motion.entry_lost", lost, LOST_LIMIT, "of the steps", detail=f"{len(held)} of {len(pace)}", advice="frames with nothing of the one before in them"))
    blurred = [sharpness(f, region, least) for f in frames]
    findings.append(min(blurred, key=lambda f: f.value if np.isfinite(f.value) else -1.0))
    return findings


def shot_resets(shots: list, history: list, cuts: list) -> list:
    """`shots`: the shot id of each picture; `history`: how many frames of history each picture had to use; `cuts`: the
    pictures that begin a new shot. The id goes up by one at each cut and nowhere else, and history is 0 there and
    nowhere else after the first picture."""
    shots, history = np.asarray(shots, np.int64), np.asarray(history, np.int64)
    if len(shots) < 2 or len(shots) != len(history):
        return [Finding(name, float("nan"), 0.0, "faults", detail="no record of shots") for name in ("motion.shot_id", "motion.history_reset")]
    change = np.diff(shots)
    expected = np.zeros(len(change), np.int64)
    for cut in cuts:
        if 1 <= cut < len(shots):
            expected[cut - 1] = 1
    wrong = np.nonzero(change != expected)[0] + 1
    reset = np.zeros(len(shots), bool)
    reset[[c for c in cuts if 0 <= c < len(shots)]] = True
    reset[0] = history[0] == 0      # the first picture may come from either side of a start
    bad = np.nonzero((history == 0) != reset)[0]
    return [Finding("motion.shot_id", float(len(wrong)), 0.0, "faults", detail="" if len(wrong) == 0 else f"first at picture {wrong[0]}",
                    advice="the shot id does not go up once, and only, at a cut"),
            Finding("motion.history_reset", float(len(bad)), 0.0, "faults", detail="" if len(bad) == 0 else f"first at picture {bad[0]}",
                    advice="history is kept over a cut, or thrown away without one")]


def after_cut(first: np.ndarray, last: np.ndarray, fresh: np.ndarray, limit: float = MIX_LIMIT) -> Finding:
    """Nothing of the old shot in the new one's first picture: how much of `last` (the old shot's last picture) is
    mixed into `first`, against `fresh`, the same picture made with no history. The least-squares share."""
    one, old, new = (imaging.linear(p).astype(np.float64) for p in (first, last, fresh))
    way = old - new
    size = float((way * way).sum())
    if size < 1e-9:
        return Finding("motion.after_cut", float("nan"), limit, "of the old shot", detail="the two shots are one picture")
    return Finding("motion.after_cut", float(((one - new) * way).sum() / size), limit, "of the old shot", advice="the old shot shows through after the cut")
