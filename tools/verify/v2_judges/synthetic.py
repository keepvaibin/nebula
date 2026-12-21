# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Made pictures and sequences: each defect planted in a scene that is clean without it. Every maker takes `fault`, and
the two pictures differ in the planted thing alone. Deterministic: each uses its own generator with a fixed seed."""
from __future__ import annotations

import numpy as np

import imaging


def _grid(height: int, width: int):
    return np.mgrid[0:height, 0:width].astype(np.float64)


def _noise(seed: int, height: int, width: int, sigma: float) -> np.ndarray:
    """Smooth noise of unit deviation."""
    part = imaging.gaussian(np.random.default_rng(seed).standard_normal((height, width)), sigma)
    return part / part.std()


def _over(below: np.ndarray, above, cover: np.ndarray) -> np.ndarray:
    return below * (1.0 - cover[..., None]) + np.asarray(above) * cover[..., None]


def _convex(points, height: int, width: int) -> np.ndarray:
    """How much of each pixel a convex polygon covers (its edges one pixel soft)."""
    y, x = _grid(height, width)
    points = np.asarray(points, np.float64)
    middle = points.mean(axis=0)
    cover = np.ones((height, width))
    for a, b in zip(points, np.roll(points, -1, axis=0)):
        normal = np.array([b[1] - a[1], a[0] - b[0]])
        normal /= np.linalg.norm(normal)
        if normal @ (middle - a) < 0:
            normal = -normal
        cover = np.minimum(cover, np.clip((x - a[0]) * normal[0] + (y - a[1]) * normal[1] + 0.5, 0.0, 1.0))
    return cover


def curved_rim(fault: bool, shade: float = 0.35) -> np.ndarray:
    """A lit cylinder with a little grain; the fault: diamonds where its plain copy lies in front of its curved one."""
    height, width = 360, 640
    y, _ = _grid(height, width)
    light = 0.25 + 0.5 * np.sqrt(np.clip(1.0 - ((y - 180) / 240) ** 2, 0.0, 1.0)) + 0.01 * _noise(1, height, width, 1.5)
    rgb = light[..., None] * np.array([1.0, 0.75, 0.4])
    if fault:
        for k in range(7):
            x, up = 60 + 85 * k, 150 + 20 * (k % 3)
            cover = _convex([(x, up - 26), (x + 34, up), (x, up + 26), (x - 34, up)], height, width)
            rgb = _over(rgb, rgb * shade, cover)
    return imaging.encode(rgb)


def traced_source(fault: bool) -> np.ndarray:
    """The view of where each pixel came from: green traced, red where the raster was kept."""
    rgb = np.zeros((360, 640, 3), np.float32)
    rgb[..., 1] = 0.5
    if fault:
        cover = _convex([(300, 150), (330, 180), (300, 210), (270, 180)], 360, 640) > 0.5
        rgb[cover] = (0.5, 0.0, 0.0)
    return rgb


def leaf(fault: bool) -> np.ndarray:
    """A bent leaf with veins; the fault: each pixel of a part of it flips between its front and its shaded back."""
    height, width = 360, 480
    y, x = _grid(height, width)
    light = 0.28 + 0.1 * np.sin(x / 90.0) + 0.05 * np.exp(-(((y - 180 - 0.2 * (x - 240)) / 3.0) ** 2))
    rgb = light[..., None] * np.array([0.35, 1.0, 0.2])
    if fault:
        flip = (np.random.default_rng(2).random((height, width)) < 0.3) & (x > 160) & (x < 340)
        rgb[flip] *= 0.45
    return imaging.encode(rgb)


def butterfly(fault: bool) -> np.ndarray:
    """A round purple cut-out before a plain sky; the fault: its card is there, a shade darker."""
    height, width = 300, 400
    y, x = _grid(height, width)
    rgb = np.empty((height, width, 3))
    rgb[:] = (0.1, 0.25, 0.5)
    if fault:
        rgb = _over(rgb, rgb * 0.8, _convex([(140, 80), (260, 80), (260, 200), (140, 200)], height, width))
    wing = np.zeros((height, width))
    for cx in (178, 222):
        wing = np.maximum(wing, np.clip(26.5 - np.hypot(x - cx, (y - 140) * 0.8), 0.0, 1.0))
    return imaging.encode(_over(rgb, (0.5, 0.05, 0.6), wing))


def round_planet(fault: bool, sides: int = 24) -> np.ndarray:
    """A planet before space; the fault: an outline of `sides` flat pieces."""
    height, width = 480, 640
    y, x = _grid(height, width)
    out, turn = np.hypot(x - 320, y - 240), np.arctan2(y - 240, x - 320)
    edge = np.full(out.shape, 170.0)
    if fault:
        step = 2.0 * np.pi / sides
        edge = 170.0 * np.cos(step / 2) / np.cos(turn % step - step / 2)
    return imaging.encode(_over(np.ones((height, width, 3)) * (0.01, 0.02, 0.12), (0.5, 0.4, 0.2), np.clip(edge - out + 0.5, 0.0, 1.0)))


def _water_light(t: float, height: int, width: int) -> np.ndarray:
    """Waves of eight directions over the whole body, in log light."""
    y, x = _grid(height, width)
    rng = np.random.default_rng(3)
    total = np.zeros((height, width))
    for _ in range(8):
        turn, size, phase = rng.uniform(0.3, 1.2), rng.uniform(18, 60), rng.uniform(0, 2 * np.pi)
        total += np.sin(2 * np.pi * (x * np.cos(turn) + y * np.sin(turn)) / size + phase + t * np.sqrt(60.0 / size) * 0.5)
    return total * 0.04


def sea(fault: str = "", t: float = 0.0) -> np.ndarray:
    """Open water. Faults: "squares" (a coarse painted texture), "seam" (two bodies of two colours), "blocks"."""
    height, width = 400, 640
    y, x = _grid(height, width)
    light = _water_light(t, height, width)
    if fault == "squares":
        cells = np.random.default_rng(4).choice([0.0, 0.25, 0.5], (height // 20, width // 20))
        light = light * 0.25 + np.kron(cells, np.ones((20, 20)))
    if fault == "blocks":
        light = np.kron(light[::8, ::8], np.ones((8, 8)))
    rgb = np.exp(light)[..., None] * np.array([0.08, 0.25, 0.4])
    if fault == "seam":
        side = np.clip((x - 320) + 0.3 * (y - 200) + 0.5, 0.0, 1.0)
        rgb = _over(rgb, rgb * (1.5, 1.25, 0.95), side)
    return imaging.encode(rgb)


def wave_frames(fault: str = "", count: int = 8) -> list:
    """The sea over time, Mario at the middle of the left part. Faults: "ring" (waves about him alone), "still"."""
    height, width = 400, 640
    y, x = _grid(height, width)
    ring = np.exp(-((np.hypot(x - 160, y - 200) / 50.0) ** 2))
    frames = []
    for i in range(count):
        light = _water_light(1.5 * i, height, width)
        if fault == "ring":
            light = light * ring + _water_light(0.0, height, width) * (1 - ring)
        if fault == "still":
            light = _water_light(0.0, height, width)
        frames.append(imaging.encode(np.exp(light)[..., None] * np.array([0.02, 0.25, 0.4])))
    return frames


def bowl(fault: bool) -> np.ndarray:
    """A bowl of water with a wooden rim and grass outside; the fault: the water's sheet goes on past the rim."""
    height, width = 360, 480
    y, x = _grid(height, width)
    grain = 0.02 * _noise(5, height, width, 1.0)
    out = np.hypot(x - 240, (y - 180) * 1.3)
    rgb = np.ones((height, width, 3)) * (0.08, 0.3, 0.05)
    if fault:
        rgb = _over(rgb, (0.02, 0.25, 0.4), _convex([(395, 60), (470, 60), (470, 170), (395, 170)], height, width))
    rgb = _over(rgb, (0.35, 0.2, 0.08), np.clip(150 - out, 0, 1))
    rgb = _over(rgb, (0.02, 0.25, 0.4), np.clip(130 - out, 0, 1))
    return imaging.encode(rgb * np.exp(grain)[..., None])


