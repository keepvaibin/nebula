#!/usr/bin/env python3
"""The ray traced pictures of tests/rt-places, judged by what is always wrong: the gate's check rt-places/d3d12.

Each place of the suite runs, freezes and takes three pictures: `moved` one frame after the world stops, `still` two seconds
later and `again` three frames after that. Nothing here compares a picture with an approved copy or with the game's own
drawing: the tracer's picture is judged by its own numbers and by what the run's log says of it.

    ray tracing not running, or a lost device      the log
    a drawn thing missing beside the surface buffer  the log's "coverage": drawn pixels the surface buffer names
    black holes, pink and cyan dots                  lone pixels unlike all eight round them
    large areas of full white or full black          a share of the picture, its own limit where the place is dark or bright
    two pictures standing still that differ          `still` against `again`
    what is left behind after the view moves         `moved` against `still`
    painted white in the sun far off paper white     the log's "light": sun and sky on a white face, 1 being paper white

A picture or a log that is not there is a failure. The limits stand over what the same places measured on 2026-12-22
(PLACES and LIMITS, with the highest figure seen beside each).

    python -I tools/gate/rt_places.py FOLDER...     judges run folders (each holds run.log and pictures/), one line a finding
"""

from __future__ import annotations

import pathlib
import re
import sys

import numpy as np
from PIL import Image

PICTURES = ("moved", "still", "again")
# The most (or the least) a place may show. Seen: the highest figure of 45 places.
LIMITS = {
    "holes": 24.0,          # lone black pixels a million; seen 7.1
    "pink": 8.0,            # lone pink pixels a million; seen 0.1
    "cyan": 8.0,            # lone cyan pixels a million; seen 1.9
    "white": 6.0,           # % of the picture at full white; seen 1.4
    "black": 25.0,          # % at full black; seen 22.6 (dark places have their own, PLACES)
    "coverage": 98.0,       # % of drawn scene pixels the surface buffer names, at least; seen 100 (others in PLACES)
    "left_out": 0.5,        # % of drawn pixels of the world the tracer leaves out; seen 0
    "still_mean": 1.0,      # still against again, mean luma step; seen 0.2
    "still_over24": 0.1,    # % of pixels further than 24 apart; seen 0.0
    "moved_mean": 8.0,      # moved against still, mean luma step; seen 5.6
    "moved_over24": 4.0,    # % of pixels further than 24 apart; seen 2.2
    "moved_tiles": 3.0,     # % of 64x64 tiles whose mean step passes 24
    "white_in_sun": 1.8,    # a white face in the sun as a share of paper white, at most; seen 1.21
    "white_in_sun_least": 0.35,     # and at least; seen 0.41 (night and dark places have their own, PLACES)
}
# A place's own limits, where the scene itself explains the figure.
# Night and dark places may go far under paper white: they are to read dimmer than noon, and the check must not hold that back.
PLACES = {
    "peach-castle-garden": {"white_in_sun_least": 0.02},    # the castle at night
    "phantom": {"white_in_sun_least": 0.02},                # night
    "dark-room": {"coverage": 35.0, "black": 60.0, "white_in_sun_least": 0.02},     # seen 44 % covered: the dark takes the rest of the room
    "surfing-lv2": {"coverage": 82.0},                      # seen 89.8 %: the water's far end
    "fish-tunnel": {"coverage": 85.0},                      # seen 91.6 %
    "cocoon-ex": {"black": 60.0},                           # seen 41 %: space
    "star-dust": {"black": 40.0},                           # seen 23 %: space
}


def load(path: pathlib.Path) -> np.ndarray:
    with Image.open(path) as im:
        return np.asarray(im.convert("RGB"), np.float32)


def luma(im: np.ndarray) -> np.ndarray:
    return im @ np.array([0.2126, 0.7152, 0.0722], np.float32)


