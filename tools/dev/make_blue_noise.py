# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The tracer's spatiotemporal blue noise: make_blue_noise.py turns | check

turns  searches the 64 slices' turns and writes them into runtime/shaders/rt/rt_noise_fill.hlsl (kTurns), then checks.
check  measures the 64 slices as rt_noise_fill.hlsl builds them against what they must hold, and refuses white noise and the
       same slices in rising order by the same measure (the planted faults).

A slice is the tile (runtime/src/render/rt/rt_blue_noise.inc: four void-and-cluster runs) plus its turn, on the circle of 256, for
two pairs of numbers (xy, zw). Its blue holds in every slice; what a running mean over time leaves is the turns' to settle. Over a
tile whose pairs are even that error is, exactly, the sum over pairs of frames of (how much the mean weighs both) x K(the turns'
difference), K the light's own correlation with itself moved by that much. K here is the mean over lights of the kinds the passes
draw for (kinds()): a step in one number, a step, a slope and a lamp over the cosine's disc, a lobe. The turns are each number's
every 64th once, in the order that is least by running means of 4, 8 and 24 frames, the circle closed: slice 63 is followed by
slice 0. check's lights are other ones than the search's.

Beside it (12-21): the R2 turns before this left twice the error in one number (its x turns by 0.755, near three quarters) and
from 5 % more to 15 % less in a pair; a
volume of void-and-cluster noise for each number, blue over space and time by construction, 1.2 to 1.9 times the error in a pair,
at 16 times the bytes."""
import concurrent.futures
import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
TILE = os.path.join(ROOT, "runtime", "src", "render", "rt", "rt_blue_noise.inc")
FILL = os.path.join(ROOT, "runtime", "shaders", "rt", "rt_noise_fill.hlsl")
N, SLICES = 128, 64
STARTS, TRIES = 24, 120000


def kinds():
    """K by the difference of two turns in 64ths, [y][x], 1 at none: each kind's mean over 48 lights drawn at random."""
    rng = np.random.default_rng(7)
    g = (np.arange(256) + 0.5) / 256.0
    u, v = np.meshgrid(g, g)
    r, phi = np.sqrt(u), 2.0 * np.pi * v
    x, y = r * np.cos(phi), r * np.sin(phi)
    whole = np.zeros((256, 256))
    for kind, weight in enumerate((0.5, 0.5, 1.0, 0.7, 1.0, 0.7)):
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
    return (whole / whole[0, 0])[::4, ::4]


def search(job):
    """One pair's turns from one start (annealed swaps of one number of two slices): what they leave, and they."""
    seed, k = job
    rng = np.random.default_rng(seed)
    k = k.ravel()
    gap = np.arange(SLICES)
    gap = np.minimum(gap, SLICES - gap)
    weigh = sum((1.0 - a) ** gap * a for a in (1 / 4, 1 / 8, 1 / 24))
    weigh[0] = 0.0
    weigh = weigh[(np.arange(SLICES)[:, None] - np.arange(SLICES)[None]) % SLICES]
    p = np.stack([rng.permutation(SLICES), rng.permutation(SLICES)])
    pick, chance = rng.integers(0, SLICES, (TRIES, 2)), rng.random(TRIES)

    def share(at):
        d = (p[:, at, None] - p) & 63
        return float((k[d[1] * SLICES + d[0]] * weigh[at]).sum())

    heat, cool = 0.1, (0.0002 / 0.1) ** (1.0 / TRIES)
    for t in range(TRIES):
        i, j = pick[t]
        if i != j:
            axis = t & 1
            before = share(i) + share(j)
            p[axis, i], p[axis, j] = p[axis, j], p[axis, i]
            change = share(i) + share(j) - before
            if change > 0.0 and chance[t] >= np.exp(-change / heat):
                p[axis, i], p[axis, j] = p[axis, j], p[axis, i]
        heat *= cool
    return sum(share(t) for t in range(SLICES)), (p.T * 4).tolist()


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


SPACE_MOST, TIME_MOST = 0.12, 0.40


def check():
    base, turn = read_tile(), read_turns()
    p = slices(base, turn)
    even = all(sorted(turn[:, c]) == list(range(0, 256, 4)) for c in range(4))
    print("each number takes every 64th once over the slices: %s" % ("yes" if even else "NO"))
    ok = report("the noise", p) and even
    for pair in (0, 2):
        for name, row in left(p[..., pair:pair + 2]).items():
            print("    %-20s %s: a frame %.4f; 8 frames %.4f, blurred %.4f; 24 frames %.4f, blurred %.4f" % ((name, "xyzw"[pair:pair + 2]) + tuple(row)))
    white = report("planted, white noise", np.random.default_rng(1).random((SLICES, N, N, 1)))
    rising = report("planted, the slices in rising order", np.sort(p[..., :1], axis=0))
    ok = ok and not white and not rising
    print("PASS" if ok else "FAILED")
    return 0 if ok else 1


def make():
    with concurrent.futures.ProcessPoolExecutor(min(12, os.cpu_count() or 1)) as pool:
        k = kinds()
        found = sorted(pool.map(search, [(seed, k) for seed in range(STARTS)]))
    turn = np.concatenate([np.array(found[0][1]), np.array(found[1][1])], -1)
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