def sea_bed(fault: bool) -> np.ndarray:
    """The bed seen through clear water; the fault: murk and blur over it."""
    height, width = 540, 960
    ground = np.exp(0.25 * _noise(6, height, width, 2.0))
    rgb = ground[..., None] * np.array([0.15, 0.3, 0.32])
    if fault:
        rgb = np.stack([imaging.gaussian(rgb[..., c], 4.0) for c in range(3)], axis=-1) * 0.4 + np.array([0.08, 0.2, 0.28]) * 0.6
    return imaging.encode(rgb)


def fall_frames(fault: bool, count: int = 3, step: int = 14) -> list:
    """A waterfall's light, `step` pixels a frame with the water; the fault: the ribs of a mirror stand still and only
    faint art goes over them."""
    height, width = 540, 480
    tall = height + step * count
    flow = _noise(7, tall, width, 2.0)
    ribs = _noise(8, height, width, 2.0)
    frames = []
    for i in range(count):
        top = tall - height - step * i
        moving = flow[top:top + height]
        light = 0.25 * ribs + 0.05 * moving if fault else 0.25 * moving
        frames.append(imaging.encode(np.exp(light)[..., None] * np.array([0.25, 0.4, 0.5])))
    return frames


def fall_ribs(fault: bool) -> np.ndarray:
    """A fall in one picture; the fault: hard chrome ribs one pixel wide."""
    height, width = 540, 480
    soft = 0.15 * _noise(9, height, width, 3.0)
    if fault:
        soft = soft + 0.4 * _noise(10, height, width, 0.6)
    return imaging.encode(np.exp(soft)[..., None] * np.array([0.25, 0.4, 0.5]))


