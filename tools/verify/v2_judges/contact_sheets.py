# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The sheets a person looks at: 3840 x 2160 PNGs with the judges' verdicts in a bar at the top.

looks_sheet        Original | Enhanced | Ray Traced | 4096-SPP Reference, each one's difference from the reference, and
                   the place that differs most at its own size
milestone_sheet    the same pictures of one thing in each look beside one another, with no reference
before_after_sheet Before | After, the difference between them, and the scorecards in full

    python contact_sheets.py looks OUT.png --title T ORIGINAL ENHANCED TRACED REFERENCE
    python contact_sheets.py before-after OUT.png --title T BEFORE AFTER [--reference REFERENCE]
"""
from __future__ import annotations

import argparse
import pathlib
import sys

import numpy as np
from PIL import Image, ImageDraw, ImageFont

HERE = pathlib.Path(__file__).resolve().parent
if str(HERE) not in sys.path:
    sys.path.insert(0, str(HERE))

import imaging  # noqa: E402
import picture_error  # noqa: E402
from verdict import Report  # noqa: E402

WIDTH, HEIGHT = 3840, 2160
BAR = 250           # the header's height
GAP = 16
SURFACE, PANEL, LINE = (25, 25, 25), (38, 38, 38), (71, 71, 71)
INK, SOFT = (240, 240, 240), (176, 176, 176)
GOOD, BAD = (10, 172, 35), (220, 60, 61)
# Differences: one blue, dark for none, light for much, on one scale in every sheet so that sheets compare.
RAMP = np.array([(25, 25, 25), (14, 61, 126), (23, 87, 172), (37, 125, 224), (106, 171, 241), (182, 213, 248), (230, 242, 255)], np.float64)
RAMP_TOP = 0.5


def font(size: int) -> ImageFont.FreeTypeFont:
    return ImageFont.load_default(size)     # Pillow's own, the same on every machine


def heat(error: np.ndarray) -> np.ndarray:
    place = np.clip(error / RAMP_TOP, 0, 1) * (len(RAMP) - 1)
    low = np.minimum(place.astype(np.int64), len(RAMP) - 2)
    part = (place - low)[..., None]
    return ((RAMP[low] * (1 - part) + RAMP[low + 1] * part) / 255.0).astype(np.float32)


def _image(rgb: np.ndarray) -> Image.Image:
    return Image.fromarray(imaging.to_bytes(rgb))


def _placed(rgb: np.ndarray, width: int, height: int) -> tuple:
    """The picture as large as it fits, and where it goes in its frame."""
    scale = min(width / rgb.shape[1], height / rgb.shape[0])
    w, h = max(1, round(rgb.shape[1] * scale)), max(1, round(rgb.shape[0] * scale))
    return _image(imaging.resize(rgb, w, h)), (width - w) // 2, (height - h) // 2, scale


def _cut(draw, text: str, face, width: int) -> str:
    if draw.textlength(text, font=face) <= width:
        return text
    while text and draw.textlength(text + "...", font=face) > width:
        text = text[:-1]
    return text + "..."


def _mark(draw, x: int, y: int, size: int, ok: bool | None) -> None:
    """A tick or a cross in its colour; a dash where nothing was judged. Never the colour alone."""
    if ok is None:
        draw.line([(x, y + size // 2), (x + size, y + size // 2)], fill=SOFT, width=5)
    elif ok:
        draw.line([(x, y + size * 0.55), (x + size * 0.38, y + size * 0.9), (x + size, y + size * 0.1)], fill=GOOD, width=6, joint="curve")
    else:
        draw.line([(x, y), (x + size, y + size)], fill=BAD, width=6)
        draw.line([(x, y + size), (x + size, y)], fill=BAD, width=6)


def _header(draw, title: str, about: str, cards: list) -> None:
    """The title and one card a judged picture: its name, its verdict, and what failed."""
    draw.rectangle([0, 0, WIDTH, BAR], fill=PANEL)
    draw.text((32, 22), _cut(draw, title, font(60), WIDTH - 64), font=font(60), fill=INK)
    draw.text((32, 96), _cut(draw, about, font(30), WIDTH - 64), font=font(30), fill=SOFT)
    if not cards:
        return
    width = (WIDTH - 64 - GAP * (len(cards) - 1)) // len(cards)
    for i, (name, report) in enumerate(cards):
        x, y = 32 + i * (width + GAP), 146
        ok = None if report is None or not report.findings else report.ok
        draw.rectangle([x, y, x + width, y + 92], fill=SURFACE, outline=LINE, width=2)
        _mark(draw, x + 18, y + 24, 42, ok)
        word = "NOT JUDGED" if ok is None else "PASS" if ok else "FAIL"
        count = "" if ok is None else f"{sum(f.ok for f in report.findings)} of {len(report.findings)} checks pass"
        draw.text((x + 80, y + 10), _cut(draw, f"{word}  {name}", font(34), width - 90), font=font(34), fill=INK)
        detail = count
        if ok is False:
            # One entry a check, the farthest outside its limit first, with how many failed beside it.
            worst = {}
            for f in sorted(report.failures, key=lambda f: f.margin):
                worst.setdefault(f.check.split(".")[1], f"{f.value:.3g} (limit {f.limit:.3g})" if np.isfinite(f.value) else "no number")
            detail = f"{count}; " + ", ".join(f"{k} {v}" for k, v in worst.items())
        draw.text((x + 80, y + 54), _cut(draw, detail, font(26), width - 90), font=font(26), fill=SOFT)


def _frame(sheet, draw, rgb, x, y, width, height, label, below="", report=None) -> None:
    """A labelled picture, with a box round each place a check names."""
    draw.rectangle([x, y, x + width, y + height + 46], fill=PANEL)
    draw.text((x + 12, y + 5), _cut(draw, label, font(30), width - 24), font=font(30), fill=INK)
    if below:
        draw.text((x + width - 12, y + 8), below, font=font(26), fill=SOFT, anchor="ra")
    top = y + 46
    if rgb is None:
        draw.text((x + width // 2, top + height // 2), "no picture", font=font(40), fill=SOFT, anchor="mm")
        return
    image, dx, dy, scale = _placed(rgb, width, height)
    sheet.paste(image, (x + dx, top + dy))
    for f in (report.failures if report is not None else []):
        if f.box is None:
            continue
        left, up, right, down = (v * scale for v in f.box)
        box = [x + dx + max(0, left - 4), top + dy + max(0, up - 4), x + dx + min(image.width - 1, right + 4), top + dy + min(image.height - 1, down + 4)]
        if box[2] - box[0] > 4 and box[3] - box[1] > 4:
            draw.rectangle(box, outline=(0, 0, 0), width=7)
            draw.rectangle(box, outline=BAD, width=4)


def _legend(draw, x: int, y: int, width: int) -> None:
    """The scale of the differences."""
    draw.text((x, y), "Difference (FLIP): what the eye sees changing", font=font(26), fill=INK)
    for k in range(width):
        colour = tuple(int(v) for v in np.rint(heat(np.array([[k / (width - 1) * RAMP_TOP]]))[0, 0] * 255))
        draw.line([(x + k, y + 38), (x + k, y + 62)], fill=colour)
    draw.rectangle([x, y + 38, x + width, y + 62], outline=LINE)
    for k in range(6):
        value = RAMP_TOP * k / 5
        at = x + width * k // 5
        draw.line([(at, y + 62), (at, y + 70)], fill=SOFT, width=2)
        draw.text((at, y + 72), f"{value:.1f}" + (" and more" if k == 5 else ""), font=font(24), fill=SOFT, anchor="la" if k == 0 else "ra" if k == 5 else "ma")


def _number(value: float, form: str) -> str:
    return "equal" if value == float("inf") else format(value, form)


def _measures(m: dict) -> str:
    return f"PSNR {_number(m['psnr'], '.1f') + ('' if m['psnr'] == float('inf') else ' dB')}   SSIM {m['ssim']:.3f}   FLIP {m['flip']:.3f}   light {m['light_error']:.3f}"


def _same_size(rgb, like):
    return rgb if rgb is None or rgb.shape == like.shape else imaging.resize(rgb, like.shape[1], like.shape[0])


def _worst_place(error: np.ndarray, width: int, height: int) -> tuple:
    """The window of this size with the most difference in it."""
    h, w = error.shape
    width, height = min(width, w), min(height, h)
    total = np.pad(np.cumsum(np.cumsum(error, axis=0), axis=1), ((1, 0), (1, 0)))
    part = total[height:, width:] - total[:-height, width:] - total[height:, :-width] + total[:-height, :-width]
    y, x = np.unravel_index(int(part.argmax()), part.shape)
    return int(x), int(y), width, height


def looks_sheet(path, title: str, original, enhanced, traced, reference, reports: dict | None = None, about: str = "") -> dict:
    """The three looks and the path tracer's reference; returns each look's measures against it. `reports` are by the
    names original, enhanced, traced."""
    reports = reports or {}
    sheet = Image.new("RGB", (WIDTH, HEIGHT), SURFACE)
    draw = ImageDraw.Draw(sheet)
    names = (("original", "Original", original), ("enhanced", "Enhanced", enhanced), ("traced", "Ray Traced", traced))
    _header(draw, title, about, [(label, reports.get(key)) for key, label, _ in names])
    width = (WIDTH - GAP * 5) // 4
    tall = round(width * 9 / 16)
    columns = [GAP + i * (width + GAP) for i in range(4)]
    top = BAR + GAP
    second = top + tall + 46 + GAP
    third = second + tall + 46 + GAP
    rest = HEIGHT - GAP - third - 46
    measures, errors = {}, {}
    for (key, label, rgb), x in zip(names, columns):
        _frame(sheet, draw, rgb, x, top, width, tall, label, report=reports.get(key))
        if rgb is not None and reference is not None:
            found = picture_error.compare(_same_size(rgb, reference), reference)
            errors[key] = found.pop("map")
            measures[key] = found
    _frame(sheet, draw, reference, columns[3], top, width, tall, "4096-SPP Reference")
    for (key, label, _), x in zip(names, columns):
        _frame(sheet, draw, heat(errors[key]) if key in errors else None, x, second, width, tall, f"{label} against the reference")
    draw.rectangle([columns[3], second, columns[3] + width, second + tall + 46], fill=PANEL)
    draw.text((columns[3] + 12, second + 5), "Against the reference", font=font(30), fill=INK)
    heads = ("", "PSNR dB", "SSIM", "FLIP", "light")
    places = [columns[3] + 24] + [columns[3] + 24 + round((width - 48) * s) for s in (0.46, 0.64, 0.82, 1.0)]
    for head, x in zip(heads, places):
        draw.text((x, second + 70), head, font=font(28), fill=SOFT, anchor="la" if x == places[0] else "ra")
    for row, (key, label, _) in enumerate(names):
        y = second + 124 + row * 58
        m = measures.get(key)
        cells = [label] + (["-"] * 4 if m is None else [_number(m["psnr"], ".1f"), f"{m['ssim']:.3f}", f"{m['flip']:.3f}", f"{m['light_error']:.3f}"])
        for cell, x in zip(cells, places):
            draw.text((x, y), cell, font=font(34), fill=INK, anchor="la" if x == places[0] else "ra")
        draw.line([(places[0], y + 48), (places[-1], y + 48)], fill=LINE)
    draw.text((places[0], second + 310), "Higher is nearer: PSNR, SSIM. Lower is nearer: FLIP, light.", font=font(24), fill=SOFT)
    _legend(draw, places[0], second + 376, width - 48)
    # The place the traced picture is farthest from the reference, at its own pixels.
    key = "traced" if "traced" in errors else next(iter(errors), None)
    if key is not None:
        x0, y0, w, h = _worst_place(errors[key], width, rest)
        part = (slice(y0, y0 + h), slice(x0, x0 + w))
        for (_, label, rgb), x in zip(names + (("reference", "Reference", reference),), columns):
            crop = None if rgb is None else _same_size(rgb, reference)[part]
            _frame(sheet, draw, crop, x, third, width, rest, f"{label}, 1:1 at {x0}, {y0}")
    sheet.save(path, compress_level=1)
    return measures


def milestone_sheet(path, title: str, looks: list, rows: list, reports: dict | None = None, about: str = "") -> None:
    """One thing in every look that shows it: a column for each of `looks`, (its key, its name), and a row a picture, (its name,
    {look's key: picture}). `reports` are by look."""
    reports = reports or {}
    sheet = Image.new("RGB", (WIDTH, HEIGHT), SURFACE)
    draw = ImageDraw.Draw(sheet)
    _header(draw, title, about, [(label, reports.get(key)) for key, label in looks])
    width = (WIDTH - GAP * (len(looks) + 1)) // max(1, len(looks))
    tall = (HEIGHT - BAR - GAP) // max(1, len(rows)) - GAP - 46
    for r, (name, one) in enumerate(rows):
        for c, (key, label) in enumerate(looks):
            _frame(sheet, draw, one.get(key), GAP + c * (width + GAP), BAR + GAP + r * (tall + 46 + GAP), width, tall, f"{label}: {name}", report=reports.get(key))
    sheet.save(path, compress_level=1)


def before_after_sheet(path, title: str, before, after, report_before: Report | None = None, report_after: Report | None = None, about: str = "",
                       reference=None, before_name: str = "Before (m19)", after_name: str = "After (overhaul)") -> dict:
    """Two versions of one view with their scorecards and the difference. The two may have been taken by hand from
    slightly different places: the difference then shows that too, and the sheet says the sizes it compared."""
    sheet = Image.new("RGB", (WIDTH, HEIGHT), SURFACE)
    draw = ImageDraw.Draw(sheet)
    _header(draw, title, about, [(before_name, report_before), (after_name, report_after)])
    width = (WIDTH - GAP * 3) // 2
    top = BAR + GAP
    tall = 1010
    _frame(sheet, draw, before, GAP, top, width, tall, before_name, report=report_before)
    _frame(sheet, draw, after, GAP * 2 + width, top, width, tall, after_name, report=report_after)
    low = top + tall + 46 + GAP
    rest = HEIGHT - GAP - low - 46
    third = (WIDTH - GAP * 4) // 3
    found = {}
    if before is not None and after is not None:
        same = picture_error.compare(_same_size(before, after), after)
        error = same.pop("map")
        found["change"] = same
        _frame(sheet, draw, heat(error), GAP, low, third, rest - 190, "What changed")
        draw.text((GAP + 12, low + rest - 136), _measures(same), font=font(26), fill=INK)
    if reference is not None:
        for name, rgb in (("before", before), ("after", after)):
            if rgb is not None:
                m = picture_error.compare(_same_size(rgb, reference), reference)
                m.pop("map")
                found[name] = m
    _legend(draw, GAP + 12, low + rest - 88, third - 24)
    for i, (name, report) in enumerate(((before_name, report_before), (after_name, report_after))):
        x = GAP + (i + 1) * (third + GAP)
        draw.rectangle([x, low, x + third, HEIGHT - GAP], fill=PANEL)
        draw.text((x + 12, low + 5), f"{name}: checks", font=font(30), fill=INK)
        key = ("before", "after")[i]
        if key in found:
            draw.text((x + 12, low + 44), "Against 4096 SPP: " + _measures(found[key]), font=font(24), fill=SOFT)
        rows = [] if report is None else sorted(report.findings, key=lambda f: (f.ok, f.margin))
        room = (rest + 46 - 90) // 40
        for k, f in enumerate(rows[:room]):
            y = low + 84 + k * 40
            _mark(draw, x + 16, y + 6, 22, f.ok)
            sign = "at most" if f.at_most else "at least"
            said = f"{f.value:.3g} ({sign} {f.limit:.3g} {f.unit})" if np.isfinite(f.value) else f"no number; {f.detail}"
            draw.text((x + 54, y), _cut(draw, f"{f.check.replace('_', ' ')}: {said}", font(26), third - 70), font=font(26), fill=INK)
        if len(rows) > room:
            draw.text((x + 12, HEIGHT - GAP - 34), f"and {len(rows) - room} more in the report", font=font(24), fill=SOFT)
        if not rows:
            draw.text((x + 12, low + 84), "not judged", font=font(26), fill=SOFT)
    sheet.save(path, compress_level=1)
    return found


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    kinds = parser.add_subparsers(dest="kind", required=True)
    looks = kinds.add_parser("looks")
    looks.add_argument("out")
    for name in ("original", "enhanced", "traced", "reference"):
        looks.add_argument(name)
    pair = kinds.add_parser("before-after")
    pair.add_argument("out")
    pair.add_argument("before")
    pair.add_argument("after")
    pair.add_argument("--reference")
    for p in (looks, pair):
        p.add_argument("--title", default="")
        p.add_argument("--about", default="")
    args = parser.parse_args(argv)
    if args.kind == "looks":
        found = looks_sheet(args.out, args.title, *(imaging.load(getattr(args, n)) for n in ("original", "enhanced", "traced", "reference")), about=args.about)
    else:
        found = before_after_sheet(args.out, args.title, imaging.load(args.before), imaging.load(args.after), about=args.about,
                                   reference=imaging.load(args.reference) if args.reference else None)
    for name, m in found.items():
        print(f"{name}: {_measures(m)}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
