"""metrics.py: the numbers rt_verify.py judges a ray-traced picture by, against its reference.

Pictures are read as linear light (Rec. 709 primaries): an 8-bit PNG or PPM is sRGB-decoded, a PFM is linear as it is
(the renderer's HDR captures). The structural figures (PSNR, SSIM) are taken on the display form (sRGB-encoded, clipped
to 0..1), as a viewer sees them; the light figures (luminance, chroma, energy, fireflies, tiles) on linear light, where
energy adds up. numpy and Pillow only.
"""
import math
import pathlib

import numpy as np

LUMA = np.array([0.2126, 0.7152, 0.0722], dtype=np.float64)
# The critical angle of water against air (n = 1.333): asin(1 / 1.333) = 48.6 degrees, the half-angle of Snell's window.
WATER_IOR = 1.333
SNELL_DEGREES = math.degrees(math.asin(1.0 / WATER_IOR))


def srgb_to_linear(v):
    v = np.asarray(v, dtype=np.float64)
    return np.where(v <= 0.04045, v / 12.92, ((v + 0.055) / 1.055) ** 2.4)


def linear_to_srgb(v):
    v = np.clip(np.asarray(v, dtype=np.float64), 0.0, 1.0)
    return np.where(v <= 0.0031308, v * 12.92, 1.055 * v ** (1.0 / 2.4) - 0.055)


def read_pfm(path):
    """A PFM (Portable Float Map): 'PF' (colour) or 'Pf' (grey), width height, scale (negative: little-endian), rows
    bottom to top."""
    data = pathlib.Path(path).read_bytes()
    parts = []
    at = 0
    while len(parts) < 4:
        while data[at:at + 1].isspace():
            at += 1
        end = at
        while not data[end:end + 1].isspace():
            end += 1
        parts.append(data[at:end].decode("ascii"))
        at = end
    at += 1  # the one white-space byte after the scale
    kind, width, height, scale = parts[0], int(parts[1]), int(parts[2]), float(parts[3])
    if kind not in ("PF", "Pf"):
        raise ValueError("%s: not a PFM (%r)" % (path, kind))
    channels = 3 if kind == "PF" else 1
    pixels = np.frombuffer(data, dtype="<f4" if scale < 0 else ">f4", count=width * height * channels, offset=at)
    pixels = pixels.reshape(height, width, channels)[::-1].astype(np.float64)
    return np.repeat(pixels, 3, axis=2) if channels == 1 else pixels


def write_pfm(path, linear):
    linear = np.asarray(linear, dtype="<f4")
    height, width = linear.shape[:2]
    with open(path, "wb") as f:
        f.write(b"PF\n%d %d\n-1.0\n" % (width, height))
        f.write(np.ascontiguousarray(linear[::-1]).tobytes())


def read_linear(path):
    """A picture as linear RGB, float64, height x width x 3."""
    path = pathlib.Path(path)
    if path.suffix.lower() == ".pfm":
        return read_pfm(path)
    from PIL import Image
    with Image.open(path) as im:
        return srgb_to_linear(np.asarray(im.convert("RGB"), dtype=np.float64) / 255.0)


def luminance(linear):
    return np.asarray(linear, dtype=np.float64) @ LUMA


def finite(linear):
    return bool(np.isfinite(linear).all())


def psnr(test, ref):
    """Peak signal-to-noise ratio in dB of the display forms (peak 1). Identical pictures: infinity."""
    mse = float(np.mean((linear_to_srgb(test) - linear_to_srgb(ref)) ** 2))
    return math.inf if mse == 0.0 else 10.0 * math.log10(1.0 / mse)


def _blur(img, taps):
    """A separable convolution of a 2-D array with a 1-D kernel, edges repeated."""
    r = len(taps) // 2
    padded = np.pad(img, ((r, r), (0, 0)), mode="edge")
    out = sum(t * padded[i:i + img.shape[0]] for i, t in enumerate(taps))
    padded = np.pad(out, ((0, 0), (r, r)), mode="edge")
    return sum(t * padded[:, i:i + img.shape[1]] for i, t in enumerate(taps))


def ssim(test, ref):
    """Structural similarity (Wang et al. 2004) of the display forms' luminance: an 11-tap Gaussian window of sigma 1.5,
    K1 0.01, K2 0.03, peak 1; the mean of the map."""
    x = luminance(linear_to_srgb(test))
    y = luminance(linear_to_srgb(ref))
    k = np.exp(-0.5 * (np.arange(11) - 5) ** 2 / 1.5 ** 2)
    k /= k.sum()
    mx, my = _blur(x, k), _blur(y, k)
    sxx = _blur(x * x, k) - mx * mx
    syy = _blur(y * y, k) - my * my
    sxy = _blur(x * y, k) - mx * my
    c1, c2 = 0.01 ** 2, 0.03 ** 2
    m = ((2 * mx * my + c1) * (2 * sxy + c2)) / ((mx * mx + my * my + c1) * (sxx + syy + c2))
    return float(m.mean())


