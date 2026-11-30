"""both_paths.py: what the gate's paths/<renderer> check judges (FRAME-MODEL 2.7.4, R3.2a), without the game.

The tour played with `paths both` (gate_tour.write(..., paths="both")) leaves beside each picture it keeps
<picture>.old.png, drawn with every group of the switched steps on the old path, and <picture>.new.png, with the groups
on the new path, both of the picture's game frame. For each test that passed:

- each pair is compared as tools/verify/compare_snapshots.py compares two renderers: a pixel with any channel more than
  the tolerance of 1 apart is a difference. A difference fails the test, naming the stop, the picture, the renderer and
  the groups on the new path, and keeps the difference (times 16) in the run as <picture>.paths-difference.png;
- a picture kept without its pair, or half a pair, fails the test.

The gate then holds the step hashes to the recordings (judged.hash_results): the replay is identical, so the picture lists
changed no game state.
"""
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import pictures as picture_tool  # noqa: E402

TOLERANCE = 1
SIDES = (".old", ".new")
DIFFERENCE = ".paths-difference"
DISPLAY_COPY = ".display.png"


def compare(old, new, difference=None):
    """(pixels past the tolerance, largest difference, None) of two PNGs, or (None, None, why) when they cannot be compared.
    `difference`: where the difference picture (times 16) goes when a pixel is past the tolerance. As compare_snapshots.py."""
    from PIL import Image, ImageChops
    with Image.open(old) as one, Image.open(new) as two:
        a, b = one.convert("RGB"), two.convert("RGB")
    if a.size != b.size:
        return None, None, "the sizes differ, %dx%d and %dx%d" % (a.size + b.size)
    diff = ImageChops.difference(a, b)
    largest = max(high for _, high in diff.getextrema())
    # A pixel with any channel past the tolerance (each band's mask, the lightest of the three).
    bands = [band.point(lambda value: 255 if value > TOLERANCE else 0) for band in diff.split()]
    anywhere = ImageChops.lighter(ImageChops.lighter(bands[0], bands[1]), bands[2])
    past = a.size[0] * a.size[1] - anywhere.histogram()[0]
    if past and difference is not None:
        diff.point(lambda value: min(255, value * 16)).save(difference)
    return past, largest, None


def kept_names(folder):
    """The pictures a run folder keeps (not a side of a pair or a difference picture), and the sides it has. The internal
    display copies (*.display.png) are not judged, as tools/gate/pictures.py does not judge them."""
    kept, sides = [], set()
    for png in sorted(pathlib.Path(folder).glob("*.png")):
        if png.name.endswith(DISPLAY_COPY):
            continue
        stem = png.name[:-len(".png")]
        side = next((s for s in SIDES if stem.endswith(s)), None)
        if side is not None:
            sides.add(stem)
        elif not stem.endswith(DIFFERENCE):
            kept.append(stem)
    return kept, sides


def judge_run(folder, stop, renderer, groups):
    """None when every kept picture of a run's pictures folder has its pair, equal; else the first fault, in words."""
    kept, sides = kept_names(folder)
    folder = pathlib.Path(folder)
    if not kept:
        return "%s on %s kept no picture to compare" % (stop, renderer)
    for name in kept:
        missing = [name + s for s in SIDES if name + s not in sides]
        if missing:
            return "%s on %s: the picture %s has no %s.png (the picture lists of paths both)" % (stop, renderer, name,
                                                                                               " or ".join(missing))
        past, largest, why = compare(folder / (name + ".old.png"), folder / (name + ".new.png"), folder / (name + DIFFERENCE + ".png"))
        if why:
            return "%s on %s: the picture %s by the old and the new path: %s" % (stop, renderer, name, why)
        if past:
            return ("%s on %s: the picture %s differs between the old path and the new path of %s: %d pixels past %d, largest %d "
                    "(the difference: %s%s.png)" % (stop, renderer, name, groups, past, TOLERANCE, largest, name, DIFFERENCE))
    orphans = sorted(s for s in sides if s[:-4] not in kept)
    if orphans:
        return "%s on %s: %s.png has no picture kept beside it" % (stop, renderer, orphans[0])
    return None


def pair_results(work, suite_dir, renderer, results, groups):
    """`results` {test: (kind, message)} with each test that passed and whose pairs differ, or lack one, made a fail."""
    out = dict(results)
    for test, (kind, _) in results.items():
        if kind != "pass":
            continue
        folder = pathlib.Path(work) / "runs" / suite_dir / test / renderer / "pictures"
        fault = judge_run(folder, picture_tool.stop_name(suite_dir, test), renderer, groups)
        if fault:
            out[test] = ("fail", fault)
    return out
