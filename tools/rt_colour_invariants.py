"""Colour invariants of the ray-traced picture against the game's own (RT off), over the QA lock boxes.

The tracer takes each material's colour from the game's own shading program (the cook's albedo, rt_measure.rs); a program read
wrong turns a surface another hue (RTAAA-019: Freezeflame's tower solid magenta). Light may brighten or darken a
surface, never turn it another colour. RT off is read for that identity alone (RT-AAA-DEFINITIVE-SPEC 0: red stays
red, grass stays green), never as the light, shade or depth the traced picture should have. Two checks, on captures a QA batch made (cap-TAG/<stop>-on-<api>.png beside
<stop>-off-<api>.png):

  hue      every box of locks.tsv: where both pictures' mean colour has a hue (saturation 0.2 or more), the traced
           one's is within 45 degrees of RT off's (the same colour; the 15 of m10 graded closeness to RT off); and the box's magenta share (hue 285-335, saturation 0.4 or more)
           is no more than RT off's plus 2 points.
  beacon   the Observatory at 0, 1, 3 and 6 Grand Stars (lk-astro-gN): the beacon box's brightness follows RT off's
           order from count to count (a step RT off makes 10% brighter or darker the traced picture makes the same
           way), its hue moves where RT off's moves (more than 15 degrees: the beacon's own turn with the count), and
           each count passes the hue check.

    python -X utf8 -I tools/rt_colour_invariants.py hue CAPDIR LOCKS.tsv [--api d3d12] [--only L-NAME ...]
    python -X utf8 -I tools/rt_colour_invariants.py beacon CAPDIR LOCKS.tsv [--api d3d12]

Exit 1 when a box is refused (each named, with the two colours), 2 when the pictures are missing; 0 otherwise.
"""
from __future__ import annotations

import argparse
import colorsys
import pathlib
import sys
from dataclasses import dataclass

import numpy as np
from PIL import Image

HUE_LIMIT = 45.0  # degrees: past it another colour
BEACON_TURN = 15.0  # degrees: the beacon's hue turns with the Grand Star count where RT off's turns this much
HUED = 0.2  # the mean colour's saturation from which it has a hue
MAGENTA = (285.0, 335.0)
MAGENTA_SATURATION = 0.4
MAGENTA_ROOM = 0.02  # the traced box's magenta share may be RT off's plus this
STEP = 0.10  # a brightness step between Grand Star counts RT off makes, that the traced picture must make too
LOCK_WIDTH = 3840  # locks.tsv's boxes are at 3840x2160


@dataclass
class Lock:
    name: str
    base: str
    box: tuple[int, int, int, int]
    note: str


@dataclass
class BoxColour:
    rgb: tuple[float, float, float]  # the mean, 0-1
    hue: float  # degrees
    saturation: float
    value: float  # brightness: the mean's Rec. 709 luma
    magenta: float  # share of the box's pixels

    def text(self) -> str:
        r, g, b = (round(c * 255) for c in self.rgb)
        return f"({r},{g},{b}) hue {self.hue:.0f} sat {self.saturation:.2f} luma {self.value:.3f} magenta {100 * self.magenta:.1f}%"


def read_locks(path: pathlib.Path) -> list[Lock]:
    locks = []
    for raw in path.read_text(encoding="utf-8").splitlines():
        if not raw.strip() or raw.startswith("#"):
            continue
        cells = raw.split("\t")
        if len(cells) < 3:
            continue
        box = tuple(int(v) for v in cells[2].split())
        if len(box) != 4:
            raise ValueError(f"{path}: {cells[0]}: a box is four numbers: {cells[2]}")
        locks.append(Lock(cells[0], cells[1], box, cells[3] if len(cells) > 3 else ""))
    return locks


def stops(lock: Lock) -> tuple[str, str]:
    """The RT-on and RT-off stops of a lock: lk-x -> lk-x-on / lk-x-off; f:qa-sw-X -> qa-sw-X-on / qa-sw-X-off."""
    base = lock.base[2:] if lock.base.startswith("f:") else lock.base
    return f"{base}-on", f"{base}-off"


def box_pixels(picture: np.ndarray, box: tuple[int, int, int, int]) -> np.ndarray:
    scale = picture.shape[1] / LOCK_WIDTH
    x0, y0, x1, y1 = (int(round(v * scale)) for v in box)
    x0, x1 = max(0, min(x0, x1)), min(picture.shape[1], max(x0, x1))
    y0, y1 = max(0, min(y0, y1)), min(picture.shape[0], max(y0, y1))
    if x1 <= x0 or y1 <= y0:
        raise ValueError(f"the box {box} is outside a {picture.shape[1]}x{picture.shape[0]} picture")
    return picture[y0:y1, x0:x1, :3].reshape(-1, 3)


def measure(pixels: np.ndarray) -> BoxColour:
    rgb = pixels.astype(np.float64) / 255.0
    mean = rgb.mean(axis=0)
    hue, saturation, _ = colorsys.rgb_to_hsv(*mean)
    high = rgb.max(axis=1)
    low = rgb.min(axis=1)
    span = high - low
    sat = np.where(high > 0, span / np.maximum(high, 1e-9), 0.0)
    r, g, b = rgb[:, 0], rgb[:, 1], rgb[:, 2]
    safe = np.maximum(span, 1e-9)
    h = np.where(high == r, ((g - b) / safe) % 6.0, np.where(high == g, (b - r) / safe + 2.0, (r - g) / safe + 4.0)) * 60.0
    magenta = (span > 0) & (sat >= MAGENTA_SATURATION) & (h >= MAGENTA[0]) & (h <= MAGENTA[1]) & (high >= 0.15)
    luma = float(mean @ np.array([0.2126, 0.7152, 0.0722]))
    return BoxColour(tuple(float(c) for c in mean), hue * 360.0, saturation, luma, float(magenta.mean()))


