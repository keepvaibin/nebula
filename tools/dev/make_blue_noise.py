# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The tracer's spatiotemporal blue noise: make_blue_noise.py turns | check

turns  searches the 64 slices' turns and writes them into runtime/shaders/rt/rt_noise_fill.hlsl (kTurns), then checks.
check  measures the 64 slices as rt_noise_fill.hlsl builds them: their low bands over space and time, and what running means of
       8 and 24 frames leave of lights the search never saw, beside what the R2 turns before them left. Refuses white noise, the
       same slices in rising order and the R2 turns themselves by the same measures (the planted faults).

A slice is the tile (runtime/src/render/rt/rt_blue_noise.inc: four void-and-cluster runs) plus its turn, on the circle of 256, for
two pairs of numbers (xy, zw). Its blue holds in every slice; what a running mean over time leaves is the turns' to settle. Over a
tile whose pairs are even that error is, exactly, the sum over pairs of frames of (how much the mean weighs both) x K(the turns'
difference), K the light's own correlation with itself moved by that much. K here is the mean over lights of the kinds the passes
draw for (kernel()): a step in one number (ONE its weight), a step, a slope and a lamp over the cosine's disc, a lobe. The search
starts from the R2 turns and moves one slice's pair at a time; the circle is closed: slice 63 is followed by slice 0.

Measured (12-21), raw error after 8 and 24 frames beside the R2 turns': in one number 0.66 and 0.48 of it (xy; R2's x turns by
0.755, near three quarters), 0.93 and 0.68 (zw); in a pair 0.97 to 1.07 of it (xy), 0.62 to 0.90 (zw). A volume of void-and-
cluster noise for each number, blue over space and time by construction, left 1.2 to 1.7 times R2's in a pair, at 16 times the
bytes."""
import concurrent.futures
import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TILE = os.path.join(ROOT, "runtime", "src", "render", "rt", "rt_blue_noise.inc")
FILL = os.path.join(ROOT, "runtime", "shaders", "rt", "rt_noise_fill.hlsl")
N, SLICES = 128, 64
STARTS, TRIES, ONE = 6, 90000, 0.4
FRAMES = np.arange(SLICES)
R2 = np.stack([FRAMES * step % 2 ** 32 >> 24 for step in (3242174889, 2447445414, 2447445414, 3242174889)], -1)  # what stood before


def kernel():
    """K by the difference of two turns, [y][x], 1 at none: each kind's mean over 48 lights drawn at random."""
    rng = np.random.default_rng(7)
    g = (np.arange(256) + 0.5) / 256.0
    u, v = np.meshgrid(g, g)
    r, phi = np.sqrt(u), 2.0 * np.pi * v
    x, y = r * np.cos(phi), r * np.sin(phi)
    whole = np.zeros((256, 256))
    for kind, weight in enumerate((ONE, ONE, 1.0, 0.7, 1.0, 0.7)):
        kept = np.zeros((256, 256))
        for _ in range(48):
            turn, at = rng.random() * 2.0 * np.pi, rng.random()
            across = x * np.cos(turn) + y * np.sin(turn)
            cx, cy = np.sqrt(at) * np.cos(turn), np.sqrt(at) * np.sin(turn)
            light = (u < 0.05 + 0.9 * at if kind == 0 else v < 0.05 + 0.9 * at if kind == 1 else across > at * 1.4 - 0.7 if kind == 2 else
                     np.maximum(across, 0.0) if kind == 3 else (x - cx) ** 2 + (y - cy) ** 2 < 0.02 + 0.2 * rng.random() if kind == 4 else
                     np.exp(-((x - cx) ** 2 + (y - cy) ** 2) * 6.0)).astype(float)
            f = np.fft.fft2(light - light.mean())
            own = np.fft.ifft2(f * f.conj()).real
            kept += own / max(own[0, 0], 1e-9)
        whole += weight * kept / 48.0
    return whole / whole[0, 0]


