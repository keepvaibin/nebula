# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Pictures as numbers, for the judges (README.md): loading, light, filters, connected regions, straight edges.

NumPy and Pillow alone, no randomness and no threads: the same picture gives the same numbers on every run.
"""
from __future__ import annotations

from dataclasses import dataclass

import numpy as np
from PIL import Image

LUMA = np.array([0.2126, 0.7152, 0.0722], np.float32)  # Rec. 709, of linear light


def load(path) -> np.ndarray:
    """A picture as float32 sRGB, 0 to 1, height x width x 3."""
    with Image.open(path) as image:
        return np.asarray(image.convert("RGB"), np.float32) / 255.0


def save(path, rgb: np.ndarray) -> None:
    Image.fromarray(to_bytes(rgb)).save(path)


def to_bytes(rgb: np.ndarray) -> np.ndarray:
    return np.clip(np.rint(np.asarray(rgb) * 255.0), 0, 255).astype(np.uint8)


def linear(rgb: np.ndarray) -> np.ndarray:
    """sRGB to linear light (IEC 61966-2-1)."""
    rgb = np.asarray(rgb, np.float32)
    return np.where(rgb <= 0.04045, rgb / 12.92, ((np.maximum(rgb, 0.0) + 0.055) / 1.055) ** 2.4).astype(np.float32)


def encode(light: np.ndarray) -> np.ndarray:
    """Linear light to sRGB."""
    light = np.clip(light, 0.0, 1.0)
    return np.where(light <= 0.0031308, light * 12.92, 1.055 * light ** (1 / 2.4) - 0.055).astype(np.float32)


def luminance(rgb: np.ndarray) -> np.ndarray:
    return linear(rgb) @ LUMA


def log_light(rgb: np.ndarray, floor: float = 0.004) -> np.ndarray:
    """Each channel's natural logarithm of linear light over a floor (one 8-bit step near black is not a contrast):
    a light of twice the strength is the same distance everywhere."""
    return np.log(linear(rgb) + floor)


def saturation(rgb: np.ndarray) -> np.ndarray:
    top = rgb.max(axis=-1)
    return np.where(top > 1e-4, (top - rgb.min(axis=-1)) / np.maximum(top, 1e-4), 0.0)


def hue(rgb: np.ndarray) -> np.ndarray:
    """Hue in degrees, 0 to 360 (red 0, green 120, blue 240); 0 for grey."""
    r, g, b = rgb[..., 0], rgb[..., 1], rgb[..., 2]
    top, low = rgb.max(axis=-1), rgb.min(axis=-1)
    span = np.maximum(top - low, 1e-6)
    h = np.where(top == r, (g - b) / span % 6.0, np.where(top == g, (b - r) / span + 2.0, (r - g) / span + 4.0))
    return np.where(top - low < 1e-4, 0.0, h * 60.0)


def resize(rgb: np.ndarray, width: int, height: int) -> np.ndarray:
    """Area-averaged when smaller, linear when larger; of a picture or of one channel."""
    if (height, width) == rgb.shape[:2]:
        return rgb
    how = Image.Resampling.BOX if width <= rgb.shape[1] and height <= rgb.shape[0] else Image.Resampling.BILINEAR
    planes = rgb[..., None] if rgb.ndim == 2 else rgb
    out = np.stack([np.asarray(Image.fromarray(np.ascontiguousarray(planes[..., c]).astype(np.float32), "F")
                               .resize((width, height), how)) for c in range(planes.shape[-1])], axis=-1)
    return out[..., 0] if rgb.ndim == 2 else out


def fit(rgb: np.ndarray, longest: int) -> tuple[np.ndarray, float]:
    """The picture no longer than `longest` on its long side, and what one of its pixels is in the original's."""
    height, width = rgb.shape[:2]
    scale = max(height, width) / longest
    if scale <= 1.0:
        return rgb, 1.0
    return resize(rgb, max(1, round(width / scale)), max(1, round(height / scale))), scale


def _part(values: np.ndarray, axis: int, begin: int, end: int) -> np.ndarray:
    return values[begin:end] if axis == 0 else values[:, begin:end]