def halved(linear):
    """Every two by two pixels as one: a picture at half the size, its light kept."""
    h, w = linear.shape[0] // 2, linear.shape[1] // 2
    return linear[:h * 2, :w * 2].reshape(h, 2, w, 2, -1).mean((1, 3))


def detail_kept(test, ref):
    """How much of the reference's detail the picture shows: what is left of each display form's luminance once a Gaussian of
    sigma 1.5 is taken off, the test's fitted on the reference's. 1: all of it; 0: none, or other detail than the reference's.
    Noise of the picture's own adds nothing, and a blur cannot hide in it as it does in SSIM over smooth surfaces."""
    k = np.exp(-0.5 * (np.arange(11) - 5) ** 2 / 1.5 ** 2)
    k /= k.sum()
    a, b = (x - _blur(x, k) for x in (luminance(linear_to_srgb(test)), luminance(linear_to_srgb(ref))))
    return float((a * b).sum() / max(float((b * b).sum()), 1e-9))


def mean_luminance_error_pct(test, ref):
    """|mean L(test) - mean L(ref)| as a share of mean L(ref), in percent."""
    a, b = float(luminance(test).mean()), float(luminance(ref).mean())
    return abs(a - b) / max(b, 1e-6) * 100.0


def chroma_error_pct(test, ref):
    """The largest difference of a channel's share of the light (mean channel over mean luminance), in percent: a hue
    shift with the brightness kept."""
    return float(np.abs(channel_shares(test) - channel_shares(ref)).max()) * 100.0


def channel_shares(linear):
    """Each channel's mean over the picture's mean luminance: the hue with the brightness divided out (the figure
    chroma_error_pct compares)."""
    return np.asarray(linear, dtype=np.float64).reshape(-1, 3).mean(axis=0) / max(float(luminance(linear).mean()), 1e-6)


def energy_ratio(test, ref):
    """The picture's total light against the reference's (1: conserved)."""
    return float(luminance(test).sum()) / max(float(luminance(ref).sum()), 1e-9)