def search(job):
    """One pair's turns from one start (annealed moves of one slice's pair): what they leave, and they."""
    seed, k = job
    rng = np.random.default_rng(seed)
    gap = np.minimum(FRAMES, SLICES - FRAMES)
    weigh = sum((1.0 - a) ** gap * a for a in (1 / 8, 1 / 24))
    weigh[0] = 0.0
    weigh = weigh[(FRAMES[:, None] - FRAMES[None]) % SLICES]
    p, flat = R2[:, :2].T.copy(), k.ravel()
    which, step, chance = rng.integers(0, SLICES, TRIES), rng.normal(0.0, 1.0, (TRIES, 2)), rng.random(TRIES)

    def share(x, y, at):
        return float((flat[((y - p[1]) & 255) * 256 + ((x - p[0]) & 255)] * weigh[at]).sum())

    heat, cool = 0.004, (0.0001 / 0.004) ** (1.0 / TRIES)
    for t in range(TRIES):
        i = which[t]
        x, y = (p[:, i] + np.rint(step[t] * (2.0 + 60.0 * (1.0 - t / TRIES))).astype(np.int64)) & 255
        change = 2.0 * (share(x, y, i) - share(p[0, i], p[1, i], i))
        if change <= 0.0 or chance[t] < np.exp(-change / heat):
            p[0, i], p[1, i] = x, y
        heat *= cool
    return sum(share(p[0, i], p[1, i], i) for i in range(SLICES)), p.T.tolist()


def read_tile():
    text = open(TILE, encoding="utf-8").read()
    values = np.array(re.findall(r"\d+", text[text.index("{") + 1:]), np.int64)
    assert values.size == N * N * 4, "the tile's bytes"
    return values.reshape(N, N, 4)


def read_turns():
    text = open(FILL, encoding="utf-8").read()
    words = re.findall(r"0x([0-9A-F]{8})u", text[text.index("kTurns[64]"):text.index("};")])
    assert len(words) == SLICES, "the turns"
    return np.array([[int(w, 16) >> (8 * c) & 255 for c in range(4)] for w in words])


def slices(base, turn):
    return (((base[None] + turn[:, None, None]) & 255) + 0.5) / 256.0


def blur(e, sigma=1.5):
    d = np.minimum(np.arange(N), N - np.arange(N))
    g = np.exp(-d ** 2 / (2 * sigma ** 2))
    f = np.fft.fft(g / g.sum()).real
    return np.fft.ifft2(np.fft.fft2(e) * f[:, None] * f[None]).real


def shares(v):
    """Of one number: its low band (an eighth of a cycle a pixel, a frame) beside white noise's 1, over space (the mean and the
    worst slice) and over time."""
    v = v - v.mean()
    s = np.abs(np.fft.fft2(v)) ** 2 / (N * N) / v.var()
    f = np.fft.fftfreq(N)
    r = np.hypot(f[:, None], f[None])
    low = s[:, (r < 0.125) & (r > 0)].mean(1)
    t = np.abs(np.fft.fft(v - v.mean(0), axis=0)) ** 2 / SLICES / v.var()
    ft = np.abs(np.fft.fftfreq(SLICES))
    return low.mean(), low.max(), t[(ft > 0) & (ft <= 0.125)].mean()


LIGHTS = {
    "an edge, one number": lambda u, v: (u < 0.37) * 1.0,
    "an edge, a disc": lambda u, v: (np.sqrt(u) * (np.cos(6.2831853 * v) + 0.4 * np.sin(6.2831853 * v)) > 0.15) * 1.0,
    "a slope, a disc": lambda u, v: np.maximum(np.sqrt(u) * np.cos(6.2831853 * v), 0),
    "a lamp, a disc": lambda u, v: ((np.sqrt(u) * np.cos(6.2831853 * v) - 0.5) ** 2 + (np.sqrt(u) * np.sin(6.2831853 * v)) ** 2 < 0.09) * 1.0,
}