def median8(y: np.ndarray, rows: int = 128) -> np.ndarray:
    """The median of each pixel's eight neighbours, a band of rows at a time: whole 1440p pictures stacked eight deep
    are a quarter of a gigabyte, which a PC that builds beside the check does not always have."""
    a = np.pad(y, 1, mode="edge")
    out = np.empty_like(y)
    for top in range(0, y.shape[0], rows):
        band = a[top:top + rows + 2]
        around = [band[1 + dy:band.shape[0] - 1 + dy, 1 + dx:band.shape[1] - 1 + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1) if (dy, dx) != (0, 0)]
        out[top:top + rows] = np.median(np.stack(around), 0)
    return out


def lit_around(y: np.ndarray) -> np.ndarray:
    """How many of each pixel's eight neighbours are lit (luma over 40)."""
    a = np.pad(y > 40, 1, mode="edge").astype(np.uint8)
    return sum(a[1 + dy:a.shape[0] - 1 + dy, 1 + dx:a.shape[1] - 1 + dx] for dy in (-1, 0, 1) for dx in (-1, 0, 1) if (dy, dx) != (0, 0))


def lone(im: np.ndarray) -> dict:
    """Lone wrong pixels, a million pixels: black in a lit neighbourhood, pink or cyan where nothing round it is."""
    y = luma(im)
    r, g, b = im[..., 0], im[..., 1], im[..., 2]
    million = y.size / 1e6
    # A black pixel with seven or eight lit neighbours: a dot or a pair. A thin dark line (the gap under a rail) has two dark
    # neighbours along it and is none.
    out = {"holes": float(((y < 2) & (lit_around(y) >= 7)).sum() / million)}
    for name, mask, cast in (("pink", (r > 190) & (b > 190) & (g < 90), (r + b) / 2 - g),
                             ("cyan", (g > 190) & (b > 190) & (r < 60), (g + b) / 2 - r)):
        out[name] = float((mask & (cast - median8(cast) > 80)).sum() / million) if mask.any() else 0.0
    return out


