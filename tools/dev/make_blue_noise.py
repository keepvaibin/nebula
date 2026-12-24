# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The tracer's spatiotemporal blue noise: make_blue_noise.py make | check

make   makes the volume (runtime/src/render/rt/rt_blue_noise.inc), some five minutes, then checks it.
check  measures it as the passes read it (rt_noise_fill.hlsl, rt_sample.hlsli) and refuses, by the same measures, white noise, one
       tile turned by a constant each frame (what stood here before), a tile blue only as a whole, and the slices in another order.

The volume is 64 slices of 64 x 64 pixels of two numbers. In a slice they are even over the picture: as a whole, over either half of
the checkerboard, and over each one pixel in four ((x + 2 y) & 3), for that is what a pass with a ray at every second pixel or at one
in four reads of it in a frame. At a pixel they are even over its successive slices, read one by one, every second or every fourth.
Spatiotemporal blue noise is this pair of demands (Wolfe, Morrical, Akenine-Moeller, Ramamoorthi 2022, "Spatiotemporal Blue Noise
Masks"); a third is that what a running mean over time leaves is even over the picture as well, by the filter that takes it (Donnelly,
Wolfe, Buetepage, Valdes 2024, "Filter-Adapted Spatio-Temporal Sampling for Real-Time Rendering").

