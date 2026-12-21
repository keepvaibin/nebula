# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Light: one sun that stays where it is, highlights that surfaces can have, and a picture after tone mapping without
fireflies or bands, skin that is warm and a red cap that is red."""
from __future__ import annotations

import re

import numpy as np

import imaging
from verdict import LEAST_SEEN, SCENE, Finding, Region, unseen

SUN_LIMIT = 0.5             # degrees in the stage's own space
SUN_VIEW_LIMIT = 0.25       # log light, 90th percentile
HOT_LIMIT = 0.015
BAKED_LIMIT = 0.04
UNLIT_LIMIT = 2.0
FOREIGN_LIMIT = 0.10
OVERSHOOT_LIMIT = 0.004
FURNACE_MOST, FURNACE_LEAST = 1.02, 0.95
FIREFLY_LIMIT = 20.0
PULSE_LIMIT = 0.05
BAND_LIMIT = 0.10
WARM_LEAST = 0.95           # of the skin
FAIR_LEAST = 0.15           # the same for fair skin: Rosalina's and Peach's, as the game paints it 0.24
SKIN_LEAST = 0.25           # saturation: the most channel less the least, over the most
CAP_LIMIT = 0.35            # blue over red, as shown
DARK = 0.04                 # a pixel under this shows no hue

SUN_LINE = re.compile(r"\[rt\] the traced sun: .*?\(toward (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) in the world")


def sun_directions(log: str) -> np.ndarray:
    """Each direction to the sun a run's log gives, in order, n x 3."""
    return np.array([[float(v) for v in m] for m in SUN_LINE.findall(log)], np.float64).reshape(-1, 3)


START_LINE = re.compile(r"harness: frame 0 is game frame (\d+)")
CUT_LINE = re.compile(r"^\[rt\] camera cut at game frame (\d+)", re.M)


def suns_of_a_test(log: str) -> tuple:
    """The sun's directions while a test ran, and how many camera steps it made: the last direction told before the test's
    first frame, which still shines there (the title's and other stages' come before it), and every one after."""
    start = START_LINE.search(log)
    if start is None:
        return sun_directions(""), 0
    return np.concatenate([sun_directions(log[:start.start()])[-1:], sun_directions(log[start.start():])]), len(CUT_LINE.findall(log, start.start()))


def sun_fixed(directions: np.ndarray, limit: float = SUN_LIMIT, steps: int = 0) -> Finding:
    """One sun per stage: the widest angle between any two directions of a stage, whatever the camera and the player do. The
    axis +Y is up; azimuth and elevation of the two that differ most are in the detail. `steps`: the camera steps of the log the
    directions are from. The game tells a direction again only once it has turned by 10 degrees or has another source, so
    one direction over a camera step or more is a sun that stood; with no step it says nothing."""
    directions = np.asarray(directions, np.float64).reshape(-1, 3)
    size = np.linalg.norm(directions, axis=1) if len(directions) else np.zeros(0)
    if len(directions) == 1 and steps >= 1 and abs(size[0] - 1.0) < 0.02:
        return Finding("lighting.sun_fixed", 0.0, limit, "degrees", detail=f"told once, with {steps} camera step{'s' * (steps != 1)}: no turn of 10 degrees, the least the game tells")
    if len(directions) < 2 or not np.all(np.abs(size - 1.0) < 0.02):
        return Finding("lighting.sun_fixed", float("nan"), limit, "degrees", detail=f"{len(directions)} directions told over {steps} camera steps, or one that is no direction")
    unit = directions / size[:, None]
    # atan2 keeps its precision where the arc cosine of a near-1 number has none.
    cross = np.linalg.norm(np.cross(unit[:, None], unit[None]), axis=-1)
    apart = np.degrees(np.arctan2(cross, unit @ unit.T))
    i, j = np.unravel_index(int(apart.argmax()), apart.shape)

    def name(d):
        return f"azimuth {np.degrees(np.arctan2(d[0], d[2])):.1f}, elevation {np.degrees(np.arcsin(np.clip(d[1], -1, 1))):.1f}"
    return Finding("lighting.sun_fixed", float(apart[i, j]), limit, "degrees", detail=f"{len(unit)} directions; {name(unit[i])}; {name(unit[j])}",
                   advice="the sun moves with the view or the player, or the stage has more than one")