def _padded(values: np.ndarray, axis: int, before: int, after: int) -> np.ndarray:
    pad = [(0, 0)] * values.ndim
    pad[axis] = (before, after)
    return np.pad(values, pad, mode="edge")


def box(values: np.ndarray, radius: int) -> np.ndarray:
    """The mean over a square of 2 radius + 1, the edges repeated."""
    out = np.asarray(values, np.float64)
    if radius <= 0:
        return out
    size = 2 * radius + 1
    for axis in (0, 1):
        total = np.cumsum(_padded(out, axis, radius + 1, radius), axis=axis)
        length = total.shape[axis]
        out = (_part(total, axis, size, length) - _part(total, axis, 0, length - size)) / size
    return out


def gaussian(values: np.ndarray, sigma: float) -> np.ndarray:
    """A Gaussian blur, the edges repeated: exact to 3 sigma up to a sigma of 4, and past that three box means of the
    same variance (a kernel within a tenth of the exact one's height)."""
    out = np.asarray(values, np.float64)
    if sigma <= 0.0:
        return out
    if sigma > 4.0:
        # Three boxes of odd widths whose variances, (w^2 - 1) / 12, add up to sigma^2 as nearly as odd widths can.
        low = int(np.sqrt(4.0 * sigma * sigma + 1.0))
        low -= 1 - low % 2
        small = round((12.0 * sigma * sigma - 3 * low * low - 12 * low - 9) / (-4 * low - 4))
        for i in range(3):
            out = box(out, (low if i < small else low + 2) // 2)
        return out
    radius = max(1, int(np.ceil(3.0 * sigma)))
    x = np.arange(-radius, radius + 1)
    kernel = np.exp(-0.5 * (x / sigma) ** 2)
    kernel /= kernel.sum()
    for axis in (0, 1):
        wide, length = _padded(out, axis, radius, radius), out.shape[axis]
        out = kernel[radius] * _part(wide, axis, radius, radius + length)
        for i in range(radius):
            out += kernel[i] * (_part(wide, axis, i, i + length) + _part(wide, axis, 2 * radius - i, 2 * radius - i + length))
    return out


def _running(values: np.ndarray, radius: int, take) -> np.ndarray:
    out = np.asarray(values)
    if radius <= 0:
        return out
    for axis in (0, 1):
        # A window of any length from two overlapping windows of a power of two.
        size, span, length = 2 * radius + 1, 1, out.shape[axis]
        wide = _padded(out, axis, radius, radius)
        while span * 2 <= size:
            n = wide.shape[axis]
            wide = take(_part(wide, axis, 0, n - span), _part(wide, axis, span, n))
            span *= 2
        shift = size - span
        out = take(_part(wide, axis, 0, length), _part(wide, axis, shift, shift + length))
    return out


def highest(values: np.ndarray, radius: int) -> np.ndarray:
    """The largest value over a square of 2 radius + 1 (grey dilation)."""
    return _running(values, radius, np.maximum)


def lowest(values: np.ndarray, radius: int) -> np.ndarray:
    return _running(values, radius, np.minimum)


def closed(values: np.ndarray, radius: int) -> np.ndarray:
    """Dark things narrower than the square filled in."""
    return lowest(highest(values, radius), radius)


def opened(values: np.ndarray, radius: int) -> np.ndarray:
    """Bright things narrower than the square taken away."""
    return highest(lowest(values, radius), radius)


def median3(values: np.ndarray) -> np.ndarray:
    """The median over 3 x 3."""
    wide = np.pad(values, 1, mode="edge")
    height, width = values.shape
    stack = np.stack([wide[y:y + height, x:x + width] for y in range(3) for x in range(3)])
    return np.partition(stack, 4, axis=0)[4]


def label(mask: np.ndarray) -> tuple[np.ndarray, int]:
    """The connected regions of a mask (diagonals join): 0 outside, 1 up inside, numbered in reading order."""
    mask = np.asarray(mask, bool)
    height, width = mask.shape
    edge = np.diff(np.pad(mask, ((0, 0), (1, 1))).astype(np.int8), axis=1)
    rows, starts = np.nonzero(edge == 1)
    ends = np.nonzero(edge == -1)[1]
    count = len(rows)
    out = np.zeros((height, width), np.int32)
    if count == 0:
        return out, 0
    # Runs of one row that touch runs of the row above, by position along the whole picture.
    stride = width + 2
    key_start, key_end = rows * stride + starts, rows * stride + ends
    first = np.searchsorted(key_end, key_start - stride, side="left")   # ends at or after my start, one row up
    last = np.searchsorted(key_start, key_end - stride, side="right")   # starts at or before my end
    touching = np.maximum(last - first, 0)
    mine = np.repeat(np.arange(count), touching)
    above = np.arange(touching.sum()) - np.repeat(np.cumsum(touching) - touching, touching) + np.repeat(first, touching)
    parent = np.arange(count)
    while True:
        a, b = parent[mine], parent[above]
        apart = a != b
        if not apart.any():
            break
        low, high = np.minimum(a[apart], b[apart]), np.maximum(a[apart], b[apart])
        np.minimum.at(parent, high, low)
        while True:
            jumped = parent[parent]
            if np.array_equal(jumped, parent):
                break
            parent = jumped
    _, number = np.unique(parent, return_inverse=True)
    paint = np.zeros((height, stride), np.int32)
    np.add.at(paint, (rows, starts), number + 1)
    np.add.at(paint, (rows, ends), -(number + 1))
    out = np.cumsum(paint, axis=1)[:, :width].astype(np.int32)
    return out, int(number.max()) + 1


def region_boxes(labels: np.ndarray, count: int) -> tuple[np.ndarray, np.ndarray]:
    """Each region's pixels, and its box (left, top, right, bottom; right and bottom outside)."""
    ys, xs = np.nonzero(labels)
    which = labels[ys, xs] - 1
    area = np.bincount(which, minlength=count)
    boxes = np.zeros((count, 4), np.int64)
    boxes[:, 0], boxes[:, 1] = labels.shape[1], labels.shape[0]
    np.minimum.at(boxes[:, 0], which, xs)
    np.minimum.at(boxes[:, 1], which, ys)
    np.maximum.at(boxes[:, 2], which, xs + 1)
    np.maximum.at(boxes[:, 3], which, ys + 1)
    return area, boxes


def sample(values: np.ndarray, x: np.ndarray, y: np.ndarray) -> np.ndarray:
    """Linear between pixels, the edges repeated; `x` and `y` in pixel centres."""
    height, width = values.shape[:2]
    x, y = np.clip(x, 0, width - 1.001), np.clip(y, 0, height - 1.001)
    x0, y0 = np.floor(x).astype(np.int64), np.floor(y).astype(np.int64)
    fx, fy = x - x0, y - y0
    if values.ndim == 3:
        fx, fy = fx[..., None], fy[..., None]
    x1, y1 = np.minimum(x0 + 1, width - 1), np.minimum(y0 + 1, height - 1)
    return ((values[y0, x0] * (1 - fx) + values[y0, x1] * fx) * (1 - fy)
            + (values[y1, x0] * (1 - fx) + values[y1, x1] * fx) * fy)


@dataclass
class Segments:
    """Straight edges: ends, a unit way along, the unit normal toward the brighter side, the step across as log light
    (a channel each, brighter less darker) and how much it varies along the edge."""
    x0: np.ndarray
    y0: np.ndarray
    x1: np.ndarray
    y1: np.ndarray
    way: np.ndarray       # n x 2
    normal: np.ndarray    # n x 2
    length: np.ndarray
    step: np.ndarray      # n x 3
    uneven: np.ndarray    # the step's standard deviation along the edge, of its size

    def __len__(self) -> int:
        return len(self.length)

    def keep(self, which: np.ndarray) -> "Segments":
        return Segments(*(getattr(self, name)[which] for name in self.__dataclass_fields__))


def straight_edges(light: np.ndarray, least_step: float = 0.06, least_length: float = 10.0, bend: float = 0.75,
                   reach: float = 3.0, mask: np.ndarray | None = None) -> Segments:
    """The straight edges of a picture of log light (height x width x 3). Pixels of a strong gradient are gathered by
    their gradient's way into regions, each region's line is fitted by its moments, and one whose pixels stray more than
    `bend` from the line is a curve and left out."""
    grey = light @ LUMA
    smooth = gaussian(grey, 0.7)
    wide = np.pad(smooth, 1, mode="edge")
    gx = (wide[1:-1, 2:] - wide[1:-1, :-2]) / 2
    gy = (wide[2:, 1:-1] - wide[:-2, 1:-1]) / 2
    size = np.hypot(gx, gy)
    strong = size > least_step / 2.2  # an ideal step of `least_step` peaks at about that after the blur
    if mask is not None:
        strong &= mask
    angle = np.arctan2(gy, gx)
    height, width = grey.shape
    found = []
    bins = 8
    for turn in (0.0, 0.5):
        which = np.floor((angle / (2 * np.pi) * bins * 2 + turn)).astype(np.int64) % (bins * 2)
        for b in range(bins * 2):
            part = strong & (which == b)
            labels, count = label(part)
            if count == 0:
                continue
            ys, xs = np.nonzero(labels)
            number = labels[ys, xs] - 1
            weight = size[ys, xs]
            total = np.bincount(number, minlength=count)
            enough = np.nonzero(total >= least_length)[0]
            if len(enough) == 0:
                continue
            mass = np.bincount(number, weight, count)
            cx, cy = np.bincount(number, weight * xs, count) / mass, np.bincount(number, weight * ys, count) / mass
            dx, dy = xs - cx[number], ys - cy[number]
            sxx = np.bincount(number, weight * dx * dx, count) / mass
            syy = np.bincount(number, weight * dy * dy, count) / mass
            sxy = np.bincount(number, weight * dx * dy, count) / mass
            half = 0.5 * np.arctan2(2 * sxy, sxx - syy)
            ux, uy = np.cos(half), np.sin(half)
            along = dx * ux[number] + dy * uy[number]
            low, high = np.full(count, np.inf), np.full(count, -np.inf)
            np.minimum.at(low, number, along)
            np.maximum.at(high, number, along)
            length = high - low + 1.0
            # The edge's own place at each part of the line: how far its middle strays from straight.
            third = np.clip(((along - low[number]) / np.maximum(length[number], 1e-6) * 5).astype(np.int64), 0, 4)
            across = -dx * uy[number] + dy * ux[number]
            bw = np.bincount(number * 5 + third, weight, count * 5).reshape(count, 5)
            bm = np.bincount(number * 5 + third, weight * across, count * 5).reshape(count, 5) / np.maximum(bw, 1e-12)
            stray = np.where(bw > 0, np.abs(bm), 0.0).max(axis=1)
            mgx, mgy = np.bincount(number, gx[ys, xs], count), np.bincount(number, gy[ys, xs], count)
            good = enough[(length[enough] >= least_length) & (stray[enough] <= bend)
                          & (total[enough] <= length[enough] * 5.0)]
            for k in good:
                nx, ny = -uy[k], ux[k]
                if nx * mgx[k] + ny * mgy[k] < 0:
                    nx, ny = -nx, -ny
                found.append((cx[k] + ux[k] * low[k], cy[k] + uy[k] * low[k], cx[k] + ux[k] * high[k], cy[k] + uy[k] * high[k],
                              ux[k], uy[k], nx, ny, length[k]))
    if not found:
        none = np.zeros(0)
        return Segments(none, none, none, none, np.zeros((0, 2)), np.zeros((0, 2)), none, np.zeros((0, 3)), none)
    f = np.array(found)
    # The two sets of bins find most edges twice: the longer of two on one line stays.
    order = np.argsort(-f[:, 8], kind="stable")
    f = f[order]
    middle = (f[:, 0:2] + f[:, 2:4]) / 2
    keep = np.ones(len(f), bool)
    cell = {}
    for i in range(len(f)):
        seen = False
        for j in cell.get((int(middle[i, 0] // 64), int(middle[i, 1] // 64)), ()):
            d = middle[i] - f[j, 0:2]
            t = d @ f[j, 4:6]
            if -1.0 <= t <= f[j, 8] + 1.0 and abs(d @ f[j, 6:8]) < 2.0 and f[i, 6:8] @ f[j, 6:8] > 0.8:
                seen = True
                break
        if seen:
            keep[i] = False
            continue
        steps = max(1, int(f[i, 8] // 32))
        for s in range(steps + 1):
            p = f[i, 0:2] + (f[i, 2:4] - f[i, 0:2]) * s / steps
            for ox in (-1, 0, 1):
                for oy in (-1, 0, 1):
                    cell.setdefault((int(p[0] // 64) + ox, int(p[1] // 64) + oy), []).append(i)
    f = f[keep]
    # What lies on each side, `reach` away, at twelve places along.
    t = (np.arange(12) + 0.5) / 12
    px = f[:, 0:1] + (f[:, 2:3] - f[:, 0:1]) * t
    py = f[:, 1:2] + (f[:, 3:4] - f[:, 1:2]) * t
    bright = sum(sample(light, px + f[:, 6:7] * r, py + f[:, 7:8] * r) for r in (reach - 0.75, reach, reach + 0.75)) / 3
    dark = sum(sample(light, px - f[:, 6:7] * r, py - f[:, 7:8] * r) for r in (reach - 0.75, reach, reach + 0.75)) / 3
    step = bright - dark
    mean = step.mean(axis=1)
    uneven = (step @ LUMA).std(axis=1) / np.maximum(np.abs(mean @ LUMA), 1e-6)
    return Segments(f[:, 0], f[:, 1], f[:, 2], f[:, 3], f[:, 4:6], f[:, 6:8], f[:, 8], mean, uneven)


def step_run(values: np.ndarray, allowed: np.ndarray, angle: float, offsets: np.ndarray, begin: float, end: float,
             least: float, near: float = 1.25, far: float = 4.0, pace: float = 1.0, other: np.ndarray | None = None,
             spare: float = 5.0) -> tuple[float, tuple | None]:
    """The longest run along any line of one direction where the light steps across the line, the same way all along:
    lines whose normal is at `angle`, `offsets` from the origin, looked at from `begin` to `end` along. A place counts
    when the step from `near` before to `near` behind is over `least` and at least twice what the light changes on
    either side out to `far`; a place that does not count costs `spare`. Steps that `other` has at least half as strong
    are not counted. Returns the length and the run's ends."""
    nx, ny = np.cos(angle), np.sin(angle)
    ux, uy = -ny, nx
    along = np.arange(begin, end, pace)
    if len(along) < 2 or len(offsets) == 0:
        return 0.0, None
    x, y = offsets[:, None] * nx + along * ux, offsets[:, None] * ny + along * uy
    height, width = values.shape
    inside = (x >= far) & (y >= far) & (x <= width - 1 - far) & (y <= height - 1 - far)
    inside[inside] = allowed[np.rint(y[inside]).astype(np.int64), np.rint(x[inside]).astype(np.int64)]
    if not inside.any():
        return 0.0, None

    def at(picture, reach):
        return sample(picture, x + nx * reach, y + ny * reach)
    a, b, c, d = at(values, far), at(values, near), at(values, -near), at(values, -far)
    step, change = b - c, np.maximum(np.abs(a - b), np.abs(c - d))
    best, ends = 0.0, None
    theirs = None if other is None else at(other, near) - at(other, -near)
    for sign in (1.0, -1.0):
        hit = inside & (step * sign > least) & (change < 0.5 * np.abs(step))
        if theirs is not None:
            hit &= theirs * sign < 0.5 * step * sign
        run, top, last = np.zeros(len(offsets)), np.zeros(len(offsets)), np.zeros(len(offsets), np.int64)
        for column in range(hit.shape[1]):
            run = np.maximum(0.0, run + np.where(hit[:, column], 1.0, -spare))
            more = run > top
            top[more], last[more] = run[more], column
        i = int(top.argmax())
        if top[i] * pace > best:
            best = float(top[i] * pace)
            e = along[last[i]]
            b0 = e - best
            ends = (offsets[i] * nx + b0 * ux, offsets[i] * ny + b0 * uy, offsets[i] * nx + e * ux, offsets[i] * ny + e * uy)
    return best, ends
