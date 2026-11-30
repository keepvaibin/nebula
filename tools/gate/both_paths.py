"""both_paths.py: what the gate's paths/<renderer> check judges (FRAME-MODEL 2.7.4, R3.2a), without the game.

The gate plays the 12 stops twice with one build: the normal tour (tour/<renderer>), and a second run whose plan is the same
but for the line `paths new [groups]` (gate_tour.write(..., paths="new ...")), each named group of the switched steps on the new
path. Never a reference picture: for each stop of the second run that passed, against the same stop of the normal run of the
same gate run:

- each picture is compared as tools/verify/compare_snapshots.py compares two renderers: a pixel with any channel more than the
  tolerance of 1 apart is a difference. A difference fails the stop, naming the stop, the picture, the renderer and the groups on
  the new path, and keeps the difference (times 16) in the second run as <picture>.paths-difference.png;
- a picture one run kept and the other did not, or a normal run that did not pass, fails the stop;
- the step hashes of the two runs are equal at every step (so at each picture's frame): the new path changed no game state.

The internal display copies (*.display.png) are not judged, as tools/gate/pictures.py does not judge them.
"""
import json
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "verify"))
import pictures as picture_tool  # noqa: E402
import step_hash  # noqa: E402

TOLERANCE = 1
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
    """The pictures a run's pictures folder keeps: not the display copies, not a difference picture."""
    return sorted(png.name[:-len(".png")] for png in pathlib.Path(folder).glob("*.png")
                  if not png.name.endswith(DISPLAY_COPY) and not png.name.endswith(DIFFERENCE + ".png"))


def passed(run):
    try:
        return json.loads((pathlib.Path(run) / "result.json").read_text(encoding="utf-8")).get("kind") == "pass"
    except (OSError, ValueError):
        return False


def judge_run(normal, paths, stop, renderer, groups):
    """None when the second run's folder `paths` (runs/<suite>/<test>/<renderer>) matches the normal run's `normal`: every
    picture of each equal within the tolerance, the same pictures, the same step hashes; else the first fault, in words."""
    normal, paths = pathlib.Path(normal), pathlib.Path(paths)
    if not passed(normal):
        return "%s on %s: the normal run of the stop did not pass, so the new path of %s has nothing to be held to" % (
            stop, renderer, groups)
    ours, theirs = kept_names(paths / "pictures"), kept_names(normal / "pictures")
    if not ours:
        return "%s on %s kept no picture to compare" % (stop, renderer)
    if ours != theirs:
        one = sorted(set(theirs) - set(ours))
        return "%s on %s: the picture %s is in %s only" % (stop, renderer, (one or sorted(set(ours) - set(theirs)))[0],
                                                          "the normal run" if one else "the run with the new path of %s" % groups)
    for name in ours:
        past, largest, why = compare(normal / "pictures" / (name + ".png"), paths / "pictures" / (name + ".png"),
                                     paths / "pictures" / (name + DIFFERENCE + ".png"))
        if why:
            return "%s on %s: the picture %s of the normal run and of the new path: %s" % (stop, renderer, name, why)
        if past:
            return ("%s on %s: the picture %s differs between the normal run and the new path of %s: %d pixels past %d, largest %d "
                    "(the difference: %s%s.png)" % (stop, renderer, name, groups, past, TOLERANCE, largest, name, DIFFERENCE))
    same, text = step_hash.compare_runs(paths, normal)
    if not same:
        return "%s on %s: the step hashes with the new path of %s and of the normal run: %s" % (stop, renderer, groups, text)
    return None


def held_results(work, suite_dir, normal_work, normal_suite_dir, renderer, results, groups):
    """`results` {test: (kind, message)} of the second run with each test that passed and does not match the same test of the
    normal run (normal_work, normal_suite_dir) made a fail."""
    out = dict(results)
    for test, (kind, _) in results.items():
        if kind != "pass":
            continue
        normal = pathlib.Path(normal_work) / "runs" / normal_suite_dir / test / renderer
        paths = pathlib.Path(work) / "runs" / suite_dir / test / renderer
        fault = judge_run(normal, paths, picture_tool.stop_name(suite_dir, test), renderer, groups)
        if fault:
            out[test] = ("fail", fault)
    return out