def hue_apart(a: float, b: float) -> float:
    d = abs(a - b) % 360.0
    return min(d, 360.0 - d)


def judge_hue(on: BoxColour, off: BoxColour) -> list[str]:
    faults = []
    if on.saturation >= HUED and off.saturation >= HUED and hue_apart(on.hue, off.hue) > HUE_LIMIT:
        faults.append(f"hue {hue_apart(on.hue, off.hue):.0f} degrees from RT off's (limit {HUE_LIMIT:.0f})")
    if on.magenta > off.magenta + MAGENTA_ROOM:
        faults.append(f"magenta {100 * on.magenta:.1f}% of the box, RT off {100 * off.magenta:.1f}%")
    return faults


def load(cap: pathlib.Path, stop: str, api: str) -> np.ndarray | None:
    path = cap / f"{stop}-{api}.png"
    if not path.is_file():
        return None
    with Image.open(path) as picture:
        return np.asarray(picture.convert("RGB"))


def pair(cap: pathlib.Path, lock: Lock, api: str) -> tuple[BoxColour, BoxColour] | None:
    on_stop, off_stop = stops(lock)
    on, off = load(cap, on_stop, api), load(cap, off_stop, api)
    if on is None or off is None:
        return None
    return measure(box_pixels(on, lock.box)), measure(box_pixels(off, lock.box))


def run_hue(cap: pathlib.Path, locks: list[Lock], api: str, only: list[str]) -> int:
    judged, refused, missing = 0, 0, []
    for lock in locks:
        if only and lock.name not in only:
            continue
        measured = pair(cap, lock, api)
        if measured is None:
            missing.append(lock.name)
            continue
        on, off = measured
        judged += 1
        faults = judge_hue(on, off)
        if faults:
            refused += 1
            print(f"REFUSED {lock.name}: {'; '.join(faults)}\n    on  {on.text()}\n    off {off.text()}")
    print(f"hue: {judged} boxes judged, {refused} refused, {len(missing)} without both pictures"
          + (f" ({', '.join(missing[:8])}{' ...' if len(missing) > 8 else ''})" if missing else ""))
    if judged == 0:
        return 2
    return 1 if refused else 0


COUNTS = (0, 1, 3, 6)


def judge_beacon(on: list[BoxColour], off: list[BoxColour]) -> list[str]:
    """The beacon's colours at 0, 1, 3 and 6 Grand Stars, traced and RT off."""
    faults = []
    for count, a, b in zip(COUNTS, on, off):
        faults += [f"{count} Grand Stars: {f}" for f in judge_hue(a, b)]
    for k in range(1, len(COUNTS)):
        was, now = COUNTS[k - 1], COUNTS[k]
        off_step = off[k].value / max(off[k - 1].value, 1e-6) - 1.0
        on_step = on[k].value / max(on[k - 1].value, 1e-6) - 1.0
        if off_step >= STEP and on_step <= 0.0:
            faults.append(f"{was} -> {now} Grand Stars: RT off brightens {100 * off_step:+.0f}%, traced {100 * on_step:+.0f}%")
        if off_step <= -STEP and on_step >= 0.0:
            faults.append(f"{was} -> {now} Grand Stars: RT off darkens {100 * off_step:+.0f}%, traced {100 * on_step:+.0f}%")
        hued = min(off[k].saturation, off[k - 1].saturation) >= HUED
        if hued and hue_apart(off[k].hue, off[k - 1].hue) > BEACON_TURN and \
                min(on[k].saturation, on[k - 1].saturation) >= HUED and hue_apart(on[k].hue, on[k - 1].hue) <= BEACON_TURN / 3.0:
            faults.append(f"{was} -> {now} Grand Stars: RT off's beacon turns {hue_apart(off[k].hue, off[k - 1].hue):.0f} degrees, "
                          f"the traced one {hue_apart(on[k].hue, on[k - 1].hue):.0f}")
    return faults


def run_beacon(cap: pathlib.Path, locks: list[Lock], api: str) -> int:
    by_count = {}
    for count in COUNTS:
        found = [lock for lock in locks if lock.name == f"L-ASTRO-g{count}-beacon"]
        if not found:
            print(f"beacon: locks.tsv has no L-ASTRO-g{count}-beacon", file=sys.stderr)
            return 2
        measured = pair(cap, found[0], api)
        if measured is None:
            print(f"beacon: {cap} lacks lk-astro-g{count}-on/off-{api}.png", file=sys.stderr)
            return 2
        by_count[count] = measured
    on = [by_count[c][0] for c in COUNTS]
    off = [by_count[c][1] for c in COUNTS]
    for count, a, b in zip(COUNTS, on, off):
        print(f"{count} Grand Stars: on {a.text()}\n                off {b.text()}")
    faults = judge_beacon(on, off)
    for fault in faults:
        print(f"REFUSED beacon: {fault}")
    print(f"beacon: {'refused' if faults else 'follows RT off'} over 0, 1, 3, 6 Grand Stars")
    return 1 if faults else 0


def main(argv: list[str]) -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("check", choices=("hue", "beacon"))
    parser.add_argument("cap", type=pathlib.Path)
    parser.add_argument("locks", type=pathlib.Path)
    parser.add_argument("--api", default="d3d12")
    parser.add_argument("--only", nargs="*", default=[])
    args = parser.parse_args(argv)
    locks = read_locks(args.locks)
    if args.check == "hue":
        return run_hue(args.cap, locks, args.api, args.only)
    return run_beacon(args.cap, locks, args.api)


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
