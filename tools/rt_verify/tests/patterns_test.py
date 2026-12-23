"""patterns_test.py: patterns.py refuses each pattern a renderer or a picture could bring back (a stipple, a checkerboard, a
Bayer matrix, half of the pixels left out at the picture's size and under an upscaler's), and passes what is no pattern: a dark sky's
ramp rounded by the last write's noise, a floor, grass, bricks, edges.

    python -X utf8 -I tools/rt_verify/tests/patterns_test.py      (pytest collects it too)
"""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

import numpy as np

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import patterns  # noqa: E402

W, H = 640, 384
Y, X = np.mgrid[0:H, 0:W].astype(np.float64)


def written(picture, seed=1):
    """As the renderer writes it: rounded to 8 bits by a triangular noise of a level either way."""
    r = np.random.default_rng(seed)
    noise = r.random(picture.shape) + r.random(picture.shape) - 1.0
    return np.clip(np.round(picture + noise), 0, 255).astype(np.uint8)


def flat(*colour):
    return np.broadcast_to(np.array(colour, np.float64), (H, W, 3)).copy()


def smoothed(noise, times):
    for _ in range(times):
        noise = (np.roll(noise, 1, 0) + noise * 2 + np.roll(noise, -1, 0)) / 4
        noise = (np.roll(noise, 1, 1) + noise * 2 + np.roll(noise, -1, 1)) / 4
    return noise


def resized(picture, share):
    """A render of `share` of the picture's size, enlarged between its pixels."""
    y, x = (np.arange(H) + 0.5) * share - 0.5, (np.arange(W) + 0.5) * share - 0.5
    y0, x0 = np.floor(y).astype(int), np.floor(x).astype(int)
    fy, fx = (y - y0)[:, None, None], (x - x0)[None, :, None]
    at = lambda j, i: picture[np.clip(j, 0, H - 1)][:, np.clip(i, 0, W - 1)]
    return (at(y0, x0) * (1 - fx) + at(y0, x0 + 1) * fx) * (1 - fy) + (at(y0 + 1, x0) * (1 - fx) + at(y0 + 1, x0 + 1) * fx) * fy


BAYER4 = np.array([[0, 8, 2, 10], [12, 4, 14, 6], [3, 11, 1, 9], [15, 7, 13, 5]]) / 16.0 - 7.5 / 16.0
FLOOR = flat(60, 96, 150)


class Patterns(unittest.TestCase):
    def refuses(self, picture, *kinds):
        found = patterns.judge(written(picture))
        self.assertTrue(set(kinds) & set(patterns.shows(found)), found)

    def passes(self, picture, already=False):
        found = patterns.judge(picture if already else written(picture))
        self.assertEqual(patterns.shows(found), [], found)
        self.assertGreater(found["tiles"], 40, "too little of it is smooth: nothing was judged")

    def test_a_checkerboard(self):
        self.refuses(FLOOR + (((X + Y) % 2) * 5.0)[..., None], "stippled", "lattice")

    def test_two_halves_that_differ_here_and_there(self):
        # Two frames' halves side by side, by as much as the light changed between them.
        change = smoothed(np.random.default_rng(3).random((H, W)), 24)
        change = (change - change.mean()) / change.std() * 4.0
        self.refuses(FLOOR + (((X + Y) % 2 - 0.5) * change)[..., None], "stippled")

    def test_half_the_pixels_under_an_upscaler(self):
        self.refuses(resized(FLOOR + (((X + Y) % 2) * 14.0)[..., None], 0.77), "stippled")

    def test_a_fade_by_a_stipple(self):
        # A small far body on a third of its pixels, by blue noise: every pixel far from its neighbours' choice.
        r = np.random.default_rng(5).random((H, W))
        blue = r - smoothed(r, 2)
        body = (abs(X - 300) < 130) & (abs(Y - 200) < 90)
        self.refuses(np.where((body & (blue < np.quantile(blue, 0.33)))[..., None], FLOOR + 30, FLOOR), "stippled")

    def test_an_ordered_matrix(self):
        ramp = FLOOR + (X / W * 40.0)[..., None]
        shown = np.floor(ramp / 4.0 + 0.5 + BAYER4[Y.astype(int) % 4, X.astype(int) % 4][..., None]) * 4.0
        self.refuses(shown, "lattice")

    def test_a_dark_sky_has_no_pattern(self):
        self.passes(np.stack([X / W * 9.0 + 5, X / W * 12.0 + 6, Y / H * 30.0 + 12], -1))

    def test_what_a_picture_holds_is_none(self):
        r = np.random.default_rng(7)
        grass = smoothed(r.random((H, W)), 3)
        self.passes(FLOOR + ((grass - 0.5) * 90.0)[..., None])
        bricks = np.where((Y % 23 < 3) | ((X + (Y // 23 % 2) * 20) % 41 < 3), -9.0, 0.0)
        self.passes(FLOOR + smoothed(bricks, 1)[..., None])
        self.passes(np.where((X * 0.8 + Y > 420)[..., None], FLOOR, FLOOR + 6))

    def test_a_flat_picture_says_nothing_false(self):
        self.passes(np.full((H, W, 3), 90, np.uint8), already=True)
        black = patterns.judge(np.zeros((H, W, 3), np.uint8))
        self.assertEqual((black["tiles"], patterns.shows(black)), (0, []))

    def test_what_cannot_be_judged_is_no_pass(self):
        from PIL import Image
        with tempfile.TemporaryDirectory() as folder, contextlib.redirect_stdout(io.StringIO()) as said:
            sky, black, dotted = (str(pathlib.Path(folder) / n) for n in ("sky.png", "black.png", "dotted.png"))
            Image.fromarray(written(FLOOR)).save(sky)
            Image.fromarray(np.zeros((H, W, 3), np.uint8)).save(black)
            Image.fromarray(written(FLOOR + (((X + Y) % 2) * 5.0)[..., None])).save(dotted)
            self.assertEqual([patterns.main([p]) for p in (sky, black, dotted)], [0, 1, 1])
        self.assertIn("NOT JUDGED black.png", said.getvalue())


if __name__ == "__main__":
    unittest.main()