def step(a: np.ndarray, b: np.ndarray) -> tuple:
    """(mean luma step, % of pixels over 24 apart, % of 64x64 tiles whose mean is over 24) between two pictures."""
    e = np.abs(luma(a) - luma(b))
    h, w = e.shape[0] // 64 * 64, e.shape[1] // 64 * 64
    tiles = e[:h, :w].reshape(h // 64, 64, w // 64, 64).mean((1, 3))
    return float(e.mean()), float((e > 24).mean() * 100), float((tiles > 24).mean() * 100)


def coverage(log: str):
    """(% of drawn scene pixels the surface buffer names, % of them left out) of the log's last coverage line, or None."""
    said = re.findall(r"coverage [\d.]+% \((\d+) of (\d+) drawn scene pixels named; the sky's \d+; left out (\d+), other surface (\d+)\)", log)
    said = [s for s in said if int(s[1])]
    if not said:
        return None
    named, drawn, left, other = map(int, said[-1])
    return 100.0 * named / drawn, 100.0 * (left + other) / drawn


def white_in_sun(log: str):
    """The luminance of a white face under the sun and the sky of the log's last "light" line, 1 being paper white
    (rt_stage_light, rt_records.cpp: the two are shares of the stage's white), or None."""
    said = re.findall(r"light: sun ([\d.]+) ([\d.]+) ([\d.]+), sky ([\d.]+) ([\d.]+) ([\d.]+)", log)
    if not said:
        return None
    v = [float(x) for x in said[-1]]
    return sum(k * (v[i] + v[i + 3]) for i, k in enumerate((0.2126, 0.7152, 0.0722)))


def figures(folder: pathlib.Path):
    """(the run's figures, what is missing). A figure that cannot be had is told, never left out quietly."""
    out, missing = {}, []
    try:
        log = (folder / "run.log").read_text(encoding="utf-8", errors="replace")
    except OSError:
        log, missing = "", ["no run.log"]
    out["started"] = "[rt] ray tracing started" in log
    out["lost"] = bool(re.search(r"DEVICE REMOVED|DEVICE LOST|VK_ERROR_DEVICE_LOST|device was removed", log, re.I))
    found = coverage(log)
    if found is None:
        missing.append("the log has no coverage of a drawn scene")
    else:
        out["coverage"], out["left_out"] = found
    white = white_in_sun(log)
    if white is None:
        missing.append("the log has no sun and sky light")
    else:
        out["white_in_sun"] = white
    held = {}
    for name in PICTURES:
        path = next((p for p in (folder / "pictures" / f"{name}.png", folder / "pictures" / f"{name}.ppm") if p.is_file()), None)
        if path is None:
            missing.append(f"no picture `{name}`")
            continue
        try:
            held[name] = load(path)
        except (OSError, ValueError, SyntaxError) as fault:
            missing.append(f"picture `{name}` cannot be read: {fault}")
    if len({im.shape for im in held.values()}) > 1:
        missing.append("the pictures differ in size")
        held = {}
    if len(held) == len(PICTURES):
        still = held["still"]
        out.update(lone(still))
        out["white"] = float((still.min(-1) >= 254).mean() * 100)
        out["black"] = float((still.max(-1) <= 1).mean() * 100)
        out["still_mean"], out["still_over24"], _ = step(still, held["again"])
        out["moved_mean"], out["moved_over24"], out["moved_tiles"] = step(held["moved"], still)
    return out, missing


LEAST = ("coverage",)
SAID = {
    "holes": "black holes ({:.1f} lone black pixels a million)", "pink": "pink dots ({:.1f} a million)", "cyan": "cyan dots ({:.1f} a million)",
    "white": "{:.2f} % of the picture is full white", "black": "{:.2f} % of the picture is full black",
    "coverage": "a drawn thing is missing from the surface buffer (only {:.1f} % of drawn pixels are in it)",
    "left_out": "{:.2f} % of the drawn pixels are left out of the tracing", "still_mean": "two pictures standing still differ (mean step {:.2f})",
    "still_over24": "two pictures standing still differ ({:.2f} % of pixels)", "moved_mean": "something is left behind after the move (mean step {:.2f})",
    "moved_over24": "something is left behind after the move ({:.2f} % of pixels)", "moved_tiles": "something is left behind after the move ({:.2f} % of tiles)",
}


def judge_folder(folder: pathlib.Path, place: str) -> list:
    """Every fault of one place's run, in words; [] when it holds."""
    out, missing = figures(folder)
    faults = list(missing)
    if not out["started"]:
        faults.append("ray tracing did not run")
    if out["lost"]:
        faults.append("the graphics device was lost")
    own = PLACES.get(place, {})
    for name, words in SAID.items():
        if name not in out:
            continue
        limit = own.get(name, LIMITS[name])
        if (out[name] < limit) if name in LEAST else (out[name] > limit):
            faults.append(f"{words.format(out[name])}; {'at least' if name in LEAST else 'at most'} {limit:g}")
    least = own.get("white_in_sun_least", LIMITS["white_in_sun_least"])
    if "white_in_sun" in out and not least <= out["white_in_sun"] <= LIMITS["white_in_sun"]:
        faults.append(f"painted white in the sun is far off paper white ({out['white_in_sun']:.2f} of it; "
                      f"{least:g} to {LIMITS['white_in_sun']:g})")
    return faults


def judge(folder_of, results: dict) -> dict:
    """The gate's judge of the suite's results {test: (kind, message)}: a run that passed is judged by its pictures and log.
    `folder_of(test)`: the folder that holds them."""
    out = dict(results)
    for test, (kind, _) in results.items():
        if kind == "pass":
            faults = judge_folder(pathlib.Path(folder_of(test)), test)
            if faults:
                out[test] = ("fail", "; ".join(faults))
    return out


def main(argv) -> int:
    failed = 0
    for folder in map(pathlib.Path, argv):
        place = folder.parent.name if folder.name in ("d3d12", "vulkan") else folder.name
        faults = judge_folder(folder, place)
        failed += bool(faults)
        print(f"{'FAIL' if faults else 'ok  '} {place}" + "".join(f"\n     {f}" for f in faults), flush=True)
    print(f"rt places: {len(argv)} judged, {failed} failed")
    return 1 if failed or not argv else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