All three are one sum. What a filter leaves of a light's noise is, squared and on average, the sum over pairs of samples of (how much
the filter weighs both) x K(their numbers' difference), K the light's own correlation with itself moved by that much. WEIGHTS adds the
filters up; K is the mean over lights of the kinds the passes draw for (kernel()), as its waves. The two papers swap whole values, one
pair at a time; here every value moves a little down the sum's own slope, all at once (Adam), from what stood here before: one tile of
void-and-cluster noise (Ulichney 1993), turned by a constant each frame (TURNS). From white noise the sum ended 1.7 times as high.

Measured (12-24), what is left of lights the search never saw, beside the turned tile's: blurred after a mean of 8 frames 0.86 with a ray
at every pixel, 0.93 at every second, 0.97 at one in four; of 24 frames 0.93, 0.98, 1.01; a frame alone, blurred, 0.95 to 1.00; a pixel's
own mean by every second slice 0.90 to 0.97, by every fourth 0.81 to 0.86, where the turned tile was no better than white noise; by every
slice, never blurred, 1.01 after 8 frames and 1.05 after 24, for the turned tile gave each pixel the one best order there is. With half
the slices a pixel's 24 frames left 1.22."""
import concurrent.futures
import os
import re
import sys

import numpy as np

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
VOLUME = os.path.join(ROOT, "runtime", "src", "render", "rt", "rt_blue_noise.inc")
FILL = os.path.join(ROOT, "runtime", "shaders", "rt", "rt_noise_fill.hlsl")
N, SLICES = 64, 64
STEPS, RATE, WAVES = 160, 0.004, 10
WEIGHTS = {"whole": 1.0, "halves": 0.7, "quarters": 0.5, "every slice": 4.0, "every second": 0.4, "every fourth": 0.2,
           "mean, whole": 3.0, "mean, parts": 1.5}
# The turned tile's turns: a slice's two, x in the low byte (found 12-21, one slice's at a time, by the sum below over time alone).
TURNS = [
    0x0F05, 0x8AC4, 0x2871, 0xBF5C, 0x4EF9, 0xE5E0, 0x7299, 0xFA4D, 0x9821, 0x1CB9, 0xAC7F, 0x403C, 0xD010, 0x63D2, 0x0886, 0x8855,
    0x2FEA, 0xC2AB, 0x536A, 0xE635, 0x7802, 0xF9C3, 0x9B93, 0x2129, 0xB3F5, 0x44B1, 0xDA73, 0x6C46, 0x040A, 0x8FD9, 0x248D, 0xB661,
    0x4816, 0xD5CD, 0x669C, 0xF552, 0x872F, 0x13E4, 0xA8B5, 0x3567, 0xC723, 0x5AEE, 0xEBA5, 0x7B79, 0x173A, 0x9EFF, 0x39D3, 0xCA8C,
    0x5959, 0xEF09, 0x80BC, 0x0C7E, 0xA34B, 0x2A1F, 0xBEDE, 0x4DA9, 0xE041, 0x71F3, 0x00CA, 0x926B, 0x3790, 0xB114, 0x6033, 0xD8A1]
Y, X = np.meshgrid(np.arange(N), np.arange(N), indexing="ij")
HALVES = [(X + Y) % 2 == p for p in range(2)]
QUARTERS = [(X + 2 * Y) % 4 == p for p in range(4)]


def round_(n):
    """How far each of n places round a circle is from the first."""
    return np.minimum(np.arange(n), n - np.arange(n)).astype(float)


APART = round_(N)[:, None] ** 2 + round_(N)[None] ** 2


def near(sigma):
    """How two pixels go together in the whole, in a half and in a quarter: a part's pixels lie further apart by the root of its share."""
    return [np.exp(-APART / (2.0 * share * sigma ** 2)) * part for share, part in ((1, 1.0), (2, HALVES[0]), (4, QUARTERS[0]))]


# ---- The start: one tile, turned.
def void_and_cluster(seed, half=0.5, quarter=0.25):
    """A tile of one number, 0 to 1: Ulichney's, two values repelling each other as members of the whole, of a half and of a quarter."""
    whole, halves, quarters = near(1.9)
    k, size = whole + half * halves + quarter * quarters, N * N
    first = size // 10
    on = np.zeros(size, bool)
    on[np.random.default_rng(seed).permutation(size)[:first]] = True

    def about(i):
        return np.roll(k, (i // N, i % N), (0, 1)).ravel()

    energy = sum(about(i) for i in np.flatnonzero(on))

    def take():
        i = int(np.argmax(np.where(on, energy, -np.inf)))
        on[i] = False
        return i, energy - about(i)

    def give():
        i = int(np.argmin(np.where(on, np.inf, energy)))
        on[i] = True
        return i, energy + about(i)

    taken, given = 0, -1
    while taken != given:
        taken, energy = take()
        given, energy = give()
    rank, on_first, energy_first = np.zeros(size, np.int64), on.copy(), energy.copy()
    for r in range(first - 1, -1, -1):
        i, energy = take()
        rank[i] = r
    on, energy = on_first, energy_first
    for r in range(first, size):
        i, energy = give()
        rank[i] = r
    return (rank.reshape(N, N) + 0.5) / size


def turned(half=0.5, quarter=0.25):
    """One tile of two numbers, turned each slice: the noise before this one."""
    tile = np.stack([void_and_cluster(seed, half, quarter) for seed in (1, 2)], -1)
    turn = np.array([[w & 255, w >> 8] for w in TURNS]) / 256.0
    return (tile[None] + turn[:, None, None]) % 1.0


# ---- The sum and its slope.
def lights(rng, count):
    """Lights over a pair of numbers, by turns: a step in the first, in the second, a step, a slope and a lamp over the cosine's disc, a lobe."""
    def one(kind, turn, at, size):
        def light(u, v):
            r, phi = np.sqrt(u), 2.0 * np.pi * v
            x, y, cx, cy = r * np.cos(phi), r * np.sin(phi), np.sqrt(at) * np.cos(turn), np.sqrt(at) * np.sin(turn)
            across, off = x * np.cos(turn) + y * np.sin(turn), (x - cx) ** 2 + (y - cy) ** 2
            return ((u < 0.05 + 0.9 * at) if kind == 0 else (v < 0.05 + 0.9 * at) if kind == 1 else (across > at * 1.4 - 0.7) if kind == 2 else
                    np.maximum(across, 0.0) if kind == 3 else (off < 0.02 + 0.2 * size) if kind == 4 else np.exp(-off * 6.0)).astype(float)
        return light
    return [one(i % 6, rng.random() * 2.0 * np.pi, rng.random(), rng.random()) for i in range(count)]


def kernel():
    """K's waves up to WAVES a turn: their weights and how often they go round in either number."""
    g = (np.arange(256) + 0.5) / 256.0
    u, v = np.meshgrid(g, g)
    k = np.zeros((256, 256))
    for i, light in enumerate(lights(np.random.default_rng(7), 288)):
        f = light(u, v)
        power = np.abs(np.fft.fft2(f - f.mean())) ** 2
        k += (0.4, 0.4, 1.0, 0.7, 1.0, 0.7)[i % 6] * power / max(power.sum(), 1e-9)
    ways = [(x, y) for y in range(WAVES + 1) for x in range(-WAVES, WAVES + 1) if (y > 0 or x > 0) and x * x + y * y <= WAVES * WAVES]
    return [(2.0 * k[y % 256, x % 256] / k.sum(), x, y) for x, y in ways]


def weighed():
    """How much the filters of WEIGHTS weigh two samples both, by how far apart they are: [slice][y][x]."""
    apart = round_(SLICES)

    def running(step):
        return sum(0.5 * np.where(apart % step == 0, (1.0 - 1.0 / frames) ** (apart / step), 0.0) for frames in (8, 24))

    whole, halves, quarters = near(2.1)
    space = WEIGHTS["whole"] * whole + WEIGHTS["halves"] * halves + WEIGHTS["quarters"] * quarters
    both = WEIGHTS["mean, whole"] * whole + WEIGHTS["mean, parts"] * 0.5 * (halves + quarters)
    out = running(1)[:, None, None] * both
    out[0] += space
    out[:, 0, 0] += WEIGHTS["every slice"] * running(1) + WEIGHTS["every second"] * running(2) + WEIGHTS["every fourth"] * running(4)
    return out


def settle(p):
    """The values moved down the sum's slope."""
    spectrum, waves, p = np.fft.fftn(weighed()).real.astype(np.float32), kernel(), p.astype(np.float32)
    threads = min(12, max(1, (os.cpu_count() or 2) // 2))

    def share(some):
        slope, total = np.zeros_like(p), 0.0
        for weight, x, y in some:
            turn = np.float32(2.0 * np.pi) * (p[..., 0] * x + p[..., 1] * y)
            e = np.cos(turn) + 1j * np.sin(turn)
            c = e.conj() * np.fft.ifftn(np.fft.fftn(e) * spectrum)
            total += weight * float(c.real.sum())
            s = np.float32(4.0 * np.pi * weight) * c.imag
            slope[..., 0] += x * s
            slope[..., 1] += y * s
        return slope, total

    first, second = np.zeros_like(p), np.zeros_like(p)
    with concurrent.futures.ThreadPoolExecutor(threads) as pool:
        for n in range(STEPS):
            parts = list(pool.map(share, [waves[t::threads] for t in range(threads)]))
            slope = sum(part[0] for part in parts)
            if n % 20 == 0:
                print("  step %3d: %.4f" % (n, sum(part[1] for part in parts) / p[..., 0].size), flush=True)
            first, second = 0.9 * first + 0.1 * slope, 0.99 * second + 0.01 * slope * slope
            rate = RATE * 0.5 * (1.0 + np.cos(np.pi * n / STEPS))
            p = (p - rate * (first / (1.0 - 0.9 ** (n + 1))) / (np.sqrt(second / (1.0 - 0.99 ** (n + 1))) + 1e-9)) % 1.0
    return p


def as_bytes(p):
    """Each number's rank in its slice, so that a slice holds every byte equally often."""
    order = np.argsort(np.moveaxis(p, -1, 1).reshape(SLICES, 2, N * N), axis=-1, kind="stable")
    rank = np.empty_like(order)
    np.put_along_axis(rank, order, np.broadcast_to(np.arange(N * N), order.shape), -1)
    return np.moveaxis((rank * 256 // (N * N)).reshape(SLICES, 2, N, N), 1, -1).astype(np.uint8)


# ---- The file, and what the passes read.
def make():
    data = as_bytes(settle(turned())).tobytes()
    words = np.frombuffer(data, "<u8")
    rows = "".join("    " + ",".join("0x%XULL" % w for w in words[r:r + 8]) + ",\n" for r in range(0, words.size, 8))
    with open(VOLUME, "w", encoding="utf-8", newline="") as f:
        f.write("""// SPDX-FileCopyrightText: 2026 keepvaibin
// SPDX-License-Identifier: GPL-3.0-only
// Generated; do not edit. The samples' noise (tools/dev/make_blue_noise.py makes and checks it; rt_noise_fill.hlsl lays it out): %d slices of %d x %d pixels of
// two numbers, a byte each, x before y before slice, the first in the lowest byte. Blue over the picture in every slice, even over a pixel's successive ones.
inline constexpr std::uint64_t kRtBlueNoise[%du * %du * %du / 4u] = {
%s};
""" % (SLICES, N, N, SLICES, N, N, rows))
    return check()


def read():
    """The slices as rt_noise_fill.hlsl lays them out, one of their four copies: [slice][y][x][xy, zw]."""
    text = open(VOLUME, encoding="utf-8").read()
    words = np.array([int(w, 16) for w in re.findall(r"0x([0-9A-F]+)ULL", text)], "<u8")
    assert words.size == SLICES * N * N // 4, "the volume's bytes"
    p = (np.frombuffer(words.tobytes(), np.uint8).reshape(SLICES, N, N, 2) + 0.5) / 256.0
    fill = open(FILL, encoding="utf-8").read()
    x, y, slice_ = map(int, re.search(r"kSecondAt = uint3\((\d+)u, (\d+)u, (\d+)u\)", fill).groups())
    return np.concatenate([p, np.roll(p, (-slice_, -y, -x), (0, 1, 2))], -1)


# ---- The measures.
def blur(e, part, sigma):
    """A picture of the pixels of `part` alone, blurred."""
    g = np.exp(-round_(N) ** 2 / (2.0 * sigma ** 2))
    f = np.fft.fft(g / g.sum()).real
    return [np.fft.ifft2(np.fft.fft2(v) * f[:, None] * f[None]).real for v in (e * part, part * 1.0)]


def left(p):
    """What is left of the noise of 24 lights the search never saw, beside each light's own spread: root mean square by measure."""
    g = (np.arange(1024) + 0.5) / 1024.0
    u, v = np.meshgrid(g, g)
    sums = {}

    def seen(e, parts, sigma):
        out = []
        for part in parts:
            over, under = blur(e, part, sigma)
            out.append(np.mean((over / under) ** 2))
        return np.mean(out)

    densities = (("a ray a pixel", [np.ones((N, N))]), ("every second pixel", HALVES), ("one in four", QUARTERS))
    for light in lights(np.random.default_rng(99), 24):
        true = light(u, v)
        e = light(p[..., 0], p[..., 1]) - true.mean()
        found = {}
        for name, parts in densities:
            found["a frame, " + name] = np.mean([seen(e[::8], parts, sigma) for sigma in (1.5, 3.0)])
        waves = np.fft.fft(e, axis=0)
        for frames in (8, 24):
            for step in (1, 2, 4):
                n = np.arange(0, 8 * SLICES, step)
                weight = np.zeros(SLICES)
                np.add.at(weight, n % SLICES, (1.0 - 1.0 / frames) ** (n / step) / frames)
                mean = np.fft.ifft(waves * np.fft.fft(weight)[:, None, None], axis=0).real
                found["a pixel's %d, slices %d apart" % (frames, step)] = np.mean(mean ** 2)
                if step == 1:
                    for name, parts in densities:
                        found["%d frames blurred, %s" % (frames, name)] = seen(mean[::8], parts, 1.5)
        for name, value in found.items():
            sums.setdefault(name, []).append(value / true.var())
    return {name: float(np.sqrt(np.mean(values))) for name, values in sums.items()}


def most(name):
    """The most a measure may leave, of what the turned tile leaves."""
    if "frames blurred" in name:
        return (0.92 if name.startswith("8") else 0.97) if "a ray a pixel" in name else 1.03
    return {"1": 1.07, "2": 1.0, "4": 0.9}[name[-7]] if name.endswith("apart") else 1.02


def judge(name, p, before):
    good, text = True, []
    for measure, value in left(p).items():
        share = value / before[measure]
        good &= share <= most(measure)
        text.append("%s %.4f (%.2f)%s" % (measure, value, share, "" if share <= most(measure) else " TOO MUCH"))
    print("%s, and beside the turned tile's:\n    %s" % (name, "\n    ".join(text)))
    return good


def apart(p):
    """How far the two pairs of a pixel, and of two uses, are from moving together: the greatest correlation of a number of one with one of the other."""
    first, second = p[..., :2] - 0.5, p[..., 2:] - 0.5
    return max(abs(float((first[..., a] * second[..., b]).mean() * 12.0)) for a in (0, 1) for b in (0, 1))


def check():
    p, tile = read(), turned()
    before = left(tile)
    ok = judge("the volume", p[..., :2], before)
    together = apart(p)
    print("the two pairs of a pixel go together by %.4f" % together)
    even = all(np.all(np.bincount((s[..., c] * 256).astype(int).ravel(), minlength=256) == N * N // 256) for s in p for c in range(4))
    print("every slice holds each byte equally often: %s" % even)
    ok = ok and together < 0.02 and even
    shuffled = p[np.random.default_rng(3).permutation(SLICES), ..., :2]
    for name, planted in (("planted, white noise", np.random.default_rng(1).random((SLICES, N, N, 2))), ("planted, the turned tile", tile),
                          ("planted, a tile blue only as a whole, turned", turned(0.0, 0.0)), ("planted, the slices in another order", shuffled)):
        refused = not judge(name, planted, before)
        print("  refused" if refused else "  NOT REFUSED")
        ok = ok and refused
    print("PASS" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    if sys.argv[1:] not in (["make"], ["check"]):
        sys.stderr.write(__doc__ + "\n")
        sys.exit(2)
    sys.exit(make() if sys.argv[1] == "make" else check())