def sun_turns(fault: str = "", count: int = 24) -> np.ndarray:
    """The direction to the sun over a camera's turn. Faults: "turns" (it goes with the camera), "two" (another sun in
    one view)."""
    azimuth, elevation = np.full(count, np.radians(40.0)), np.full(count, np.radians(35.0))
    if fault == "turns":
        azimuth = azimuth + np.radians(np.linspace(0.0, 6.0, count))
    if fault == "two":
        azimuth[count // 2] += np.radians(25.0)
    return np.stack([np.cos(elevation) * np.sin(azimuth), np.sin(elevation), np.cos(elevation) * np.cos(azimuth)], axis=1)


def sun_log(directions: np.ndarray) -> str:
    """The lines a run's log has for them (runtime/src/render/core/rt_glue.cpp)."""
    return "".join(f"[rt] the traced sun: the stage's own (toward {x:.3f} {y:.3f} {z:.3f} in the world, 35.0 degrees over the ground; warm)\n"
                   for x, y, z in directions)


def stone_views(fault: bool) -> tuple:
    """One carved wall in two views a few pixels apart, the second brighter as a whole; the fault: in the second the
    sun stands on the other side, so every stone is lit from there."""
    height, width = 480, 800
    shape = _noise(11, height, width, 14.0) * 8 + _noise(12, height, width, 3.0) * 1.2
    slope_y, slope_x = np.gradient(shape)

    def lit(way):
        normal = np.stack([-slope_x, -slope_y, np.ones_like(slope_x)], axis=-1)
        normal /= np.linalg.norm(normal, axis=-1, keepdims=True)
        sun = np.array(way) / np.linalg.norm(way)
        return (0.05 + 0.6 * np.clip(normal @ sun, 0.0, 1.0))[..., None] * np.array([0.8, 0.7, 0.6])
    first = lit((0.8, -0.3, 0.6))
    second = lit((-0.8, 0.3, 0.6)) if fault else first
    return imaging.encode(first[:, 8:]), imaging.encode(second[:, :-8] * 1.2)


def metal_ball(fault: str = "") -> np.ndarray:
    """A painted grey ball. Faults: "lobe" (a highlight burnt to white that fades out), "paint" (a hard white patch)."""
    height, width = 480, 480
    y, x = _grid(height, width)
    out = np.hypot(x - 240, y - 240) / 200
    light = 0.3 * np.sqrt(np.clip(1 - out ** 2, 0, 1)) + 0.02
    if fault == "lobe":
        light = light + 3.0 * np.exp(-((np.hypot(x - 190, y - 180) / 30.0) ** 2))
    rgb = light[..., None] * np.ones(3)
    if fault == "paint":
        rgb = _over(rgb, (0.9, 0.9, 0.9), np.clip(60 - np.hypot(x - 200, y - 190) + 0.5, 0, 1))
    return imaging.encode(_over(np.ones((height, width, 3)) * 0.02, rgb, np.clip((1 - out) * 200, 0, 1)))


def mario(fault: str = "", light: float = 0.5) -> np.ndarray:
    """A face under a red cap, both balls, before a violet sky, lit warm from the left. Faults: "grey" (the skin's hue
    washed out, as a violet sky's light over paint gone pale left it), "violet" (the sky's hue on it, whole), "pink" (the
    sky mirrored over the cap). "fair" is skin as the game paints Rosalina's, "pale" that washed out. `light`: the key's, small for a face in the shade."""
    height, width = 480, 480
    y, x = _grid(height, width)
    sky = np.array([0.10, 0.08, 0.30])
    rgb = np.ones((height, width, 3)) * sky

    def ball(centre, radius, albedo, film=0.0):
        out = np.hypot(x - centre[0], y - centre[1]) / radius
        up = np.sqrt(np.clip(1 - out ** 2, 0, 1))
        facing = np.clip((-(x - centre[0]) / radius * 0.6 + up * 0.8), 0, 1)[..., None]
        lit = np.asarray(albedo) * (facing * light * np.array([1.0, 0.95, 0.85]) + 0.12 * light) + film * sky
        return lit, np.clip((1 - out) * radius, 0, 1)
    face = {"grey": (0.42, 0.38, 0.37), "violet": (0.40, 0.24, 0.55), "fair": (0.92, 0.63, 0.49), "pale": (0.92, 0.85, 0.81)}.get(fault, (0.80, 0.36, 0.22))
    rgb = _over(rgb, *ball((240, 290), 130, face))
    rgb = _over(rgb, *ball((240, 130), 100, (0.62, 0.03, 0.03), 0.8 * light if fault == "pink" else 0.0))
    return imaging.encode(rgb)


SKIN, CAP = (0.35, 0.50, 0.65, 0.75), (0.38, 0.12, 0.62, 0.38)      # where mario() has its skin alone and its cap alone


def fern(fault: bool) -> np.ndarray:
    """Leaves in the shade of a wall; the fault: the leaves' art at full light."""
    height, width = 300, 480
    rgb = np.empty((height, width, 3))
    rgb[:] = np.array([0.5, 0.45, 0.4]) * 0.12
    rgb[:, 240:] = np.array([0.2, 0.6, 0.15]) * (0.9 if fault else 0.12)
    return imaging.encode(rgb * np.exp(0.1 * _noise(13, height, width, 2.0))[..., None])


def wing(fault: bool) -> np.ndarray:
    """A film of wing before a blue sky; the fault: it shows a brown room that is not there."""
    height, width = 300, 480
    y, x = _grid(height, width)
    rgb = np.empty((height, width, 3))
    rgb[:] = (0.15, 0.35, 0.8)
    part = np.clip(80 - np.hypot(x - 240, y - 150) + 0.5, 0, 1)
    return imaging.encode(_over(rgb, (0.35, 0.18, 0.05) if fault else (0.17, 0.36, 0.76), part))


def ggx_albedo(rough: np.ndarray, towards: np.ndarray, samples: int = 4096) -> np.ndarray:
    """How much of an even white light a single-scatter GGX mirror (no absorption) sends back: the integral over its
    visible normals, G2 / G1 with Smith's height-correlated masking. Rows by roughness, columns by the view's cosine."""
    i = np.arange(samples)
    u = (i + 0.5) / samples
    bits = i.astype(np.uint32)
    v = np.zeros(samples)
    for bit in range(32):
        v += ((bits >> np.uint32(bit)) & np.uint32(1)) * 2.0 ** -(bit + 1)
    out = np.zeros((len(rough), len(towards)))
    for r, roughness in enumerate(rough):
        a = roughness * roughness
        for c, cosine in enumerate(towards):
            # A half vector among those the view sees (Heitz 2018), then the mirrored direction's masking.
            view = np.array([np.sqrt(1 - cosine * cosine), 0.0, cosine])
            stretched = np.array([a * view[0], 0.0, view[2]])
            stretched /= np.linalg.norm(stretched)
            side = np.array([0.0, 1.0, 0.0])
            other = np.cross(stretched, side)
            radius, phi = np.sqrt(u), 2 * np.pi * v
            p1, p2 = radius * np.cos(phi), radius * np.sin(phi)
            s = 0.5 * (1 + stretched[2])
            p2 = (1 - s) * np.sqrt(np.maximum(1 - p1 * p1, 0)) + s * p2
            half = p1[:, None] * side + p2[:, None] * other + np.sqrt(np.maximum(1 - p1 * p1 - p2 * p2, 0))[:, None] * stretched
            half = np.stack([a * half[:, 0], a * half[:, 1], np.maximum(half[:, 2], 1e-6)], axis=1)
            half /= np.linalg.norm(half, axis=1, keepdims=True)
            light = 2 * (half @ view)[:, None] * half - view
            nl = np.maximum(light[:, 2], 0.0)

            def smith(n):
                return (np.sqrt(1 + a * a * (1 - n * n) / np.maximum(n * n, 1e-9)) - 1) / 2
            first, second = smith(np.float64(cosine)), smith(np.maximum(nl, 1e-4))
            out[r, c] = np.where(nl > 0, (1 + first) / (1 + first + second), 0.0).mean()
    return out


def furnace(fault: str = "") -> np.ndarray:
    """What white metal sends back of an even white light, over roughness and view. Clean: the single scatter's loss
    given back (Turquin: the lobe over its own albedo). Faults: "lost" (no compensation), "gained" (a second lobe
    added to a highlight the first already has)."""
    single = ggx_albedo(np.array([0.1, 0.3, 0.5, 0.7, 0.9, 1.0]), np.array([0.1, 0.3, 0.6, 0.95]), 1024)
    if fault == "lost":
        return single
    other = ggx_albedo(np.array([0.1, 0.3, 0.5, 0.7, 0.9, 1.0]), np.array([0.1, 0.3, 0.6, 0.95]), 4096)
    whole = single / other      # the table is made with other samples than the lobe, as a cooked one is
    return whole * 1.25 if fault == "gained" else whole


def lamp_frames(fault: str = "", count: int = 6) -> list:
    """A lamp in a dark room from an HDR picture with a few very bright samples in it, and its bloom. Faults: "plain"
    (the bloom's average takes each sample as it is), "fireflies" (the samples reach the picture)."""
    height, width = 270, 480
    y, x = _grid(height, width)
    lamp = np.clip(60 - np.hypot(x - 240, y - 135) + 0.5, 0, 1)
    rng = np.random.default_rng(14)
    frames = []
    for _ in range(count):
        light = 0.03 + 0.55 * lamp
        spots = rng.random((height, width)) < 3e-4
        raw = np.where(spots, 300.0, light)
        if fault == "plain":
            glow = imaging.box(raw, 12)
        else:
            glow = imaging.box(raw / (1 + raw), 12)
            glow = glow / np.maximum(1 - glow, 1e-3)
        shown = np.where(spots, 2.0, light) if fault == "fireflies" else light
        frames.append(imaging.encode((shown + 0.25 * glow)[..., None] * np.ones(3)))
    return frames


def night_sky(fault: bool) -> np.ndarray:
    """A dark sky that fades by a few steps of 255; clean with noise of one step before it is rounded, the fault: not."""
    height, width = 540, 960
    y, x = _grid(height, width)
    level = (6.0 + 14.0 * y / height + 3.0 * x / width)[..., None] * np.array([0.5, 0.7, 1.3])
    if not fault:
        rng = np.random.default_rng(15)
        level = level + rng.random((height, width, 3)) - rng.random((height, width, 3))
    return (np.clip(np.rint(level), 0, 255) / 255.0).astype(np.float32)


def pipe_frames(fault: bool, count: int = 6) -> list:
    """A lit pipe under a still camera as its light slowly rises; the fault: its shade is noise of a new sample a frame."""
    height, width = 320, 320
    y, x = _grid(height, width)
    light = 0.15 + 0.35 * np.sqrt(np.clip(1 - ((x - 160) / 200) ** 2, 0, 1))
    rng = np.random.default_rng(16)
    frames = []
    for i in range(count):
        shade = light * (1 + 0.01 * i)
        if fault:
            shade = shade * np.exp(0.15 * imaging.gaussian(rng.standard_normal((height, width)), 1.0) / 0.28)
        frames.append(imaging.encode(shade[..., None] * np.array([0.3, 0.9, 0.35])))
    return frames


def star_bits(fault: bool, count: int = 48, bits: int = 6) -> np.ndarray:
    """The light of each Star Bit over time: a glint of a few frames each turn. Clean: phases and paces of their own;
    the fault: one counter for all."""
    rng = np.random.default_rng(17)
    t = np.arange(count)
    phase = np.zeros(bits) if fault else (np.arange(bits) * 0.618034) % 1.0
    pace = np.full(bits, 16.0) if fault else 14.0 + 5.0 * rng.random(bits)
    glint = np.exp(-(((t[None] / pace[:, None] + phase[:, None]) % 1.0 - 0.5) / 0.12) ** 2)
    return 0.2 + 0.6 * glint


def swoop(fault: str = "", count: int = 12) -> list:
    """The way into first person: the view closes in on one point. Faults: "stretch" (one step wider than it is tall),
    "jump" (one step many times the others), "back" (it goes out again), "smear" (the last pictures mixed in),
    "lost" (pictures of another place among them), "blur" (one picture blurred, the rest sharp), "still" (the view never
    closes in)."""
    height, width = 360, 640
    big = np.exp(0.6 * _noise(18, 2 * height, 2 * width, 1.4))[..., None] * np.array([0.3, 0.35, 0.25])
    big = imaging.encode(big)
    y, x = _grid(height, width)
    step = np.full(count - 1, 0.02)
    if fault == "jump":
        step[count // 2] = 0.16
    if fault == "back":
        step[count // 2] = -0.03
    if fault == "still":
        step[:] = 0.0005
    scale = np.exp(np.concatenate([[0.0], np.cumsum(step)]))
    frames = []
    for i in range(count):
        wide = scale[i] * (1.08 if fault == "stretch" and i >= count // 2 else 1.0)
        frames.append(imaging.sample(big, width + (x - width / 2) / wide, height + (y - height / 2) / scale[i]).astype(np.float32))
    if fault == "lost":
        other = imaging.encode(np.exp(0.6 * _noise(22, height, width, 1.4))[..., None] * np.array([0.3, 0.35, 0.25]))
        for i in (4, 8):
            frames[i] = np.roll(other, 37 * i, axis=1)
    if fault == "blur":
        one = imaging.linear(frames[count // 2])
        frames[count // 2] = imaging.encode(np.stack([imaging.gaussian(one[..., c], 4.0) for c in range(3)], axis=-1))
    if fault == "smear":
        light = [imaging.linear(f) for f in frames]
        soft = [np.mean([light[max(0, i - k)] for k in range(6)], axis=0) for i in range(count)]
        frames = [imaging.encode(np.stack([imaging.gaussian(s[..., c], 2.5) for c in range(3)], axis=-1)) for s in soft]
    return frames


def shot_record(fault: str = "", count: int = 60, cuts: tuple = (20, 41)) -> tuple:
    """Each picture's shot id and frames of history, and the cuts. Faults: "kept" (history goes on over a cut), "lost"
    (history thrown away with no cut), "twice" (the id goes up for two pictures), "missed" (it does not go up)."""
    shots, history = [], []
    shot, age = 5, 30
    for i in range(count):
        if i in cuts:
            shot, age = shot + (0 if fault == "missed" and i == cuts[1] else 1), 0
        if fault == "kept" and i == cuts[0]:
            age = 25
        if fault == "lost" and i == 10:
            age = 0
        if fault == "twice" and i == cuts[0] + 1:
            shot += 1
        shots.append(shot)
        history.append(age)
        age += 1
    return shots, history, list(cuts)


def cut_pictures(fault: bool) -> tuple:
    """The new shot's first picture, the old shot's last and the new one without history; the fault: a tenth of the old
    one is left in the first."""
    height, width = 270, 480
    old = np.exp(0.5 * _noise(19, height, width, 4.0))[..., None] * np.array([0.4, 0.2, 0.1])
    new = np.exp(0.5 * _noise(20, height, width, 4.0))[..., None] * np.array([0.1, 0.25, 0.4])
    first = 0.9 * new + 0.1 * old if fault else new * (1 + 0.01 * _noise(21, height, width, 0.8))[..., None]
    return imaging.encode(first), imaging.encode(old), imaging.encode(new)


# ---- the settings menu, high dynamic range and the effects of judge_milestones.py --------------------------------------

def menu(fault: str = "", page: int = 0, height: int = 1080) -> np.ndarray:
    """The settings menu by NebulaSettingsLayout.hpp and NebulaSettingsPalette.hpp: eight rows, two of them headings, some
    that only show something. Faults: "few" (rows as high as the design before: five), "uneven" (the last row lower than its
    place), "soft" (its letters a quarter as large, stretched)."""
    from PIL import Image, ImageDraw, ImageFont
    width, unit = height * 16 // 9, height / 456.0
    half = min(width / unit - 24.0, 900.0) * 0.5
    left, right = width * 0.5 - (half - 22.0) * unit, width * 0.5 + (half - 22.0) * unit
    count = 5 if fault == "few" else 8
    pitch = 305.0 / count

    def boxes(draw) -> None:
        draw.rounded_rectangle((width * 0.5 - half * unit, 12 * unit, width * 0.5 + half * unit, height - 12 * unit), 18 * unit, (255, 255, 255))
        draw.rounded_rectangle((width * 0.5 - (half - 7) * unit, 19 * unit, width * 0.5 + (half - 7) * unit, height - 19 * unit), 12 * unit, (200, 219, 245))
        for i in range(count):
            middle = (60.0 + (i + 0.5) * pitch + (2.5 if fault == "uneven" and i == count - 1 else 0.0)) * unit
            if i in (0, 4) and fault != "few":
                draw.rectangle((left + 110 * unit, middle + unit, right, middle + 3 * unit), (180, 194, 222))
                continue
            fill = (255, 255, 255) if i == 1 else (219, 231, 249) if i in (3, 6) else (238, 244, 252)
            tall = (pitch - 3.0) * 0.5 * unit
            draw.rounded_rectangle((left, middle - tall, right, middle + tall), 12 * unit, fill)

    def words(draw, scale: float) -> None:
        font = ImageFont.load_default(round(15.5 * unit * scale))
        for i in range(count):
            middle = (60.0 + (i + 0.5) * pitch) * unit
            draw.text(((left + 16 * unit) * scale, middle * scale), f"{('Screen', 'Comet shapes')[page]} {'ABCDEFGHI'[i] * (3 + i % 4 + 5 * page)}", (63, 71, 104), font, "lm")
    picture = Image.new("RGB", (width, height), (9, 16, 40))
    boxes(ImageDraw.Draw(picture))
    if fault == "soft":
        small = picture.resize((width // 4, height // 4), Image.BOX)
        words(ImageDraw.Draw(small), 0.25)
        soft = small.resize((width, height), Image.BILINEAR)
        cut = tuple(int(v) for v in (left + 14 * unit, 60 * unit, left + 260 * unit, 365 * unit))
        picture.paste(soft.crop(cut), cut[:2])
    else:
        words(ImageDraw.Draw(picture), 1.0)
    return np.asarray(picture, np.float32) / 255.0


def highlights(fault: str = "", menu_open: bool = False, height: int = 540) -> np.ndarray:
    """A capture of the light past white (--diagnostics hdr-highlights): the picture in grey, a lava lake and its lamp
    marked. Faults: "cut" (nothing past white), "glow" (the menu over it drawn in the scene's light)."""
    width = height * 16 // 9
    y, x = _grid(height, width)
    grey = 0.2 + 0.05 * _noise(31, height, width, 9.0)
    rgb = np.repeat(np.clip(grey, 0.0, 0.5)[..., None], 3, axis=2)
    if fault != "cut":
        for radius, colour in ((0.22, (1, 1, 0)), (0.16, (1, 0.5, 0)), (0.10, (1, 0, 0)), (0.04, (1, 0, 1))):
            rgb[np.hypot(x - 0.3 * width, y - 0.75 * height) < radius * height] = colour
    if menu_open:
        panel = menu("", height=height)
        shown = np.repeat((0.5 * (panel @ imaging.LUMA))[..., None], 3, axis=2)
        unit = height / 456.0
        over = (np.abs(x - width * 0.5) < (min(width / unit - 24.0, 900.0) * 0.5) * unit) & (np.abs(y - height * 0.5) < height * 0.5 - 12 * unit)
        rgb[over] = shown[over]
        if fault == "glow":
            rgb[over & (panel.min(axis=-1) > 0.99)] = (1, 1, 0)
    return rgb.astype(np.float32)


def hdr_lines(fault: str = "") -> str:
    """What a run in HDR10 logs. Faults: "off" (it never goes on), "refused" (the swap chain takes no HDR10), "layer" (no
    picture of its own for the interface), "narrow" (the scene holds no light past white)."""
    lines = [] if fault == "off" else ["[hdr] on peak 1000 nits paper 200"]
    lines += ["[hdr] scene 10-bit" if fault == "narrow" else "[hdr] scene float: light past white kept"]
    lines += {"refused": ["[hdr] the swap chain cannot present HDR10 here: staying SDR"], "layer": ["[hdr] 2D layer pipelines failed: the HUD is drawn in the float scene"]}.get(fault, [])
    return "\n".join(lines) + "\n"


def barred(fault: bool, width: int = 640, height: int = 1920) -> np.ndarray:
    """A window narrower than the narrowest picture: bars over and under it. Fault: they are one level of grey, as a raised
    black level leaves them."""
    high = round(width * 21 / 9)
    top = (height - high) // 2
    rgb = np.full((height, width, 3), 1.0 / 255.0 if fault else 0.0, np.float32)
    rgb[top:top + high] = np.clip(0.35 + 0.1 * _noise(7, high, width, 6.0), 0.02, 1.0)[..., None]
    return rgb


def tracer_lines(fault: str = "", lens=(1500.0, -800.0, -20000.0), radius: float = 1700.0, bent: int = 150000) -> str:
    """The tracer's summary of a frame with every effect in it (runtime/src/render/core/rt_glue.cpp). Faults: "surfaces" (the
    game's data has none), "elsewhere" (the lens beside the hole), "straight" (nothing bent), "skin" (fur lit smooth),
    "flat" (bubbles left as pictures), "dark" (no beam), "classic" (the console's shading still draws), "own" (the
    game went back to its own colours, so nothing is counted)."""
    x, y, z = lens if fault != "elsewhere" else (lens[0] + 2.0 * radius, lens[1], lens[2])
    return "\n".join((
        "[rt] no surfaces' section (cannot be read): each draw goes by its own words" if fault == "surfaces" else "[rt] the pak's surfaces: 5512 records",
        f"[rt] frame 900: emitters: 4 game lamps, 2 glowing parts as lamps (of 2 glowing draws), {0 if fault == 'dark' else 3} lamp beams (of 5 volumes and cones; 0 glowing cones)",
        f"[rt] frame 900: 3 shapes drawn with fur, {0 if fault == 'skin' else 3} items lit as strands; 1 draws the review hides while tracing; 1 black hole lenses of 1 cores drawn "
        f"(bound bits 1; the nearest at {x:.0f} {y:.0f} {z:.0f} in the eye's space, radius {radius:.1f}; {400 if fault == 'straight' else bent} pixels it bends or swallows)",
        f"[rt] frame 900: bubbles: {20 if fault == 'flat' else 64} traced as spheres in 2 draws, {44 if fault == 'flat' else 0} left as the game's sprites",
        f"[interp-stats] generated-per-frame=1 sequences=118 items-culled=40 native-draws(vis-only/classic-opaque)={0 if fault == 'own' else 18400}/"
        f"{812 if fault == 'classic' else 0} draws-no-pipeline=0")) + "\n"


def black_hole(fault: bool, place=(0.5, 0.5), radius: float = 0.1, height: int = 540) -> np.ndarray:
    """Stars and a nebula about a black hole `radius` of the picture's height wide. Fault: what is behind it shows through."""
    width = height * 16 // 9
    y, x = _grid(height, width)
    light = np.clip(0.05 + 0.03 * _noise(41, height, width, 20.0), 0.0, 1.0)[..., None] * np.array((0.8, 0.6, 1.0))
    stars = np.random.default_rng(42).random((height, width)) > 0.997
    light[stars] = 0.8
    away = np.hypot(x + 0.5 - place[0] * width, y + 0.5 - place[1] * height) / (radius * height)
    light *= 1.0 if fault else np.clip((away - 1.0) / 0.1, 0.0, 1.0)[..., None]
    return imaging.encode(light)


def soap(fault: bool, place=(0.5, 0.5), radius: float = 0.3, height: int = 540, light: float = 1.0) -> np.ndarray:
    """A big bubble before a meadow, its film by runtime/shaders/pbr/bubble_film.hlsli: water between two faces of air, its
    thickness swirled and drained. Fault: clear glass, the film's colours left out."""
    width = height * 16 // 9
    y, x = _grid(height, width)
    ground = np.clip(0.25 + 0.05 * _noise(51, height, width, 4.0), 0.02, 1.0)[..., None] * np.array((0.35, 0.8, 0.3))
    u, v = (x + 0.5 - place[0] * width) / (radius * height), (place[1] * height - y - 0.5) / (radius * height)
    inside = u * u + v * v < 1.0
    cosine = np.sqrt(np.maximum(1.0 - u * u - v * v, 0.0))
    sine2 = (1.0 - cosine ** 2) / 1.333 ** 2
    within = np.sqrt(1.0 - sine2)
    s, p = (cosine - 1.333 * within) / (cosine + 1.333 * within), (1.333 * cosine - within) / (1.333 * cosine + within)
    face = 0.5 * (s * s + p * p)
    swirl = 0.5 * np.sin(4.0 * u + 2.0 * v) + 0.3 * np.sin(6.0 * v - 2.0 * u + 1.7) + 0.2 * np.sin(9.0 * u - 3.0 * v + 4.1)
    thick = np.clip(470.0 + 192.0 * swirl - 90.0 * v, 320.0, 620.0)
    phase = 2.0 * np.pi * 2.0 * 1.333 * thick * within
    swing = np.stack([4.0 * np.sin(0.5 * phase / n) ** 2 for n in (650.0, 550.0, 450.0)], axis=-1)
    back = face[..., None] * swing
    film = back / np.maximum((1.0 - face)[..., None] ** 2 + back, 1e-6)
    if fault:
        film = np.repeat((2.0 * face / (1.0 + face))[..., None], 3, axis=2)
    share = film.max(axis=-1, keepdims=True)
    return imaging.encode(np.where(inside[..., None], ground * (1.0 - share) + light * film, ground))