def left(p):
    """Each light's rms error: one frame blurred, then a running mean of 8 and of 24 frames, each blurred too."""
    g = (np.arange(2048) + 0.5) / 2048
    gu, gv = np.meshgrid(g, g)
    out = {}
    for name, light in LIGHTS.items():
        e = light(p[..., 0], p[..., 1]) - light(gu, gv).mean()
        row = [np.sqrt(np.mean([(blur(e[t]) ** 2).mean() for t in range(0, SLICES, 8)]))]
        for a in (1 / 8, 1 / 24):
            mean, raw, soft = np.zeros((N, N)), [], []
            for t in range(4 * SLICES):
                mean = mean + (e[t % SLICES] - mean) * a
                if t >= 3 * SLICES and t % 7 == 0:
                    raw.append((mean ** 2).mean())
                    soft.append((blur(mean) ** 2).mean())
            row += [np.sqrt(np.mean(raw)), np.sqrt(np.mean(soft))]
        out[name] = row
    return out


def report(name, p):
    good = True
    for c, label in enumerate("xyzw"[:p.shape[-1]]):
        space, worst, time_ = shares(p[..., c])
        good &= worst < SPACE_MOST and time_ < TIME_MOST
        print("  %s %s: low band over space %.3f (worst slice %.3f), over time %.3f" % (name, label, space, worst, time_))
    return good


SPACE_MOST, TIME_MOST = 0.12, 0.50  # of white noise's
# Of the R2 turns' raw error. zw's own limit: R2's z and w already left a third less in one number than its x did.
ONE_MOST, PAIR_MOST = {0: 0.70, 2: 1.00}, 1.10


def settles(name, base, turn, before):
    """The raw error of each light after 8 and 24 frames beside the R2 turns'."""
    good = True
    for pair in (0, 2):
        for (light, row), was in zip(left(slices(base, turn)[..., pair:pair + 2]).items(), before[pair].values()):
            shares_ = row[1] / was[1], row[3] / was[3]
            good &= max(shares_) < (ONE_MOST[pair] if "one number" in light else PAIR_MOST)
            print("    %s %-20s %s: a frame %.4f; 8 frames %.4f, blurred %.4f; 24 frames %.4f, blurred %.4f; of R2's %.2f, %.2f" %
                  ((name, light, "xyzw"[pair:pair + 2]) + tuple(row) + shares_))
    return good


def check():
    base, turn = read_tile(), read_turns()
    p = slices(base, turn)
    before = {pair: left(slices(base, R2)[..., pair:pair + 2]) for pair in (0, 2)}
    ok = report("the noise", p)
    ok = settles("the noise", base, turn, before) and ok
    white = report("planted, white noise", np.random.default_rng(1).random((SLICES, N, N, 1)))
    rising = report("planted, the slices in rising order", np.sort(p[..., :1], axis=0))
    r2 = settles("planted, R2", base, R2, before)
    ok = ok and not white and not rising and not r2
    print("PASS" if ok else "FAILED")
    return 0 if ok else 1


def make():
    k = kernel()
    with concurrent.futures.ProcessPoolExecutor(min(2 * STARTS, os.cpu_count() or 1)) as pool:
        found = list(pool.map(search, [(seed, k) for seed in range(2 * STARTS)]))
    turn = np.concatenate([np.array(min(found[half::2])[1]) for half in (0, 1)], -1)
    words = ["0x%08Xu" % sum(int(turn[t, c]) << (8 * c) for c in range(4)) for t in range(SLICES)]
    rows = ",\n".join("    " + ", ".join(words[r:r + 8]) for r in range(0, SLICES, 8))
    with open(FILL, encoding="utf-8", newline="") as f:
        fill = f.read()
    fill = re.sub(r"(kTurns\[64\] = \{\n).*?(\};)", lambda m: m.group(1) + rows + m.group(2), fill, flags=re.S)
    with open(FILL, "w", encoding="utf-8", newline="") as f:
        f.write(fill)
    return check()


if __name__ == "__main__":
    if sys.argv[1:] not in (["turns"], ["check"]):
        sys.stderr.write(__doc__ + "\n")
        sys.exit(2)
    sys.exit(make() if sys.argv[1] == "turns" else check())
