# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""How far a picture is from its reference: PSNR, SSIM, FLIP and the error in linear light weighted by the light."""
from __future__ import annotations

import math

import numpy as np

import imaging

PIXELS_PER_DEGREE = 67.0    # FLIP's own default: a 0.7 m wide 3840 pixel screen seen from 0.7 m
_RGB_TO_XYZ = np.array([[10135552, 8788810, 4435075], [2613072, 8788810, 887015], [237552, 1464802, 23355792]], np.float64) / 24577794
_WHITE = _RGB_TO_XYZ.sum(axis=1)
# The eye's contrast sensitivity as Gaussians, (weight, width) each, for light, red-green and blue-yellow.
_SENSITIVITY = (((1.0, 0.0047),), ((1.0, 0.0053),), ((34.1, 0.04), (13.5, 0.025)))


def psnr(picture: np.ndarray, reference: np.ndarray) -> float:
    """Peak signal to noise in dB, of the pictures as shown (sRGB, peak 1); infinite for equal ones."""
    error = float(((np.asarray(picture, np.float64) - reference) ** 2).mean())
    return math.inf if error == 0.0 else -10.0 * math.log10(error)


def ssim(picture: np.ndarray, reference: np.ndarray) -> float:
    """Structural similarity of the shown luma (Wang 2004: a Gaussian window of sigma 1.5, K1 0.01, K2 0.03)."""
    a, b = (np.asarray(p, np.float64) @ imaging.LUMA for p in (picture, reference))
    mean_a, mean_b = imaging.gaussian(a, 1.5), imaging.gaussian(b, 1.5)
    var_a = imaging.gaussian(a * a, 1.5) - mean_a ** 2
    var_b = imaging.gaussian(b * b, 1.5) - mean_b ** 2
    both = imaging.gaussian(a * b, 1.5) - mean_a * mean_b
    c1, c2 = 0.01 ** 2, 0.03 ** 2
    return float((((2 * mean_a * mean_b + c1) * (2 * both + c2)) / ((mean_a ** 2 + mean_b ** 2 + c1) * (var_a + var_b + c2))).mean())


def light_error(picture: np.ndarray, reference: np.ndarray) -> float:
    """The difference in linear light, each pixel counted by the reference's light there: 0 for equal pictures, 1 for
    one of twice the light or of none."""
    own, true = (imaging.luminance(p).astype(np.float64) for p in (picture, reference))
    weight = true + 1e-4
    return float((weight * np.abs(own - true)).sum() / (weight * weight).sum())


def _opponent(light: np.ndarray) -> np.ndarray:
    xyz = light @ _RGB_TO_XYZ.T / _WHITE
    return np.stack([116 * xyz[..., 1] - 16, 500 * (xyz[..., 0] - xyz[..., 1]), 200 * (xyz[..., 1] - xyz[..., 2])], axis=-1)


def _light(opponent: np.ndarray) -> np.ndarray:
    y = (opponent[..., 0] + 16) / 116
    xyz = np.stack([y + opponent[..., 1] / 500, y, y - opponent[..., 2] / 200], axis=-1) * _WHITE
    return xyz @ np.linalg.inv(_RGB_TO_XYZ).T


def _hunt_lab(light: np.ndarray) -> np.ndarray:
    xyz = light @ _RGB_TO_XYZ.T / _WHITE
    d = 6 / 29
    f = np.where(xyz > d ** 3, np.cbrt(np.maximum(xyz, 0)), xyz / (3 * d * d) + 4 / 29)
    l = 116 * f[..., 1] - 16
    return np.stack([l, 0.01 * l * 500 * (f[..., 0] - f[..., 1]), 0.01 * l * 200 * (f[..., 1] - f[..., 2])], axis=-1)


def _apart(a: np.ndarray, b: np.ndarray) -> np.ndarray:
    d = a - b
    return np.abs(d[..., 0]) + np.hypot(d[..., 1], d[..., 2])


def _along(values: np.ndarray, kernel: np.ndarray, axis: int) -> np.ndarray:
    radius = len(kernel) // 2
    pad = [(0, 0), (0, 0)]
    pad[axis] = (radius, radius)
    wide = np.pad(values, pad, mode="edge")
    size = values.shape[axis]
    out = np.zeros_like(values)
    for k, weight in enumerate(kernel):
        out += weight * (wide[k:k + size] if axis == 0 else wide[:, k:k + size])
    return out


def _features(y: np.ndarray, ppd: float) -> tuple:
    """Edges and points: how strong each is, by Gaussian derivatives of the first and second order."""
    sigma = 0.5 * 0.082 * ppd
    radius = math.ceil(3 * sigma)
    t = np.arange(-radius, radius + 1, dtype=np.float64)
    bell = np.exp(-t * t / (2 * sigma * sigma))
    out = []
    for kernel in (-t * bell, (t * t / (sigma * sigma) - 1) * bell):
        kernel = np.where(kernel > 0, kernel / kernel[kernel > 0].sum(), kernel / -kernel[kernel < 0].sum())
        flat = bell / bell.sum()
        out.append(np.hypot(_along(_along(y, kernel, 1), flat, 0), _along(_along(y, kernel, 0), flat, 1)))
    return tuple(out)


def flip_map(picture: np.ndarray, reference: np.ndarray, ppd: float = PIXELS_PER_DEGREE) -> np.ndarray:
    """FLIP for pictures as shown (Andersson and others 2020): 0 where the eye sees no difference when it goes from one
    picture to the other, 1 where it could not be larger."""
    filtered, features = [], []
    for p in (picture, reference):
        opponent = _opponent(imaging.linear(np.clip(p, 0, 1)).astype(np.float64))
        features.append(_features((opponent[..., 0] + 16) / 116, ppd))
        seen = np.empty_like(opponent)
        for channel, terms in enumerate(_SENSITIVITY):
            weights = [a * math.sqrt(math.pi * b) for a, b in terms]
            seen[..., channel] = sum(w * imaging.gaussian(opponent[..., channel], math.sqrt(b / 2) / math.pi * ppd)
                                     for w, (_, b) in zip(weights, terms)) / sum(weights)
        filtered.append(_hunt_lab(np.clip(_light(seen), 0, 1)))
    colour = _apart(*filtered) ** 0.7
    most = float(_apart(_hunt_lab(np.array([0.0, 1.0, 0.0])), _hunt_lab(np.array([0.0, 0.0, 1.0]))) ** 0.7)
    knee = 0.4 * most
    colour = np.where(colour < knee, colour * 0.95 / knee, 0.95 + (colour - knee) * 0.05 / (most - knee))
    (edge_a, point_a), (edge_b, point_b) = features
    feature = np.clip(np.maximum(np.abs(edge_a - edge_b), np.abs(point_a - point_b)) / math.sqrt(2), 0, 1) ** 0.5
    return np.clip(colour, 0, 1) ** (1 - feature)


def compare(picture: np.ndarray, reference: np.ndarray) -> dict:
    """All four, and FLIP's map."""
    if picture.shape != reference.shape:
        raise ValueError(f"the pictures differ in size: {picture.shape[:2]} and {reference.shape[:2]}")
    error = flip_map(picture, reference)
    return {"psnr": psnr(picture, reference), "ssim": ssim(picture, reference), "flip": float(error.mean()),
            "light_error": light_error(picture, reference), "map": error}
