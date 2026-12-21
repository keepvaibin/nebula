# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""What the overhaul added and no older scene shows: the settings menu's rows and letters, light past white and black
bars, and the effects that the tracer tells of in its own log (a black hole's lens, strand fur, bubbles, lamp beams).

The effects are read from the run's log (--diagnostics rt-items) where the game counts them itself, and from the picture where
the thing's place is known from the stage's own placement. A line that is not in the log is no pass."""
from __future__ import annotations

import math
import re

import numpy as np

import imaging
from verdict import WHOLE, Finding, Region, unseen

# ---- the settings menu ------------------------------------------------------------------------------------------------
# Its units: the screen is 456 high. NebulaSettingsLayout.hpp has the same numbers, and test_gpu_verify.py holds them to it.
SCREEN = 456.0
MARGIN, PAD_X, PANEL_MOST = 12.0, 22.0, 900.0
LIST_TOP, LIST_FOOT = 60.0, 365.0       # where the rows begin and end, from the screen's top
ROWS_LEAST = 8.0                        # rows of cRowLeast 35 in the list: eight at 16:9 since 5046566fc2 (nine of 31.5 before)
PITCH_MOST = 0.04
EDGE_LEAST = 0.45
APART_LEAST = 0.02
WHITE_SHARE, UI_WHITE_SHARE = 0.0002, 0.0005
HOLE_OFF, HOLE_LIGHT, HOLE_BEND = 0.5, 0.02, 0.2
FILM_HUES = 6.0
RECORDS_LEAST = 1000.0
ONE = 1.0       # of an effect that is there at all


def _panel(rgb: np.ndarray) -> tuple:
    """The menu's unit in pixels, and the left and right end of its rows."""
    height, width = rgb.shape[:2]
    unit = height / SCREEN
    half = min(width / unit - 2.0 * MARGIN, PANEL_MOST) * 0.5 - PAD_X
    return unit, width * 0.5 - half * unit, width * 0.5 + half * unit


def _runs(flag: np.ndarray) -> list:
    """(begin, end) of each run of true values; the end is outside."""
    steps = np.diff(np.concatenate([[0], flag.astype(np.int8), [0]]))
    return list(zip(np.nonzero(steps == 1)[0], np.nonzero(steps == -1)[0]))


def menu_rows(rgb: np.ndarray) -> list:
    """How many rows the list shows, and how evenly they stand. A row is a lighter box across the list, a heading a thin
    darker line; both are told from the panel beside them, so the panel's own shading does not count."""
    unit, left, right = _panel(rgb)
    red = rgb[..., 0]
    inside = red[:, int(left + 12 * unit):int(right - 12 * unit)]
    beside = red[:, int(left - 11 * unit):int(left - 3 * unit)]
    over = np.median(inside, axis=1) - np.median(beside, axis=1)
    top, foot = int((LIST_TOP - 4.0) * unit), int((LIST_FOOT + 4.0) * unit)
    over = over[top:foot]
    boxes = [(a, b) for a, b in _runs(over > 0.035) if b - a >= 10.0 * unit]
    lines = [(a, b) for a, b in _runs(over < -0.03) if b - a <= 5.0 * unit]
    middles = np.array([(a + b) * 0.5 for a, b in boxes])
    gaps = np.diff(middles)
    place = (int(left), top + int(boxes[0][0]) if boxes else top, int(right), top + int(boxes[-1][1]) if boxes else foot)
    advice = "the list shows fewer rows than its design, or rows of unequal height"
    if len(middles) < 2:
        return [Finding("interface.rows", float(len(boxes) + len(lines)), ROWS_LEAST, "rows", False, place, "no two rows to measure by", advice),
                Finding("interface.row_pitch", float("nan"), PITCH_MOST, "of a row", True, place, "no two rows to measure by", advice)]
    pitch = float(gaps.min())
    every = np.sort(np.concatenate([middles, [(a + b) * 0.5 for a, b in lines]]))
    count = round(float(every[-1] - every[0]) / pitch) + 1
    steps = gaps / pitch
    uneven = float(np.abs(steps - np.maximum(np.rint(steps), 1.0)).max())
    detail = f"{len(boxes)} boxes and {len(lines)} headings, {pitch / unit:.1f} units a row"
    return [Finding("interface.rows", float(count), ROWS_LEAST, "rows", False, place, detail, advice),
            Finding("interface.row_pitch", uneven, PITCH_MOST, "of a row", True, place, detail, advice)]


def text_edge(rgb: np.ndarray) -> Finding:
    """How much of its whole contrast a letter's edge makes in one pixel, in the rows' names: the half of the edges is at
    least so steep. Letters drawn from their shapes do it in a pixel or two; a small picture of them, stretched, does not."""
    unit, left, _ = _panel(rgb)
    x0, y0 = int(left + 14 * unit), int(LIST_TOP * unit)
    part = rgb[y0:int(LIST_FOOT * unit), x0:int(left + 200 * unit)].mean(axis=-1).astype(np.float64)
    reach = max(2, round(1.3 * unit))
    contrast = imaging.highest(part, reach) - imaging.lowest(part, reach)
    step = np.zeros_like(part)
    step[:, 1:] = np.abs(np.diff(part, axis=1))
    step[1:] = np.maximum(step[1:], np.abs(np.diff(part, axis=0)))
    letters = contrast > 0.35
    if letters.sum() < 200:
        return unseen("interface.text_edge", EDGE_LEAST, "of the contrast", False)
    share = imaging.highest(step, reach)[letters] / contrast[letters]
    ys, xs = np.nonzero(letters)
    box = (x0 + int(xs.min()), y0 + int(ys.min()), x0 + int(xs.max()) + 1, y0 + int(ys.max()) + 1)
    return Finding("interface.text_edge", float(np.median(share)), EDGE_LEAST, "of the contrast", False, box, advice="the menu's letters are soft at this size")


def pages_apart(one: np.ndarray, other: np.ndarray) -> Finding:
    """Two pages of the menu are two pages: a page the program does not know opens the first one in its place."""
    unit, left, right = _panel(one)
    cut = np.s_[int(LIST_TOP * unit):int(LIST_FOOT * unit), int(left):int(right)]
    away = np.abs(one[cut] - other[cut]).max(axis=-1) > 0.1
    return Finding("interface.pages_apart", float(away.mean()), APART_LEAST, "of the list", False, advice="the page asked for did not open: the menu shows another")


# ---- high dynamic range and the bars ----------------------------------------------------------------------------------

def _past_white(rgb: np.ndarray) -> np.ndarray:
    """Where a capture of --diagnostics hdr-highlights marks light past white: yellow, orange, red or magenta, flat. The
    rest of such a capture is grey; a picture that is not one cannot be judged."""
    near = lambda colour: (np.abs(rgb - np.array(colour, np.float32)) < 0.012).all(axis=-1)  # noqa: E731
    marked = near((1, 1, 0)) | near((1, 0.5, 0)) | near((1, 0, 0)) | near((1, 0, 1))
    grey = rgb.max(axis=-1) - rgb.min(axis=-1) < 0.02
    if float((marked | grey).mean()) < 0.98:
        raise ValueError("the capture is not the view of the light past white")
    return marked


def past_white(rgb: np.ndarray) -> Finding:
    """Light past the paper white reaches the last write: lava, lamps and the sun are brighter than a white page."""
    return Finding("display.past_white", float(_past_white(rgb).mean()), WHITE_SHARE, "of the picture", False, advice="nothing is brighter than paper white: the picture is cut off at white")


def interface_white(rgb: np.ndarray) -> Finding:
    """The menu is drawn at the paper white and no brighter, whatever the scene behind it does."""
    marked = _past_white(rgb)
    unit, left, right = _panel(rgb)
    cut = np.s_[int(LIST_TOP * unit):int(LIST_FOOT * unit), int(left):int(right)]
    if float(np.median(rgb[cut])) < 0.3:     # the panel is light: at half its light, as this view draws it, above a third
        return unseen("display.interface_white", UI_WHITE_SHARE, "of the menu")
    return Finding("display.interface_white", float(marked[cut].mean()), UI_WHITE_SHARE, "of the menu", advice="the interface glows: it is drawn in the scene's light, not over it")


HDR_ON = re.compile(r"\[hdr\] on peak (\d+) nits paper (\d+)")
HDR_SAYS = re.compile(r"\[hdr\] (.*)")
HDR_FINE = ("on peak ", "scene float", "scene 10-bit", "off")


def hdr_log(log: str) -> Finding:
    """What a run's log says against its HDR10 output: each failure, no output at all, a peak no higher than the paper
    white, a scene that keeps no light past white."""
    told = HDR_ON.findall(log)
    against = [line.strip() for line in HDR_SAYS.findall(log) if not line.startswith(HDR_FINE)]
    if not told:
        against.append("HDR10 never went on (is the display in HDR?)")
    elif int(told[-1][0]) <= int(told[-1][1]):
        against.append(f"peak {told[-1][0]} nits over a paper white of {told[-1][1]}")
    if "[hdr] scene float" not in log:
        against.append("the scene is not kept as float")
    return Finding("display.hdr", float(len(against)), 0.0, "faults", detail="; ".join(against) or f"peak {told[-1][0]} nits, paper {told[-1][1]}",
                   advice="the picture is not the HDR10 one the settings ask for")


def content_box(width: int, height: int) -> tuple:
    """The picture inside a window too wide or too narrow for it, as content_viewport.h fits it: left, top, right, bottom."""
    aspect = min(max(width / height, 9.0 / 21.0), 96.0 / 9.0)
    if width / height > aspect:
        wide = math.floor(height * aspect + 0.5)
        left = (width - wide) // 2
        return left, 0, left + wide, height
    high = math.floor(width / aspect + 0.5)
    top = (height - high) // 2
    return 0, top, width, top + high


def bars(rgb: np.ndarray) -> Finding:
    """The bars round the picture are off, every pixel of them: 0 in each channel, also with a raised black level."""
    height, width = rgb.shape[:2]
    left, top, right, bottom = content_box(width, height)
    outside = np.ones((height, width), bool)
    outside[top:bottom, left:right] = False
    if not outside.any():
        raise ValueError(f"a picture of {width} x {height} has no bars")
    if float(np.percentile(rgb[top:bottom, left:right], 90)) < 0.02:
        return unseen("display.bars", 0.0, "levels")
    level = np.rint(rgb.max(axis=-1) * 255.0) * outside
    y, x = np.unravel_index(int(level.argmax()), level.shape)
    return Finding("display.bars", float(level.max()), 0.0, "levels", box=(int(x), int(y), int(x) + 1, int(y) + 1), advice="the bars beside the picture glow on an OLED")


# ---- the effects the tracer tells of ----------------------------------------------------------------------------------

LENS = re.compile(r"(\d+) black hole lenses of \d+ cores drawn \(bound bits \d+; the nearest at (-?[\d.]+) (-?[\d.]+) (-?[\d.]+) in the eye's space, "
                  r"radius ([\d.]+); (\d+) pixels")
FUR = re.compile(r"(\d+) shapes drawn with fur, (\d+) items lit as strands")
BUBBLES = re.compile(r"bubbles: (\d+) traced as spheres in \d+ draws, (\d+) left as the game's sprites")
BEAMS = re.compile(r"(\d+) lamp beams \(of (\d+) volumes and cones")
RECORDS = re.compile(r"\[rt\] the pak's surfaces: (\d+) records")
CLASSIC = re.compile(r"native-draws\(vis-only/classic-opaque\)=(\d+)/(\d+)")


def _last(pattern, log: str, what: str):
    found = pattern.findall(log)
    if not found:
        raise ValueError(f"the log does not tell of {what}")
    return found[-1]


def surfaces(log: str) -> Finding:
    """The surfaces' section of the game's data was read: without it every draw falls back to the game's own words, with no
    baked relief, sky or light, and the game says so in one line and plays on."""
    found = RECORDS.findall(log)
    return Finding("effects.surfaces", float(found[-1]) if found else 0.0, RECORDS_LEAST, "records", False, detail="" if found else "the log tells of none",
                   advice="the game's data has no surfaces: they were lost when it was cooked")


def hole_place(log: str, side: float, depth: float) -> Finding:
    """The nearest black hole's lens stands where the stage puts the hole: `side` off the view's middle and `depth` ahead, in
    the world's units. In radii of the hole."""
    _, x, y, z, radius, _ = _last(LENS, log, "a black hole")
    radius = float(radius)
    away = math.hypot(math.hypot(float(x), float(y)) - side, abs(float(z)) - depth)
    return Finding("effects.hole_place", away / radius if radius > 0.0 else float("nan"), HOLE_OFF, "radii", detail=f"radius {radius:.0f}",
                   advice="the lens is not where the black hole is")


def _hole(log: str, depth: float, fov: float, height: int) -> float:
    """The hole's radius in the picture's pixels."""
    radius = float(_last(LENS, log, "a black hole")[4])
    return radius / depth / math.tan(math.radians(fov) * 0.5) * height * 0.5


def hole_bends(log: str, depth: float, fov: float, height: int) -> Finding:
    """The light about the hole is bent: the pixels the tracer counts, of those within three radii, where the bend ends. It
    counts at the size it traces at, less than the picture's."""
    size = _hole(log, depth, fov, height)
    whole = math.pi * (3.0 * size) ** 2
    return Finding("effects.hole_bends", float(_last(LENS, log, "a black hole")[5]) / whole if whole > 0.0 else 0.0, HOLE_BEND, "of its lens", False,
                   advice="the light passes the black hole straight")


def hole_dark(rgb: np.ndarray, log: str, place: tuple, depth: float, fov: float) -> Finding:
    """No light comes back from inside the horizon, and there is light round it. `place`: the hole in shares of the picture."""
    height, width = rgb.shape[:2]
    size = _hole(log, depth, fov, height)
    y, x = np.mgrid[0:height, 0:width]
    away = np.hypot(x + 0.5 - place[0] * width, y + 0.5 - place[1] * height)
    light = imaging.luminance(rgb)
    core, ring = light[away < 0.8 * size], light[(away > 1.2 * size) & (away < 3.0 * size)]
    if core.size < 64 or ring.size < 64 or float(np.percentile(ring, 99)) < 0.02:
        return unseen("effects.hole_dark", HOLE_LIGHT, "of white")
    box = tuple(int(v) for v in (place[0] * width - size, place[1] * height - size, place[0] * width + size, place[1] * height + size))
    return Finding("effects.hole_dark", float(core.mean()), HOLE_LIGHT, "of white", box=box, advice="light shows inside the black hole's horizon")


def fur(log: str) -> Finding:
    """Furred bodies are lit as strands by the tracer, not as a smooth skin."""
    shapes, strands = _last(FUR, log, "fur")
    return Finding("effects.fur", float(min(int(shapes), int(strands))), ONE, "bodies", False, detail=f"{shapes} shapes, {strands} lit as strands",
                   advice="fur is lit as a smooth skin")


def spheres(log: str) -> Finding:
    """Every bubble under water is traced as a sphere of air; none is left as the game's flat picture of one."""
    traced, left = (int(v) for v in _last(BUBBLES, log, "bubbles"))
    share = left / (traced + left) if traced + left else float("nan")
    return Finding("effects.spheres", share, 0.0, "left flat", detail=f"{traced} traced, {left} left", advice="bubbles are flat pictures")


def beams(log: str) -> Finding:
    """The lamps' beams are lights of their own."""
    lit, seen = _last(BEAMS, log, "lamps")
    return Finding("effects.beams", float(lit), ONE, "beams", False, detail=f"of {seen} volumes and cones", advice="the lamp's beam is the game's bright cone and lights nothing")


def film(rgb: np.ndarray, region: Region = WHOLE) -> Finding:
    """The colours a thin film of water sends back go round the whole circle of hues; glass, or a film of one colour, does
    not. Counted in twelfths of the circle, each with at least a five-hundredth of the region."""
    mask = region.mask(rgb)
    if mask.sum() < 64:
        return unseen("effects.film", FILM_HUES, "of 12 hues", False)
    seen = rgb[mask]
    coloured = (imaging.saturation(seen[None])[0] > 0.12) & (seen.max(axis=-1) > 0.08)
    shares = np.bincount((imaging.hue(seen[None])[0][coloured] / 30.0).astype(int) % 12, minlength=12) / seen.shape[0]
    return Finding("effects.film", float((shares >= 0.002).sum()), FILM_HUES, "of 12 hues", False, advice="the bubble's film has no colours of its own")


def classic_draws(log: str) -> Finding:
    """Outside the Original look no solid surface is drawn by the console's own shading. The game counts both kinds anew every
    two seconds, and only while it shows the overhaul's picture: one console draw at any time is a fault, and a last line that
    counts nothing at all says that the game had gone back to its own colours."""
    seen = int(_last(CLASSIC, log, "native-draws, so nothing shows whether the console's shading still draws")[0])
    if not seen:
        raise ValueError("the last native-draws count no solid surface: the picture is the game's own")
    count = max(int(classic) for _, classic in CLASSIC.findall(log))
    return Finding("effects.classic_draws", float(count), 0.0, "draws", advice="the console's shading still draws solid surfaces in this look")
