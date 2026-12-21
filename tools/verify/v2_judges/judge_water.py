# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Water: console paint at the rim and on the bed, the seam of pale and deep, waves everywhere, what stays in the bowl,
the view under water, and a waterfall whose refraction goes with the water."""
from __future__ import annotations

import numpy as np

import imaging
from verdict import LEAST_SEEN, SCENE, Finding, Region, unseen

SQUARES_LIMIT = 0.07
SEAM_LIMIT = 0.14
STREAK_LIMIT = 0.085
STILL_FALL_SHORT, STILL_FALL_LONG = 0.75, 0.5
FLOW_LEAST = 2.0
WAVE_FLOOR, WAVE_COVER = 0.012, 0.9
SPILL_LIMIT = 0.01
CLARITY_LEAST = 0.6
BLOCK_LIMIT = 1.35


def squares(rgb: np.ndarray, region: Region, limit: float = SQUARES_LIMIT, longest: int = 1600, tile: int = 200) -> Finding:
    """Squares and rectangles of one shade each: a texture of a few texels or a world cell drawn as it is. Their sides
    go two ways. The straight edges of rippling water go one way in any one place, so the share of edge length that
    goes a second way, 40 degrees or more from the first, tells the two apart."""
    small, scale = imaging.fit(rgb, longest)
    mask = region.mask(small)
    core = imaging.lowest(mask.astype(np.uint8), 3) > 0
    if core.sum() < LEAST_SEEN:
        return unseen("water.squares", limit, "of edge length")
    edges = imaging.straight_edges(imaging.log_light(small), mask=core, least_length=8.0)
    edges = edges.keep((edges.step @ imaging.LUMA > 0.08) & (edges.uneven < 0.5))
    way = np.degrees(np.arctan2(edges.way[:, 1], edges.way[:, 0])) % 180.0
    x, y = (edges.x0 + edges.x1) / 2, (edges.y0 + edges.y1) / 2
    place = (y // tile).astype(np.int64) * 4096 + (x // tile).astype(np.int64)
    total = second = 0.0
    worst, where = 0.0, None
    turns = np.arange(0, 180, 3)
    for cell in np.unique(place):
        here = place == cell
        length = edges.length[here]
        total += length.sum()
        if len(length) < 6:
            continue
        near = np.abs((way[here][None] - turns[:, None] + 90.0) % 180.0 - 90.0) <= 8.0
        sums = (near * length).sum(axis=1)
        first = int(sums.argmax())
        far = np.abs((turns - turns[first] + 90.0) % 180.0 - 90.0) >= 40.0
        most = float(sums[far].max())
        second += most
        if most > worst:
            worst = most
            where = (x[here].min() * scale, y[here].min() * scale, x[here].max() * scale, y[here].max() * scale)
    area = max(int(core.sum()), 1)
    # A handful of edges says nothing: plain water has almost none.
    value = second / total if total > 0.0 and second >= 0.1 * np.sqrt(area) else 0.0
    return Finding("water.squares", value, limit, "of edge length", box=where, detail=f"{second:.0f} of {total:.0f} px, {area} px of water",
                   advice="squares of flat colour: console paint or world cells shown as they are")


def seam(rgb: np.ndarray, region: Region, limit: float = SEAM_LIMIT, size: int = 480, angles: int = 60) -> Finding:
    """A straight line across open water where its colour jumps: one body of water ends and another begins. Looked for
    in colour alone, which ripples change little; the longest line as a share of the picture's long side."""
    small, scale = imaging.fit(rgb, size)
    mask = region.mask(small)
    light = np.log(imaging.linear(small) + 0.02)
    height, width = mask.shape
    allowed = imaging.lowest(mask.astype(np.uint8), 9) > 0
    if allowed.sum() < LEAST_SEEN:
        return unseen("water.seam", limit, "of the long side")
    share = np.maximum(imaging.gaussian(mask.astype(np.float64), 1.5), 1e-3)
    best, ends = 0.0, None
    for tint in (light[..., 1] - light[..., 2], light[..., 0] - light[..., 1]):
        smooth = imaging.gaussian(tint * mask, 1.5) / share
        for k in range(angles):
            angle = np.pi * k / angles
            nx, ny = np.cos(angle), np.sin(angle)
            across = [0.0, (width - 1) * nx, (height - 1) * ny, (width - 1) * nx + (height - 1) * ny]
            along = [0.0, -(width - 1) * ny, (height - 1) * nx, (height - 1) * nx - (width - 1) * ny]
            run, at = imaging.step_run(smooth, allowed, angle, np.arange(min(across), max(across)), min(along), max(along),
                                       0.06, near=3.0, far=7.0, spare=3.0)
            if run > best:
                best, ends = run, at
    box = None if ends is None else tuple(scale * v for v in (min(ends[0], ends[2]), min(ends[1], ends[3]), max(ends[0], ends[2]), max(ends[1], ends[3])))
    return Finding("water.seam", best / max(height, width), limit, "of the long side", box=box,
                   advice="a straight colour seam on open water: two bodies of water meet there")