def worst_tile_error_pct(test, ref, tiles=8, floor=0.02):
    """The largest luminance error of a tile of a tiles x tiles grid, against the tile's reference light (at least
    `floor`, so a dark corner's noise does not count as a large share): light gained in one place and lost in another,
    which the whole picture's mean hides."""
    a, b = luminance(test), luminance(ref)
    h, w = b.shape
    worst = 0.0
    for ty in range(tiles):
        for tx in range(tiles):
            ys = slice(ty * h // tiles, (ty + 1) * h // tiles)
            xs = slice(tx * w // tiles, (tx + 1) * w // tiles)
            ref_mean = float(b[ys, xs].mean())
            worst = max(worst, abs(float(a[ys, xs].mean()) - ref_mean) / max(ref_mean, floor) * 100.0)
    return worst


def firefly_mask(linear, ratio=4.0, least=0.5):
    """Pixels brighter than `ratio` times their 5 x 5 neighbourhood's median and by at least `least` (linear): lone
    bright pixels a denoiser left."""
    lum = luminance(linear)
    out = np.zeros(lum.shape, dtype=bool)
    ys, xs = np.nonzero(lum > least)            # no dimmer pixel can be `least` over a median
    if len(ys):
        padded = np.pad(lum, 2, mode="edge")
        around = np.stack([padded[ys + y, xs + x] for y in range(5) for x in range(5)])
        med = np.median(around, axis=0)
        out[ys, xs] = (lum[ys, xs] > ratio * med) & (lum[ys, xs] - med > least)
    return out


def fireflies_per_million(test, ref):
    """Fireflies of the test picture that the reference has not at the same pixel, per million pixels."""
    extra = firefly_mask(test) & ~firefly_mask(ref)
    return float(extra.sum()) * 1e6 / extra.size


def snell_window_degrees(linear, fov_degrees):
    """The half-angle of the bright disc in a picture looking straight up from under water, its centre the picture's
    centre: the radius where the radial mean luminance first falls below half-way between the centre's and the rim's,
    turned into an angle through the horizontal field of view. None when the picture has no disc (the centre not
    brighter than the rim)."""
    lum = luminance(linear)
    h, w = lum.shape
    yy, xx = np.indices(lum.shape)
    radius = np.hypot(xx - (w - 1) / 2.0, yy - (h - 1) / 2.0)
    rmax = int(min(h, w) // 2)
    counts = np.bincount(radius.astype(int).ravel(), minlength=rmax + 1)[:rmax]
    sums = np.bincount(radius.astype(int).ravel(), weights=lum.ravel(), minlength=rmax + 1)[:rmax]
    profile = sums / np.maximum(counts, 1)
    inside, rim = float(profile[: max(rmax // 20, 1)].mean()), float(profile[-max(rmax // 20, 1):].mean())
    if inside <= rim * 1.2:
        return None
    half = 0.5 * (inside + rim)
    below = np.nonzero(profile < half)[0]
    if below.size == 0:
        return None
    r1 = int(below[0])
    r0 = r1 - 1
    # The crossing between the two radii, linearly.
    r = r0 + (profile[r0] - half) / (profile[r0] - profile[r1]) if r0 >= 0 and profile[r0] != profile[r1] else float(r1)
    focal = (w / 2.0) / math.tan(math.radians(fov_degrees) / 2.0)
    return math.degrees(math.atan((r + 0.5) / focal))


# --- Temporal stability (RT-ZERO-CIRCLE-SPEC 5.2 item 2) -------------------------------------------------------------

# flickppm.py scales every snapshot to this width before measuring.
FLICKER_WIDTH = 960
# The most flicker, in 8-bit luminance levels, a still camera may show: the DLSS Ray Reconstruction transformer, and the
# built-in denoiser (rt_denoiser.h BuiltInDenoiser: temporal, variance, a-trous).
FLICKER_LIMITS = {"rr": 0.35, "builtin": 0.65}
# After a camera cut the picture's state is "settled" at the mean of the last SETTLE_FRAMES frames of the sequence.
SETTLE_FRAMES = 8
# A frame swings when its mean luminance is more than 1 % of the settled one off, or its chroma (channel_shares) more than
# 0.5 percentage points. The mean of a frame of a million pixels with a per-pixel noise as large as the pixel itself moves by
# 0.1 %, so 1 % is ten times the measurement noise; and a step of 1 % is where the eye sees an exposure jump in a still
# scene (Weber's fraction is 1 to 2 %). A channel's share of the light moves by about its own gain error (a 1 % gain error
# on one channel moves its share by about one point), so 0.5 points is a gain error of half a percent: well over the share's
# noise (0.1 points) and an eighth of the 4 % the reference gate allows a whole picture.
SWING_LUMINANCE_PCT = 1.0
SWING_CHROMA_POINTS = 0.5


# The first frame of a new shot is a frame with no history: the same frame of the same run made with the tracer's history
# dropped at every frame (--diagnostics rt-no-history) is what it must be. The two are one computation over the same
# inputs, so they match to the pixel; FRESH_LEVELS leaves room for an 8-bit rounding on a step's edge, FRESH_PPM for a
# float sum whose order the GPU does not fix. A history kept across the cut shows the old shot's light: hundreds to
# thousands of pixels a million at the in-play cuts of stops 04 and 07 (tools/rt_verify/capture.py).
FRESH_LEVELS = 8
FRESH_PPM = 20.0


def fresh_mismatch_ppm(test, fresh, levels=FRESH_LEVELS):
    """Pixels a million whose 8-bit sRGB value is, in any channel, more than `levels` off the history-free frame's."""
    off = (np.abs(display8(test).astype(np.int16) - display8(fresh).astype(np.int16)) > levels).any(axis=-1)
    return float(off.sum()) * 1e6 / off.size


def display8(linear):
    """Linear light as 8-bit sRGB, clipped to 0..1 and rounded (a pixel that is not a number becomes 0)."""
    return np.rint(linear_to_srgb(np.nan_to_num(linear, nan=0.0)) * 255.0).astype(np.uint8)


def read_display8(path):
    """A picture as the 8-bit sRGB form a present snapshot (flickppm.py's input) has, height x width x 3 uint8. A PNG or
    PPM is read as it is; a PFM is sRGB-encoded, clipped to 0..1 and rounded."""
    path = pathlib.Path(path)
    if path.suffix.lower() == ".pfm":
        return display8(read_pfm(path))
    from PIL import Image
    with Image.open(path) as im:
        return np.asarray(im.convert("RGB"), dtype=np.uint8)


def flicker_levels(frames8, width=FLICKER_WIDTH):
    """The mean temporal flicker of consecutive 8-bit frames, in luminance levels out of 255, the way tools/rt-eval/
    flickppm.py measures it: every frame scaled to `width` (bilinear), luminance 0.2126 R + 0.7152 G + 0.0722 B of the
    8-bit values (float32), per pixel |f(t) - (f(t-1) + f(t+1)) / 2| (the part of a change that reverses within one frame;
    steady motion cancels), the mean over the frames, then over the picture. At least 3 frames."""
    from PIL import Image
    if len(frames8) < 3:
        raise ValueError("flicker needs 3 frames at least, got %d" % len(frames8))
    lums = []
    for fr in frames8:
        im = Image.fromarray(np.ascontiguousarray(fr, dtype=np.uint8))
        h = int(im.height * width / im.width)
        a = np.asarray(im.resize((width, h), Image.BILINEAR), dtype=np.float32)
        lums.append(0.2126 * a[..., 0] + 0.7152 * a[..., 1] + 0.0722 * a[..., 2])
    f = np.stack(lums)
    flick = np.abs(f[1:-1] - 0.5 * (f[:-2] + f[2:]))
    return float(flick.mean(axis=0).mean())


def frame_stats(linear):
    """What the cut gate keeps of a frame: (mean luminance, channel shares)."""
    return float(luminance(linear).mean()), channel_shares(linear)


def swing(stats, cut, settle=SETTLE_FRAMES, luminance_pct=SWING_LUMINANCE_PCT, chroma_points=SWING_CHROMA_POINTS):
    """The frames from `cut` on (the first frame of the new shot, counted from 0) whose exposure or colour is not the
    settled one. `stats` is frame_stats of every frame in order. The settled value is the mean of the last `settle` frames.
    Returns {"frames": [indices that swing], "settled_luminance", "luminance_pct_max", "chroma_points_max"}; the maxima are
    over the frames from the cut on."""
    if not 1 <= cut < len(stats) or len(stats) - cut < settle:
        raise ValueError("a cut at %d of %d frames leaves fewer than %d frames to settle" % (cut, len(stats), settle))
    lum = np.array([s[0] for s in stats])
    shares = np.array([s[1] for s in stats])
    settled_lum = float(lum[-settle:].mean())
    settled_shares = shares[-settle:].mean(axis=0)
    lum_dev = np.abs(lum - settled_lum) / max(settled_lum, 1e-6) * 100.0
    chroma_dev = np.abs(shares - settled_shares).max(axis=1) * 100.0
    after = np.arange(len(stats)) >= cut
    bad = after & ((lum_dev > luminance_pct) | (chroma_dev > chroma_points))
    return {
        "frames": [int(i) for i in np.nonzero(bad)[0]],
        "settled_luminance": settled_lum,
        "luminance_pct_max": float(lum_dev[after].max()),
        "chroma_points_max": float(chroma_dev[after].max()),
    }


# What a traced picture is held to against its reference (rt_verify.py's stops, shimmer_judge.py's places): energy and hue, what
# a viewer sees, lone bright pixels, and light gained in one place and lost in another.
LIMITS = (
    ("luminance_pct", 5.0, "most"),
    ("chroma_pct", 4.0, "most"),
    ("ssim", 0.85, "least"),
    ("psnr_db", 28.0, "least"),
    ("fireflies_ppm", 20.0, "most"),
    ("tile_pct", 15.0, "most"),
    ("energy_low", 0.95, "least"),
    ("energy_high", 1.05, "most"),
    ("detail", 0.82, "least"),
)
# Detail is judged at half the size: at the whole size a picture drawn smaller and reconstructed keeps .67 of it, at half .92,
# drawn whole .94, and either one blurred by one pixel .70 (the Observatory's rings, 4,096 paths a pixel). The limit is the
# middle. A moving picture is half a step off its reference's place at most: .79, blurred .62.
DETAIL_MOVING = 0.70


def figures(test, ref):
    ratio = energy_ratio(test, ref)
    return {
        "luminance_pct": mean_luminance_error_pct(test, ref),
        "chroma_pct": chroma_error_pct(test, ref),
        "ssim": ssim(test, ref),
        "psnr_db": psnr(test, ref),
        "fireflies_ppm": fireflies_per_million(test, ref),
        "tile_pct": worst_tile_error_pct(test, ref),
        "energy_low": ratio,
        "energy_high": ratio,
        "detail": detail_kept(halved(test), halved(ref)),
    }


def light_figures(test, ref):
    """The figures of light and hue alone: cheap enough for every frame of a run."""
    ratio = energy_ratio(test, ref)
    return {"luminance_pct": mean_luminance_error_pct(test, ref), "chroma_pct": chroma_error_pct(test, ref),
            "tile_pct": worst_tile_error_pct(test, ref), "energy_low": ratio, "energy_high": ratio}


def over_limits(found, moving=False):
    """What of `found` is outside its limit, in words."""
    out = []
    for name, bound, kind in LIMITS:
        if name not in found:
            continue
        if name == "detail" and moving:
            bound = DETAIL_MOVING
        value = found[name]
        if not (value <= bound if kind == "most" else value >= bound):
            out.append("%s %.4g %s %.4g" % (name, value, "over" if kind == "most" else "under", bound))
    return out
