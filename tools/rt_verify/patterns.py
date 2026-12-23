"""patterns.py: whether a picture shows a pattern of single pixels where the picture itself is smooth: a dither, a stipple, a
checkerboard.

Usage: patterns.py PICTURE.png... [--all] (exit 1 where one shows a pattern, or has too little smooth ground to say; --all names every
picture's numbers)

The picture is read in tiles of 32 by 32 pixels. Only a tile whose ground is smooth is judged: its 16 blocks of 8 by 8
pixels have nearly one mean. There a rendered picture's detail falls off towards single pixels (a texture is filtered, an edge
is resolved), and what is drawn by chance or by a matrix does the opposite. Two tests, on each channel's power spectrum:

  stipple: more power a frequency at periods of 3 pixels and under than at 4.5 to 10, and more than BLUE_LEVELS of the display's 255.
      Blue noise, a checkerboard, a half of the pixels left out for a frame, one at 2/3 of the picture's size.
  lattice: power at exactly the periods 2 and 4 pixels, LATTICE_OVER times what stands beside them, and more than
      LATTICE_LEVELS. A Bayer matrix of 2 or 4, an interleaved pattern of 4 by 4 left in.

The last write into 8 bits rounds by a noise of one level (post_process.hlsl TriangularNoise): white, 0.5 levels, which
both tests stand clear of: a gradient without it has steps. A picture fails where MOST tiles of it, together, show one of the
two. numpy and Pillow only.
"""
import pathlib
import sys

import numpy as np

N = 32
FLAT = 12.0  # the range of a tile's block means, of 255
BLUE_LEVELS, BLUE_OVER = 1.0, 1.6
LATTICE_LEVELS, LATTICE_OVER = 0.6, 6.0
MOST = 6
LEAST_TILES = 20  # with fewer smooth tiles a picture is not judged, and that is no pass

_window = np.hanning(N + 1)[:N]
_window = np.outer(_window, _window)
_window /= np.sqrt((_window ** 2).sum())  # white noise of deviation s has a mean power of s * s a bin
_k = np.minimum(np.arange(N), N - np.arange(N))
_radius = np.hypot(*np.meshgrid(_k, _k))
_fine = _radius >= 10.6  # periods of 3 pixels and under
_broad = (_radius >= 3.2) & (_radius <= 7.1)  # periods of 10 to 4.5
_beats = [(y, x) for y in (0, 8, 16) for x in (0, 8, 16, 24) if (x or y) and (y, x) not in ((0, 24), (16, 24))]


def tiles(picture):
    """The smooth tiles of an 8-bit picture (rows, columns, 3), and where each stands (its left and top pixel)."""
    h, w = (n - n % N for n in picture.shape[:2])
    t = picture[:h, :w].reshape(h // N, N, w // N, N, 3).transpose(0, 2, 4, 1, 3).astype(np.float32)
    means = t.reshape(*t.shape[:3], 4, 8, 4, 8).mean((4, 6)).reshape(*t.shape[:3], 16)
    level = means.mean(-1)
    smooth = ((means.max(-1) - means.min(-1)).max(-1) <= FLAT) & (level.max(-1) >= 4.0) & (level.min(-1) <= 251.0)
    at = np.argwhere(smooth)[:, ::-1] * N
    return t[smooth], at


def judge(picture):
    """What a picture shows: tiles, stippled, lattice (counts), fine (the median tile's deviation at 3 pixels and under, in
    levels), at (the worst tile of each kind: x, y, levels)."""
    t, at = tiles(np.asarray(picture)[..., :3])
    out = {"tiles": len(t), "stippled": 0, "lattice": 0, "fine": 0.0, "at": {}}
    if not len(t):
        return out
    # A tile's own slope is no pattern: its plane goes first.
    ramp = (np.arange(N) - (N - 1) / 2) / ((N * N - 1) / 12.0) / N
    t = t - t.mean((-1, -2), keepdims=True)
    t = t - (t.mean(-2) * ramp * N).sum(-1)[..., None, None] * (np.arange(N) - (N - 1) / 2)[None, None, None, :]
    t = t - (t.mean(-1) * ramp * N).sum(-1)[..., None, None] * (np.arange(N) - (N - 1) / 2)[None, None, :, None]
    power = np.abs(np.fft.fft2(t * _window)) ** 2  # tile, channel, ky, kx
    fine, broad = power[..., _fine].mean(-1), power[..., _broad].mean(-1)
    stipple = np.where(fine > BLUE_OVER * (broad + 0.05), np.sqrt(fine), 0.0).max(-1)
    beat = np.zeros(len(t), np.float32)
    for y, x in _beats:
        beside = np.max([power[..., (y + j) % N, (x + i) % N] for j in range(-3, 4) for i in range(-3, 4) if max(abs(i), abs(j)) == 3], 0)
        own = power[..., y, x]
        # A wave of amplitude a has a power of a * a * sum(window)^2 / 4 in its bin (half of it at period 2 stands alone).
        amplitude = np.sqrt(own) * (1.0 if (y, x) in ((0, 16), (16, 0), (16, 16)) else 2.0) / _window.sum()
        beat = np.maximum(beat, np.where(own > LATTICE_OVER * (beside + 0.05), amplitude, 0.0).max(-1))
    out["fine"] = float(np.sqrt(np.median(fine.max(-1))))
    for name, value, least in (("stippled", stipple, BLUE_LEVELS), ("lattice", beat, LATTICE_LEVELS)):
        out[name] = int((value >= least).sum())
        worst = int(np.argmax(value))
        out["at"][name] = (int(at[worst][0]), int(at[worst][1]), round(float(value[worst]), 2))
    return out


def shows(found):
    """The kinds a picture fails by: none where it is clean."""
    return [name for name in ("stippled", "lattice") if found[name] >= MOST]


def read(path):
    from PIL import Image
    return np.asarray(Image.open(path).convert("RGB"))


def main(arguments):
    pictures = [a for a in arguments if not a.startswith("--")]
    if not pictures:
        print(__doc__)
        return 2
    bad = 0
    for path in pictures:
        found = judge(read(path))
        kinds = shows(found)
        judged = found["tiles"] >= LEAST_TILES
        bad += bool(kinds) or not judged
        if kinds or not judged or "--all" in arguments:
            print("%s %s: %d smooth tiles, %d stippled, %d in a lattice, single pixels %.2f levels, worst %s" % (
                "PATTERN" if kinds else "clean  " if judged else "NOT JUDGED", pathlib.Path(path).name, found["tiles"], found["stippled"], found["lattice"], found["fine"], found["at"]))
    print("%d of %d pictures show a pattern or cannot be judged" % (bad, len(pictures)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