def _fall_detail(rgb: np.ndarray, box: tuple, radius: int) -> np.ndarray:
    height, width = rgb.shape[:2]
    grey = imaging.log_light(rgb[int(box[1] * height):int(box[3] * height), int(box[0] * width):int(box[2] * width)], 0.02) @ imaging.LUMA
    return grey - imaging.box(grey, radius)


def streaks(rgb: np.ndarray, box: tuple, full_height: int = 0, limit: float = STREAK_LIMIT) -> Finding:
    """Chrome ribs down a waterfall: how much the light changes from one pixel to the next across the fall, at 1080
    lines to the whole picture (`full_height`, when this one is cut out of it)."""
    height, width = rgb.shape[:2]
    part = rgb[int(box[1] * height):int(box[3] * height), int(box[0] * width):int(box[2] * width)]
    scale = max(1.0, (full_height or height) / 1080.0)
    part = imaging.resize(part, max(8, round(part.shape[1] / scale)), max(8, round(part.shape[0] / scale)))
    grey = imaging.log_light(part) @ imaging.LUMA
    return Finding("water.streaks", float(np.abs(np.diff(grey, axis=1)).mean()), limit, "log light a pixel",
                   box=(box[0] * width, box[1] * height, box[2] * width, box[3] * height),
                   advice="mirror-hard ribs over the whole fall")