def _window_sums(values: np.ndarray, size: int) -> np.ndarray:
    total = np.pad(np.cumsum(np.cumsum(values, axis=0), axis=1), ((1, 0), (1, 0)))
    return total[size:, size:] - total[:-size, size:] - total[size:, :-size] + total[:-size, :-size]


def matched(a: np.ndarray, b: np.ndarray, onto: np.ndarray, patch: int = 28, stride: int = 14, search: int = 14, least: float = 0.6) -> np.ndarray:
    """Patches of grey picture `a` found again in `b`, each near where `onto` (3 x 2, from x, y, 1) puts it, by
    normalised correlation, which a change of light does not disturb. n x 4: x, y in a, x, y in b."""
    half, size = patch // 2, 2 * search + 1
    found = []
    for y in range(half, a.shape[0] - half, stride):
        for x in range(half, a.shape[1] - half, stride):
            piece = a[y - half:y + half, x - half:x + half]
            piece = piece - piece.mean()
            energy = float((piece * piece).sum())
            if energy / piece.size < 0.002:
                continue
            u, v = np.rint(np.array([x, y, 1.0]) @ onto).astype(int)
            left, top = u - half - search, v - half - search
            if left < 0 or top < 0 or u + half + search > b.shape[1] or v + half + search > b.shape[0]:
                continue
            window = b[top:v + half + search, left:u + half + search]
            product = np.fft.irfft2(np.fft.rfft2(window) * np.conj(np.fft.rfft2(piece, window.shape)), window.shape)[:size, :size]
            sums = _window_sums(window, patch)
            spread = np.maximum(_window_sums(window * window, patch) - sums * sums / piece.size, 1e-6)
            score = product / np.sqrt(energy * spread)
            j, i = divmod(int(score.argmax()), score.shape[1])
            if score[j, i] >= least and 0 < i < 2 * search and 0 < j < 2 * search:
                found.append((x, y, left + i + half, top + j + half))
    return np.array(found, np.float64).reshape(-1, 4)


