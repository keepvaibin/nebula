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


def mean_luminance_error_pct(test, ref):
    """|mean L(test) - mean L(ref)| as a share of mean L(ref), in percent."""
    a, b = float(luminance(test).mean()), float(luminance(ref).mean())
    return abs(a - b) / max(b, 1e-6) * 100.0


def chroma_error_pct(test, ref):
    """The largest difference of a channel's share of the light (mean channel over mean luminance), in percent: a hue
    shift with the brightness kept."""
    a = np.asarray(test, dtype=np.float64).reshape(-1, 3).mean(axis=0) / max(float(luminance(test).mean()), 1e-6)
    b = np.asarray(ref, dtype=np.float64).reshape(-1, 3).mean(axis=0) / max(float(luminance(ref).mean()), 1e-6)
    return float(np.abs(a - b).max()) * 100.0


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


def _median5(lum):
    padded = np.pad(lum, 2, mode="edge")
    h, w = lum.shape
    stack = np.stack([padded[y:y + h, x:x + w] for y in range(5) for x in range(5)])
    return np.median(stack, axis=0)


def firefly_mask(linear, ratio=4.0, least=0.5):
    """Pixels brighter than `ratio` times their 5 x 5 neighbourhood's median and by at least `least` (linear): lone
    bright pixels a denoiser left."""
    lum = luminance(linear)
    med = _median5(lum)
    return (lum > ratio * med) & (lum - med > least)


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