def fall_flow(frames: list, box: tuple, limit: float | None = None, farthest: int = 120) -> list:
    """Does what is seen in and through a waterfall go with the water? Over the frames (three or more) the share of the
    fine detail's energy that stands still, and how far the detail goes from one frame to the next. A mirror with the
    water's art pasted over it keeps its ribs where they are."""
    if len(frames) < 3:
        raise ValueError("a waterfall's motion needs three frames or more")
    radius = max(3, round(frames[0].shape[0] / 180))
    detail = np.stack([_fall_detail(f, box, radius) for f in frames])
    detail -= detail.mean(axis=(1, 2), keepdims=True)
    energy = float((detail ** 2).mean())
    n = len(frames)
    if energy < 1e-6:
        still, step, best = 1.0, 0, 1.0     # a fall with nothing in it does not flow
    else:
        # What the mean of n frames keeps beyond the 1/n that unrelated frames leave in it.
        still = float(((detail.mean(axis=0) ** 2).mean() * n / energy - 1.0) / (n - 1))
        farthest = min(farthest, detail.shape[1] // 2)
        match = np.zeros(farthest)
        for s in range(farthest):
            a, b = detail[:-1, :detail.shape[1] - s], detail[1:, s:]
            match[s] = float((a * b).sum() / np.sqrt(max(float((a * a).sum() * (b * b).sum()), 1e-12)))
        step = int(match.argmax())
        best = float(match[step])
    height, width = frames[0].shape[:2]
    where = (box[0] * width, box[1] * height, box[2] * width, box[3] * height)
    most = limit if limit is not None else (STILL_FALL_SHORT if n < 8 else STILL_FALL_LONG)
    return [Finding("water.fall_still", still, most, "of the detail's energy", box=where, detail=f"{n} frames",
                    advice="the light behind the fall stands still under moving art"),
            Finding("water.fall_flow", step * 1080.0 / height, FLOW_LEAST, "lines a frame at 1080", at_most=False, box=where,
                    detail=f"the frames fit best {step} px lower ({best:.2f})", advice="the fall's detail does not go down with the water")]


def waves(frames: list, region: Region, mario: tuple, near: float = 0.18, tiles: int = 24) -> list:
    """Waves over the whole body of water, not a ring about Mario: the change over time of each tile of water farther
    than `near` (of the height) from him at `mario` (shares of the picture)."""
    if len(frames) < 4:
        raise ValueError("wave motion needs four frames or more")
    mask = region.mask(frames[0])
    height, width = mask.shape
    size = max(8, height // tiles)
    light = np.stack([imaging.log_light(f, 0.01) @ imaging.LUMA for f in frames])
    light -= np.median(light.reshape(len(frames), -1), axis=1)[:, None, None]
    moving = light.std(axis=0)
    far = []
    for y in range(0, height - size + 1, size):
        for x in range(0, width - size + 1, size):
            part = mask[y:y + size, x:x + size]
            if part.mean() < 0.6:
                continue
            away = np.hypot(x + size / 2 - mario[0] * width, y + size / 2 - mario[1] * height) / height
            if away >= near:
                far.append((float(np.sqrt((moving[y:y + size, x:x + size][part] ** 2).mean())), x, y))
    if not far:
        return [Finding("water.waves_far", float("nan"), WAVE_FLOOR, "log light", at_most=False, detail="no open water far from Mario")]
    values = np.array([f[0] for f in far])
    least = far[int(values.argmin())]
    where = (least[1], least[2], least[1] + size, least[2] + size)
    return [Finding("water.waves_far", float(np.median(values)), WAVE_FLOOR, "log light", at_most=False, box=where,
                    detail=f"{len(far)} tiles", advice="the water far from Mario is still"),
            Finding("water.waves_cover", float((values >= WAVE_FLOOR).mean()), WAVE_COVER, "of the tiles move", at_most=False, box=where,
                    advice="waves only in a part of the water")]


def containment(rgb: np.ndarray, water: Region, outside: Region, reference: np.ndarray | None = None, limit: float = SPILL_LIMIT) -> Finding:
    """Water past the bowl's rim: the share of `outside` that has the water's own colour (within 2.5 deviations of the
    water's log colour) and, when a `reference` without the spill is given, not there too."""
    inside, rim = water.mask(rgb), outside.mask(rgb)
    if inside.sum() < 64 or rim.sum() < 64:
        return Finding("water.containment", float("nan"), limit, "of the rim's outside", detail="no water or no rim to look at")
    light = imaging.log_light(rgb, 0.01)
    centre = np.median(light[inside], axis=0)
    spread = np.cov((light[inside] - centre).T) + np.eye(3) * 0.03 ** 2
    inverse = np.linalg.inv(spread)

    def wet(picture):
        away = imaging.log_light(picture, 0.01) - centre
        return np.einsum("...i,ij,...j->...", away, inverse, away) < 2.5 ** 2
    spilt = wet(rgb) & rim
    if reference is not None:
        spilt &= ~wet(imaging.resize(reference, rgb.shape[1], rgb.shape[0]))
    spilt = imaging.opened(spilt.astype(np.uint8), 1) > 0   # single pixels of a like colour are not water
    box = None
    if spilt.any():
        ys, xs = np.nonzero(spilt)
        box = (xs.min(), ys.min(), xs.max() + 1, ys.max() + 1)
    return Finding("water.containment", float(spilt.sum() / rim.sum()), limit, "of the rim's outside", box=box,
                   advice="water outside the bowl it belongs in")


def clarity(rgb: np.ndarray, reference: np.ndarray, region: Region = SCENE, least: float = CLARITY_LEAST) -> Finding:
    """How much of the bed's contrast comes through the water, against the reference: the light's change at sizes of
    2 to 16 pixels of 1080 lines."""
    other = imaging.resize(reference, rgb.shape[1], rgb.shape[0])
    mask = imaging.lowest(region.mask(rgb).astype(np.uint8), 4) > 0
    if mask.sum() < LEAST_SEEN:
        return unseen("water.clarity", least, "of the reference's contrast", at_most=False)
    unit = rgb.shape[0] / 1080.0

    def band(picture):
        grey = imaging.log_light(picture, 0.01) @ imaging.LUMA
        part = imaging.gaussian(grey, max(0.8, 2.0 * unit)) - imaging.gaussian(grey, 16.0 * unit)
        return float(part[mask].std())
    theirs = band(other)
    value = band(rgb) / theirs if theirs > 1e-4 else float("nan")
    return Finding("water.clarity", value, least, "of the reference's contrast", at_most=False, advice="murk or blur over the bed")


def blocks(rgb: np.ndarray, region: Region = SCENE, limit: float = BLOCK_LIMIT, pitches=(8, 16, 32)) -> Finding:
    """Steps on a regular grid (a coarse buffer enlarged, a compressed picture): the mean step over a grid's lines
    against the mean step between them, the worst pitch, either way."""
    grey = imaging.log_light(rgb, 0.01) @ imaging.LUMA
    mask = region.mask(rgb)
    if mask.sum() < LEAST_SEEN:
        return unseen("water.blocks", limit, "of the step between lines")
    worst, where = float("nan"), "too little of every grid line in the region"
    for axis, name in ((1, "columns"), (0, "rows")):
        step = np.abs(np.diff(grey, axis=axis))
        both = mask[:, 1:] & mask[:, :-1] if axis == 1 else mask[1:] & mask[:-1]
        capped = np.where(both, np.minimum(step, 0.2), 0.0)     # a real edge counts as an edge, not as a hundred steps
        line = capped.sum(axis=1 - axis) / np.maximum(both.sum(axis=1 - axis), 1)
        used = both.sum(axis=1 - axis) >= 0.2 * both.shape[1 - axis]
        for pitch in pitches:
            phase = (np.arange(len(line)) + 1) % pitch
            means = np.array([line[used & (phase == p)].mean() if (used & (phase == p)).sum() >= 4 else np.nan for p in range(pitch)])
            if np.isnan(means).any():
                continue
            top = int(means.argmax())
            rest = (means.sum() - means[top]) / (pitch - 1)
            ratio = (means[top] + 2e-4) / (rest + 2e-4)
            if not ratio <= worst:      # the first one has no number to be more than
                worst, where = float(ratio), f"{name}, pitch {pitch}, phase {top}"
    return Finding("water.blocks", worst, limit, "of the step between lines", detail=where, advice="a coarse grid shows through")