def sun_between_views(a: np.ndarray, b: np.ndarray, ties=None, limit: float = SUN_VIEW_LIMIT, divide: int = 4) -> Finding:
    """Two views of one place: under a sun that stays, the same stone has the same light in both (but for one exposure).
    Patches of one are found in the other, and the light about each is compared: the 90th percentile of what differs
    from the exposure. `ties` are points that name the same place in both (x, y in a; x, y in b; pixels, three or more);
    without them the views must be nearly one."""
    small_a = imaging.resize(a, a.shape[1] // divide, a.shape[0] // divide)
    small_b = imaging.resize(b, b.shape[1] // divide, b.shape[0] // divide)
    grey_a, grey_b = (imaging.log_light(p, 0.01) @ imaging.LUMA for p in (small_a, small_b))
    if ties is None:
        onto = np.array([[1.0, 0.0], [0.0, 1.0], [0.0, 0.0]])
    else:
        points = np.asarray(ties, np.float64) / divide
        onto = np.linalg.lstsq(np.c_[points[:, :2], np.ones(len(points))], points[:, 2:], rcond=None)[0]
    pairs = matched(grey_a, grey_b, onto)
    if len(pairs) < 24:
        return Finding("lighting.sun_views", float("nan"), limit, "log light", detail=f"only {len(pairs)} places found in both views")
    wide_a, wide_b = imaging.box(grey_a, 10), imaging.box(grey_b, 10)
    change = imaging.sample(wide_b, pairs[:, 2], pairs[:, 3]) - imaging.sample(wide_a, pairs[:, 0], pairs[:, 1])
    change = np.abs(change - np.median(change))
    worst = pairs[int(change.argmax())] * divide
    return Finding("lighting.sun_views", float(np.percentile(change, 90)), limit, "log light",
                   box=(worst[0] - 56, worst[1] - 56, worst[0] + 56, worst[1] + 56), detail=f"{len(pairs)} places in both views",
                   advice="the light on the same stones differs between two views: the sun moved")


def hot_spots(rgb: np.ndarray, region: Region = SCENE, limit: float = HOT_LIMIT, white: float = 0.88) -> Finding:
    """A lobe of light burnt to white on a surface: a white patch that fades out softly into something at least a
    quarter of a log step darker. White things end in an edge; a highlight does not."""
    small, scale = imaging.fit(rgb, 1600)
    mask = region.mask(small)
    if mask.sum() < LEAST_SEEN:
        return unseen("lighting.hot_spots", limit, "of the surface")
    labels, count = imaging.label((small.min(axis=-1) > white) & mask)
    if count == 0:
        return Finding("lighting.hot_spots", 0.0, limit, "of the surface")
    area, boxes = imaging.region_boxes(labels, count)
    grey = imaging.log_light(small) @ imaging.LUMA
    wide = np.pad(imaging.gaussian(grey, 0.7), 1, mode="edge")
    slope = np.hypot((wide[1:-1, 2:] - wide[1:-1, :-2]) / 2, (wide[2:, 1:-1] - wide[:-2, 1:-1]) / 2)
    total, worst, where = 0, 0, None
    for k in np.nonzero(area >= 30)[0]:
        x0, y0, x1, y1 = boxes[k]
        window = (slice(max(0, y0 - 30), y1 + 30), slice(max(0, x0 - 30), x1 + 30))
        spot = labels[window] == k + 1
        border = imaging.highest(spot, 2) & ~imaging.lowest(spot, 1)
        ring = imaging.highest(spot, 20) & ~imaging.highest(spot, 12)
        if not ring.any() or np.median(slope[window][border]) >= 0.12:
            continue
        if np.median(grey[window][spot]) - np.median(grey[window][ring]) <= 0.25:
            continue
        total += int(area[k])
        if area[k] > worst:
            worst, where = int(area[k]), tuple(v * scale for v in (x0, y0, x1, y1))
    return Finding("lighting.hot_spots", total / max(int(mask.sum()), 1), limit, "of the surface", box=where,
                   advice="a sun's highlight burnt to white on metal or on a painted highlight")


def baked_highlight(rgb: np.ndarray, region: Region, limit: float = BAKED_LIMIT, white: float = 0.75) -> Finding:
    """White that was painted or looked up, not lit: near-white with a hard edge, as a share of the body it lies on
    (`region`, the body alone)."""
    mask = region.mask(rgb)
    if mask.sum() < LEAST_SEEN:
        return unseen("lighting.baked_highlight", limit, "of the body")
    labels, count = imaging.label((rgb.min(axis=-1) > white) & mask)
    if count == 0:
        return Finding("lighting.baked_highlight", 0.0, limit, "of the body")
    area, boxes = imaging.region_boxes(labels, count)
    where = boxes[int(area.argmax())]
    return Finding("lighting.baked_highlight", float(area[area >= 12].sum() / max(int(mask.sum()), 1)), limit, "of the body", box=tuple(where),
                   advice="the art's painted highlight shown as it is")


def unlit(rgb: np.ndarray, thing: Region, around: Region, limit: float = UNLIT_LIMIT) -> Finding:
    """Art that takes no light: the light of `thing` (its brightest tenth) over that of what stands `around` it in the
    same light (its brightest tenth too)."""
    light = imaging.luminance(rgb)
    own, other = light[thing.mask(rgb)], light[around.mask(rgb)]
    value = float(np.percentile(own, 90) / max(np.percentile(other, 90), 1e-4)) if len(own) and len(other) else float("nan")
    height, width = rgb.shape[:2]
    box = (thing.box[0] * width, thing.box[1] * height, thing.box[2] * width, thing.box[3] * height)
    return Finding("lighting.unlit", value, limit, "times its surroundings", box=box, advice="it glows: its art is shown at full light in the shade")


def _coloured(rgb: np.ndarray, region: Region) -> np.ndarray:
    """The pixels of `region` light enough to have a hue, n x 3; none where that is not half of them: a thing in the
    dark says nothing of its colour."""
    inside = rgb[region.mask(rgb)]
    light = inside[inside.max(axis=-1) > DARK] if len(inside) else inside
    return light if len(light) >= max(LEAST_SEEN, 0.5 * len(inside)) else light[:0]


def _shares(rgb: np.ndarray, region: Region) -> tuple:
    height, width = rgb.shape[:2]
    return region.box[0] * width, region.box[1] * height, region.box[2] * width, region.box[3] * height


def skin(rgb: np.ndarray, region: Region, warm: float = WARM_LEAST, saturated: float = SKIN_LEAST) -> list:
    """Living skin, whatever light is on it: `region` is the skin alone (a cheek, a nose, an ear). Its red over its
    green over its blue on nearly all of it, and a colour: the middle pixel's saturation. A face under a blue sky is
    dim and warm; one gone grey, pale or violet is the fault."""
    seen = _coloured(rgb, region)
    if not len(seen):
        return [unseen("lighting.skin_warm", warm, "of the skin", at_most=False), unseen("lighting.skin_saturation", saturated, "of its light", at_most=False)]
    step = 1.0 / 255.0
    order = (seen[:, 0] >= seen[:, 1] + step) & (seen[:, 1] >= seen[:, 2] + step)
    middle = np.median(seen, axis=0)
    shown = "the middle " + " ".join(f"{v * 255:.0f}" for v in middle)
    box = _shares(rgb, region)
    return [Finding("lighting.skin_warm", float(order.mean()), warm, "of the skin", False, box, shown, "skin with more blue than green, or no redder than green: grey, pale or violet"),
            Finding("lighting.skin_saturation", float((middle.max() - middle.min()) / middle.max()), saturated, "of its light", False, box, shown, "skin with hardly a colour: it has gone grey")]


def red_cap(rgb: np.ndarray, region: Region, limit: float = CAP_LIMIT) -> Finding:
    """Mario's cap: `region` is its red cloth alone, without the badge. The middle pixel's blue over its red, as shown:
    red cloth gives blue light back as nothing, so a cap that is pink or magenta has light on it that never came off it."""
    seen = _coloured(rgb, region)
    if not len(seen):
        return unseen("lighting.cap_red", limit, "blue over red")
    middle = np.median(seen, axis=0)
    return Finding("lighting.cap_red", float(middle[2] / max(middle[0], 1e-3)), limit, "blue over red", box=_shares(rgb, region),
                   detail="the middle " + " ".join(f"{v * 255:.0f}" for v in middle), advice="the cap is pink: the sky's or the sheen's light lies over its red")


def foreign(rgb: np.ndarray, region: Region, around: Region = SCENE, limit: float = FOREIGN_LIMIT, apart: float = 0.12) -> Finding:
    """Colours in a thin film or a mirror that nothing in the scene has: the share of `region` whose chromaticity is
    farther than `apart` from all that takes up a thousandth or more of `around`."""
    light = imaging.linear(rgb)
    chroma = light / np.maximum(light.sum(axis=-1, keepdims=True), 1e-3)
    inside = region.mask(rgb)
    ring = around.mask(rgb) & ~imaging.highest(inside, max(2, rgb.shape[0] // 100))
    bins = 40
    cell = np.clip((chroma[..., [0, 2]] * bins).astype(np.int64), 0, bins - 1)
    seen = np.bincount(cell[ring][:, 0] * bins + cell[ring][:, 1], minlength=bins * bins) >= max(1, 0.001 * ring.sum())
    centres = np.stack(np.unravel_index(np.nonzero(seen)[0], (bins, bins)), axis=1) / bins + 0.5 / bins
    if len(centres) == 0 or not inside.any():
        return Finding("lighting.foreign", float("nan"), limit, "of the region", detail="nothing around to compare with")
    values = chroma[inside][:, [0, 2]]
    away = np.full(len(values), np.inf)
    for c in centres:
        away = np.minimum(away, np.hypot(values[:, 0] - c[0], values[:, 1] - c[1]))
    bright = imaging.luminance(rgb)[inside] > 0.01      # black has no colour
    ys, xs = np.nonzero(inside)
    return Finding("lighting.foreign", float(((away > apart) & bright).mean()), limit, "of the region", box=(xs.min(), ys.min(), xs.max() + 1, ys.max() + 1),
                   advice="a mirror or lens of something that is not there, where a thin film should let the scene through")


def overshoot(rgb: np.ndarray, reference: np.ndarray, region: Region = SCENE, limit: float = OVERSHOOT_LIMIT) -> Finding:
    """Highlights the reference does not have: the share of the surface more than half as bright again as the reference
    (over a 5 x 5 window, and by more than 0.1 of white)."""
    own = imaging.box(imaging.luminance(rgb), 2)
    other = imaging.box(imaging.luminance(imaging.resize(reference, rgb.shape[1], rgb.shape[0])), 2)
    mask = region.mask(rgb)
    if mask.sum() < LEAST_SEEN:
        return unseen("lighting.overshoot", limit, "of the surface")
    over = mask & (own > other * 1.5 + 0.1)
    box = None
    if over.any():
        labels, count = imaging.label(over)
        area, boxes = imaging.region_boxes(labels, count)
        box = tuple(boxes[int(area.argmax())])
    return Finding("lighting.overshoot", float(over.sum() / max(int(mask.sum()), 1)), limit, "of the surface", box=box,
                   advice="a specular lobe on top of a highlight the art already has")


def white_furnace(returned: np.ndarray, most: float = FURNACE_MOST, least: float = FURNACE_LEAST) -> list:
    """Surfaces that absorb nothing, lit by the same light from everywhere: what each sends back, as a share of what it
    gets. More than all is light from nowhere; much less is light lost between the lobes."""
    returned = np.asarray(returned, np.float64).ravel()
    if returned.size == 0 or not np.isfinite(returned).all():
        return [Finding("lighting.furnace_most", float("nan"), most, "of the light"), Finding("lighting.furnace_least", float("nan"), least, "of the light", at_most=False)]
    return [Finding("lighting.furnace_most", float(returned.max()), most, "of the light", advice="the surface gives back more light than it gets"),
            Finding("lighting.furnace_least", float(returned.min()), least, "of the light", at_most=False, advice="light is lost between the lobes")]


def fireflies(frames: list, region: Region = SCENE, limit: float = FIREFLY_LIMIT) -> Finding:
    """Single pixels that flash for one frame: at least four times the light of the same place just before and just
    after, and of the middle of its eight neighbours. Per million pixels and frame."""
    if len(frames) < 3:
        raise ValueError("fireflies need three frames or more")
    light = [imaging.luminance(f) + 0.01 for f in frames]
    mask = region.mask(frames[0])
    if mask.sum() < LEAST_SEEN:
        return unseen("lighting.fireflies", limit, "per million pixels")
    count, where = 0, None
    for i in range(1, len(light) - 1):
        flash = mask & (light[i] > 4.0 * np.maximum(light[i - 1], light[i + 1])) & (light[i] > 4.0 * imaging.median3(light[i]))
        n = int(flash.sum())
        if n and where is None:
            ys, xs = np.nonzero(flash)
            where = (xs[0] - 4, ys[0] - 4, xs[0] + 5, ys[0] + 5)
        count += n
    return Finding("lighting.fireflies", 1e6 * count / max(int(mask.sum()) * (len(light) - 2), 1), limit, "per million pixels", box=where,
                   detail=f"{count} in {len(light) - 2} frames", advice="single samples much too bright reach the picture")


def bloom_pulse(frames: list, region: Region = SCENE, limit: float = PULSE_LIMIT) -> Finding:
    """Bloom that flickers: with the camera still, how much the wide glow of the bright parts goes up and down from
    frame to frame, of its size, at the 95th percentile of where it glows. A lamp that comes on steadily is no flicker
    (the second difference leaves it out), and one small blinking light is not the glow. The average that weighs a
    sample by 1 / (1 + its light) (Karis) keeps the glow steady."""
    if len(frames) < 3:
        raise ValueError("bloom needs three frames or more")
    mask = region.mask(frames[0])
    if mask.sum() < LEAST_SEEN:
        return unseen("lighting.bloom_pulse", limit, "of the glow")
    radius = max(4, frames[0].shape[0] // 40)
    glow = np.stack([imaging.box(np.maximum(imaging.luminance(f) - 0.5, 0.0) * mask, radius) for f in frames])
    mean = glow.mean(axis=0)
    bright = mean > max(0.02, 0.25 * float(mean.max()))
    if not bright.any():
        return Finding("lighting.bloom_pulse", 0.0, limit, "of the glow", detail="nothing glows")
    jitter = np.sqrt((((glow[:-2] - 2.0 * glow[1:-1] + glow[2:]) / 4.0) ** 2).mean(axis=0)) / np.maximum(mean, 1e-6) * bright
    y, x = np.unravel_index(int(jitter.argmax()), jitter.shape)
    return Finding("lighting.bloom_pulse", float(np.percentile(jitter[bright], 95)), limit, "of the glow",
                   box=(x - radius, y - radius, x + radius + 1, y + radius + 1), detail=f"{jitter[y, x]:.3f} at the worst place",
                   advice="the glow follows single bright samples")


def banding(rgb: np.ndarray, region: Region = SCENE, limit: float = BAND_LIMIT, span: int = 24, most: float = 0.5) -> Finding:
    """Bands in a dark sky: of the pixels on a slow slope (the light changes by 1 to 6 of 255 steps over `span` pixels
    to either side, and is under `most`), the share with a 7 x 7 window of one single value. Noise under the last bit
    breaks every such window up; bands are nothing else."""
    levels = imaging.to_bytes(rgb)
    mask = region.mask(rgb)
    if mask.sum() < LEAST_SEEN:
        return unseen("lighting.banding", limit, "of the slopes")
    slope_total = flat_total = 0
    where, worst = None, 0.0
    for channel in range(3):
        value = levels[..., channel]
        smooth = imaging.box(value, 4)
        wide = np.pad(smooth, span, mode="edge")
        change = np.maximum(np.abs(wide[span:-span, 2 * span:] - wide[span:-span, :-2 * span]), np.abs(wide[2 * span:, span:-span] - wide[:-2 * span, span:-span]))
        # A slope and not an edge or a texture: no step larger than two values near by.
        calm = (imaging.highest(value, 4) - imaging.lowest(value, 4)) <= 2
        slope = mask & calm & (change >= 1.0) & (change <= 12.0) & (smooth < most * 255.0) & (smooth > 2.0)
        flat = slope & (imaging.highest(value, 3) == imaging.lowest(value, 3))
        slope_total += int(slope.sum())
        flat_total += int(flat.sum())
        if slope.any() and flat.sum() > worst:
            worst = float(flat.sum())
            ys, xs = np.nonzero(flat)
            where = (xs.min(), ys.min(), xs.max() + 1, ys.max() + 1)
    if slope_total < 500:
        return Finding("lighting.banding", 0.0, limit, "of the slopes", detail="no slow dark slope in the picture")
    return Finding("lighting.banding", flat_total / slope_total, limit, "of the slopes", box=where, detail=f"{slope_total} px of slow slope",
                   advice="steps of one value where the sky should fade")
