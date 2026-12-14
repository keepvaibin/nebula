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
