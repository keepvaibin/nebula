# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Surfaces: polygons of another shade on a curved one, a card behind a cut-out, speckle on a leaf.

All three come of two surfaces at one depth, or of a test against a cut-out's alpha that one path makes and another does
not: the picture is right but for hard-edged pieces where the wrong one of the two was drawn.
"""
from __future__ import annotations

import numpy as np

import imaging
from verdict import LEAST_SEEN, SCENE, Finding, Region, unseen

LONGEST = 1600          # the picture's long side while polygons are looked for, so that one limit serves every size

# Facets: how much polygon outline, as a share of the picture's long side, is too much. README.md has the calibration.
FACET_LIMIT = 0.04
SPECKLE_LIMIT = 0.02
CARD_LIMIT = 0.08
FALLBACK_LIMIT = 0.002
OUTLINE_LIMIT = 0.0012


def polygon_chains(edges: imaging.Segments, least_step=0.2, most_step=2.6, uneven=0.35, least_length=12.0, alike=0.25,
                   gap=16.0, dropped=None):
    """Straight edges that meet at corners with the same step of light across them: a polygon's outline, whole or in
    part. The step of a piece drawn over the surface it lies on is the same all round; where two things meet it is not.
    `dropped` marks edges that are the scene's own. Returns [(length, edges, corners, ends)], longest first; `ends` are
    the edges as n x 4."""
    across = edges.step @ imaging.LUMA
    which = (across > least_step) & (across < most_step) & (edges.uneven < uneven) & (edges.length >= least_length)
    if dropped is not None:
        which &= ~dropped
    edges = edges.keep(which)
    count = len(edges)
    if count == 0:
        return []
    # Each edge goes the way that has its brighter side on the left, so a polygon's edges follow one another round.
    turned = edges.way[:, 1] * edges.normal[:, 0] - edges.way[:, 0] * edges.normal[:, 1] < 0
    way = np.where(turned[:, None], -edges.way, edges.way)
    begin = np.stack([np.where(turned, edges.x1, edges.x0), np.where(turned, edges.y1, edges.y0)], axis=1)
    end = np.stack([np.where(turned, edges.x0, edges.x1), np.where(turned, edges.y0, edges.y1)], axis=1)
    cells: dict = {}
    for i in range(count):
        cells.setdefault((int(begin[i, 0] // 32), int(begin[i, 1] // 32)), []).append(i)
    group = list(range(count))

    def root(i):
        while group[i] != i:
            group[i] = group[group[i]]
            i = group[i]
        return i

    corners = []
    for i in range(count):
        cx, cy = int(end[i, 0] // 32), int(end[i, 1] // 32)
        for j in sorted(k for ox in (-1, 0, 1) for oy in (-1, 0, 1) for k in cells.get((cx + ox, cy + oy), ())):
            if j == i:
                continue
            cross = way[i, 0] * way[j, 1] - way[i, 1] * way[j, 0]
            turn = abs(np.degrees(np.arctan2(cross, way[i] @ way[j])))
            if turn < 25.0 or turn > 165.0:
                continue
            # The corner is where the two lines meet: it must lie at the end of the one and the beginning of the other.
            d = begin[j] - end[i]
            past = (d[0] * way[j, 1] - d[1] * way[j, 0]) / cross
            before = -(way[i, 0] * d[1] - way[i, 1] * d[0]) / cross
            room = min(gap, max(4.0, 0.25 * min(edges.length[i], edges.length[j])))
            if not (-4.0 <= past <= room and -4.0 <= before <= room):
                continue
            a, b = edges.step[i], edges.step[j]
            if np.abs(a - b).max() > alike * max(np.abs(a).max(), np.abs(b).max()) + 0.03:
                continue
            group[root(i)] = root(j)
            corners.append(i)
    members: dict = {}
    for i in range(count):
        members.setdefault(root(i), []).append(i)
    turns: dict = {}
    for i in corners:
        turns[root(i)] = turns.get(root(i), 0) + 1
    chains = [(float(edges.length[m].sum()), len(m), turns[r], np.concatenate([begin[m], end[m]], axis=1))
              for r, m in members.items() if turns.get(r, 0) >= 1]
    return sorted(chains, key=lambda c: (-c[0], c[3][0, 0]))


def explained(edges: imaging.Segments, reference: np.ndarray, share: float = 0.5) -> np.ndarray:
    """Which edges the reference picture's log light has too: a step the same way, at least `share` as strong, within
    two pixels of the same line."""
    t = (np.arange(12) + 0.5) / 12
    x = edges.x0[:, None] + (edges.x1 - edges.x0)[:, None] * t
    y = edges.y0[:, None] + (edges.y1 - edges.y0)[:, None] * t
    nx, ny = edges.normal[:, 0:1], edges.normal[:, 1:2]
    best = np.full(len(edges), -np.inf)
    for slide in (-2.0, 0.0, 2.0):  # a pixel or two of difference between two pictures of one view
        bright = imaging.sample(reference, x + nx * (slide + 3), y + ny * (slide + 3))
        dark = imaging.sample(reference, x + nx * (slide - 3), y + ny * (slide - 3))
        best = np.maximum(best, np.median((bright - dark) @ imaging.LUMA, axis=1))
    return best >= share * np.maximum(edges.step @ imaging.LUMA, 1e-6)


def _bounds(mask: np.ndarray, margin: int) -> tuple:
    ys, xs = np.nonzero(mask)
    return (max(0, ys.min() - margin), min(mask.shape[0], ys.max() + 1 + margin), max(0, xs.min() - margin), min(mask.shape[1], xs.max() + 1 + margin))


def facets(rgb: np.ndarray, region: Region = SCENE, reference: np.ndarray | None = None, limit: float = FACET_LIMIT) -> Finding:
    """Black diamonds, neon grass, white quads: pieces with straight sides and corners, of one shade against what is
    around them. With a `reference` (the same view in another look) the edges it has too are the scene's own; without
    one `region` must name a surface that has no such edges of its own. The region is cut out first and a small
    one enlarged, so that pieces of a few pixels have sides long enough to measure."""
    mask = region.mask(rgb)
    if mask.sum() < 400:
        return unseen("geometry.facets", limit, "of the long side")
    top, bottom, left, right = _bounds(mask, 4)
    small, scale = imaging.fit(rgb[top:bottom, left:right], LONGEST)
    if max(small.shape[:2]) <= LONGEST / 3:
        small, scale = imaging.resize(small, small.shape[1] * 2, small.shape[0] * 2), 0.5
    height, width = small.shape[:2]
    inside = imaging.resize(mask[top:bottom, left:right].astype(np.float32), width, height) > 0.5
    edges = imaging.straight_edges(imaging.log_light(small), mask=inside)
    own = None
    if reference is not None:
        other = imaging.resize(reference, rgb.shape[1], rgb.shape[0])[top:bottom, left:right]
        own = explained(edges, imaging.log_light(imaging.resize(other, width, height)))
    chains = polygon_chains(edges, dropped=own)
    total = sum(c[0] for c in chains) * scale
    box = None
    if chains:
        ends = chains[0][3] * scale
        box = (left + ends[:, [0, 2]].min(), top + ends[:, [1, 3]].min(), left + ends[:, [0, 2]].max(), top + ends[:, [1, 3]].max())
    return Finding("geometry.facets", total / max(rgb.shape[:2]), limit, "of the long side", box=box,
                   detail=f"{len(chains)} outlines, {total:.0f} px",
                   advice="hard-edged polygons on one surface: two copies of it at one depth")


def fallback(source: np.ndarray, region: Region, limit: float = FALLBACK_LIMIT) -> Finding:
    """The same fault told exactly, from the renderer's own view of where each pixel came from (--diagnostics
    rt-view-source: green where a surface is traced, red where the raster's picture was kept): the share of a surface
    that must be traced whole and is not."""
    mask = region.mask(source)
    if mask.sum() < LEAST_SEEN:
        return unseen("geometry.fallback", limit, "of the surface")
    lean = source[..., 1].astype(np.float64) - source[..., 0]
    red = imaging.opened((mask & (lean < -0.06)).astype(np.uint8), 1) > 0
    box = None
    if red.any():
        labels, count = imaging.label(red)
        area, boxes = imaging.region_boxes(labels, count)
        box = tuple(boxes[int(area.argmax())])
    return Finding("geometry.fallback", float(red.sum() / max(int(mask.sum()), 1)), limit, "of the surface", box=box,
                   advice="the raster's picture stands in a surface that is traced")


def speckle(rgb: np.ndarray, region: Region, limit: float = SPECKLE_LIMIT, step: float = 0.12) -> Finding:
    """Dark or bright dots one pixel across: the share of the surface (3 pixels in from its edge) that is off the
    median of its 3 x 3 by more than `step` of log light. A leaf at one depth with its own back, or noise no filter
    settled. The median keeps edges and lines, so only dots are off it."""
    mask = region.mask(rgb)
    core = imaging.lowest(imaging.closed(mask.astype(np.uint8), 2), 3) > 0
    if core.sum() < 200:
        return unseen("geometry.speckle", limit, "of the surface")
    grey = imaging.log_light(rgb, 0.01) @ imaging.LUMA
    dots = core & (np.abs(grey - imaging.median3(grey)) > step)
    radius = max(6, round(rgb.shape[0] / 72))
    inside = imaging.box(core.astype(np.float64), radius)
    share = np.where(inside > 0.5, imaging.box(dots.astype(np.float64), radius) / np.maximum(inside, 0.5), 0.0)
    y, x = np.unravel_index(int(share.argmax()), share.shape)
    return Finding("geometry.speckle", float(dots.sum() / core.sum()), limit, "of the surface",
                   box=(max(0, x - radius), max(0, y - radius), min(rgb.shape[1], x + radius + 1), min(rgb.shape[0], y + radius + 1)),
                   detail=f"{int(dots.sum())} dots, {share[y, x]:.2f} at the worst place",
                   advice="single dark or bright pixels: one surface against its own back")


def card(rgb: np.ndarray, sprite: Region, reference: np.ndarray | None = None, limit: float = CARD_LIMIT, step: float = 0.1,
         angles: int = 90) -> Finding:
    """The card a cut-out is painted on, shown behind it: a straight step of light beside the sprite with the whole
    sprite on its one side, as long as `limit` of the sprite's size. `sprite` names the sprite's own colours. The
    scene's own lines run past sprites too: the `reference` (the same frame in another look) takes them out, and
    without one the sprite must stand before something plain."""
    grey = imaging.log_light(rgb, 0.01) @ imaging.LUMA
    other = None if reference is None else imaging.log_light(imaging.resize(reference, rgb.shape[1], rgb.shape[0]), 0.01) @ imaging.LUMA
    labels, count = imaging.label(imaging.closed(sprite.mask(rgb).astype(np.uint8), 3) > 0)
    best, where = 0.0, None
    everywhere = np.ones(grey.shape, bool)
    seen = 0
    if count:
        area, _ = imaging.region_boxes(labels, count)
        for k in np.nonzero(area >= max(60, 0.05 * area.max()))[0]:
            ys, xs = np.nonzero(labels == k + 1)
            size = float(max(np.ptp(xs), np.ptp(ys)) + 1)
            if size < 24:
                continue
            seen += 1
            for a in range(angles):
                angle = 2.0 * np.pi * a / angles
                nx, ny = np.cos(angle), np.sin(angle)
                across, along = xs * nx + ys * ny, -xs * ny + ys * nx
                offsets = np.arange(across.min() - 0.35 * size, across.min() - 2.5, 0.5)
                run, ends = imaging.step_run(grey, everywhere, angle, offsets, along.min() - 0.35 * size, along.max() + 0.35 * size,
                                             step, pace=max(1.0, size / 120.0), other=other)
                if run / size > best:
                    best = run / size
                    where = (min(ends[0], ends[2]), min(ends[1], ends[3]), max(ends[0], ends[2]), max(ends[1], ends[3]))
    return Finding("geometry.card", best if seen else float("nan"), limit, "of the sprite's size", box=where, detail=f"{seen} sprites",
                   advice="the cut-out's card shows behind it")


def outline(rgb: np.ndarray, centre: tuple, angles: tuple, radii: tuple, limit: float = OUTLINE_LIMIT, rays: int = 400) -> Finding:
    """A round thing with corners: how far its outline strays from a smooth curve, of its radius. Rays go out from
    `centre` (shares of the picture) between two `angles` (degrees, clockwise from the right); on each the outline is
    the place between two `radii` (shares of the height) where red against blue changes most, to a part of a pixel. A
    polynomial of degree 6 in the angle follows any one bend of a smooth shape and none of a polygon's corners. A
    circle of k flat sides strays by 1.5 / k^2 of its radius: the limit is one of 35 sides."""
    height, width = rgb.shape[:2]
    tint = imaging.log_light(rgb, 0.02)
    tint = imaging.gaussian(tint[..., 0] - tint[..., 2], 0.8)
    turn = np.radians(np.linspace(angles[0], angles[1], rays))
    radius = np.arange(radii[0] * height, radii[1] * height, 0.5)
    x = centre[0] * width + np.cos(turn)[:, None] * radius
    y = centre[1] * height + np.sin(turn)[:, None] * radius
    inside = (x > 1) & (y > 1) & (x < width - 2) & (y < height - 2)
    change = np.abs(np.diff(imaging.sample(tint, x, y), axis=1))
    change[~(inside[:, 1:] & inside[:, :-1])] = 0.0
    peak = change.argmax(axis=1)
    use = (peak >= 4) & (peak < change.shape[1] - 5) & (change.max(axis=1) > 0.02)
    if use.sum() < 0.5 * rays:
        return Finding("geometry.outline", float("nan"), limit, "of the radius", detail="no outline on half of the rays")
    near = np.array([change[i, peak[i] - 4:peak[i] + 5] for i in np.nonzero(use)[0]])
    reach = radius[0] + 0.5 * (peak[use] + 0.5 + (near * np.arange(-4, 5)).sum(axis=1) / near.sum(axis=1))
    t = np.linspace(-1.0, 1.0, rays)[use]
    keep = np.ones(len(reach), bool)
    for _ in range(4):      # something before the outline on a few rays is not the outline
        fit = np.polynomial.chebyshev.chebfit(t[keep], reach[keep], 6)
        off = reach - np.polynomial.chebyshev.chebval(t, fit)
        keep = np.abs(off) < max(4.5 * float(np.median(np.abs(off[keep]))), 1.0)
    if keep.mean() < 0.75:
        return Finding("geometry.outline", float("nan"), limit, "of the radius", detail="no one curve fits three rays in four")
    middle = float(np.median(reach[keep]))
    ex, ey = x[use][:, 0], y[use][:, 0]
    spot = int(np.argmax(np.where(keep, np.abs(off), 0.0)))
    share = (reach[spot] - radius[0])
    px = ex[spot] + share * np.cos(turn[use][spot])
    py = ey[spot] + share * np.sin(turn[use][spot])
    return Finding("geometry.outline", float(off[keep].std()) / middle, limit, "of the radius", box=(px - 12, py - 12, px + 12, py + 12),
                   detail=f"radius {middle:.0f} px, off by {np.abs(off[keep]).max():.2f} px at most",
                   advice="flat sides and corners on a round outline")
