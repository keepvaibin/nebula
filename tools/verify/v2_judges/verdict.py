# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""What a judge says: one finding a check, with its figure, its limit and where the worst of it is."""
from __future__ import annotations

import math
from dataclasses import dataclass, field

import numpy as np

import imaging


@dataclass(frozen=True)
class Finding:
    check: str                  # "geometry.facets"
    value: float
    limit: float
    unit: str
    at_most: bool = True        # the value may be at most the limit; False: at least
    box: tuple | None = None    # the worst of it in the picture's own pixels: left, top, right, bottom
    detail: str = ""
    advice: str = ""            # what the fault looks like, for whoever reads a failure

    @property
    def ok(self) -> bool:
        if not math.isfinite(self.value):
            return False        # a figure that is no number passes nothing
        return self.value <= self.limit if self.at_most else self.value >= self.limit

    @property
    def margin(self) -> float:
        """How far inside the limit, 1 at the limit: 2 is half of the most allowed (or twice the least)."""
        if not math.isfinite(self.value):
            return 0.0
        a, b = (self.limit, self.value) if self.at_most else (self.value, self.limit)
        return math.inf if b <= 0 else a / b

    def line(self) -> str:
        limit = f" {self.unit} ({'<=' if self.at_most else '>='} {self.limit:.4g})" if math.isfinite(self.limit) else ""
        value = f"{self.value:.4g}" if math.isfinite(self.value) else "no number"
        where = "" if self.box is None else " at " + ",".join(str(int(v)) for v in self.box)
        text = f"{'PASS' if self.ok else 'FAIL'} {self.check}: {value}{limit}{where}"
        if self.detail:
            text += f"; {self.detail}"
        return text if self.ok or not self.advice else f"{text} [{self.advice}]"

    def as_dict(self) -> dict:
        return {"check": self.check, "ok": self.ok, "value": self.value if math.isfinite(self.value) else None,
                "limit": self.limit if math.isfinite(self.limit) else None, "unit": self.unit, "at_most": self.at_most,
                "box": None if self.box is None else [int(v) for v in self.box], "detail": self.detail}


# The pictures' interface: what it draws is not the scene. Shares of a 16:9 picture's height, from each corner.
HUD_CORNERS = {"left top": (0.27, 0.17), "right top": (0.34, 0.36), "left bottom": (0.30, 0.17), "right bottom": (0.34, 0.27)}


@dataclass(frozen=True)
class Region:
    """Where a check looks: a box or a polygon in shares of the picture, a hue range in degrees, a saturation range, a
    light range, and whether the interface's corners are left out."""
    box: tuple = (0.0, 0.0, 1.0, 1.0)
    polygon: tuple = ()
    hue: tuple | None = None
    saturation: tuple = (0.0, 1.0)
    light: tuple = (0.0, 1.0)
    hud: bool = False
    grow: float = 0.0           # widens the coloured part over gaps this share of the height wide

    def mask(self, rgb: np.ndarray) -> np.ndarray:
        height, width = rgb.shape[:2]
        x, y = (np.arange(width) + 0.5) / width, (np.arange(height) + 0.5) / height
        mask = np.outer((y >= self.box[1]) & (y < self.box[3]), (x >= self.box[0]) & (x < self.box[2]))
        if self.polygon:
            inside = np.zeros((height, width), bool)
            px, py = [p[0] for p in self.polygon], [p[1] for p in self.polygon]
            for i in range(len(px)):
                j = i - 1
                if py[i] == py[j]:
                    continue
                rows = (py[i] > y) != (py[j] > y)
                cross = (px[j] - px[i]) * (y - py[i]) / (py[j] - py[i]) + px[i]
                inside ^= rows[:, None] & (x[None, :] < cross[:, None])
            mask &= inside
        if self.hue is not None or self.saturation != (0.0, 1.0) or self.light != (0.0, 1.0):
            s = imaging.saturation(rgb)
            v = rgb.max(axis=-1)
            part = (s >= self.saturation[0]) & (s <= self.saturation[1]) & (v >= self.light[0]) & (v <= self.light[1])
            if self.hue is not None:
                h, (low, high) = imaging.hue(rgb), self.hue
                part &= (h >= low) & (h <= high) if low <= high else (h >= low) | (h <= high)
            if self.grow > 0.0:
                part = imaging.closed(part.astype(np.uint8), max(1, round(self.grow * height))) > 0
            mask &= part
        if self.hud:
            for corner, (wide, high) in HUD_CORNERS.items():
                w, h = round(wide * height), round(high * height)
                rows = slice(0, h) if "top" in corner else slice(height - h, height)
                columns = slice(0, w) if "left" in corner else slice(width - w, width)
                mask[rows, columns] = False
        return mask


LEAST_SEEN = 64     # pixels of a region that must be in the picture for a check to say anything


def unseen(check: str, limit: float, unit: str, at_most: bool = True) -> Finding:
    """What a check says when the region it is to judge is not in the picture: no number, and so no pass."""
    return Finding(check, float("nan"), limit, unit, at_most, detail="nothing of the region in the picture",
                   advice="the surface to judge is not where the scene says it is")


WHOLE = Region()
SCENE = Region(hud=True)


@dataclass
class Report:
    """One subject's findings (a shot, a sequence)."""
    subject: str
    findings: list = field(default_factory=list)

    def add(self, *findings: Finding) -> "Report":
        self.findings.extend(findings)
        return self

    @property
    def ok(self) -> bool:
        return bool(self.findings) and all(f.ok for f in self.findings)  # nothing judged is not a pass

    @property
    def failures(self) -> list:
        return [f for f in self.findings if not f.ok]

    def text(self) -> str:
        return "\n".join([f"{'PASS' if self.ok else 'FAIL'} {self.subject}"] + ["  " + f.line() for f in self.findings])

    def as_dict(self) -> dict:
        return {"subject": self.subject, "ok": self.ok, "findings": [f.as_dict() for f in self.findings]}
