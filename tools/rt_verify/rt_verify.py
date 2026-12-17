"""rt_verify.py: the ray-traced pictures of the 16 stops against their 1024-sample references (RT-ZERO-CIRCLE-SPEC 5).

    python -X utf8 -I tools/rt_verify/rt_verify.py --rt-dir DIR --ref-dir DIR [--denoiser rr|builtin]
                                                   [--report OUT.json] [--only STOP[,STOP]]

Each stop of stops.tsv needs <stop>.pfm, .png or .ppm in both folders (the same frame, the same size). A stop passes when
every figure is inside LIMITS: mean luminance and chroma (energy and hue against the reference), SSIM and PSNR (the
picture's structure), fireflies the reference has not, the worst tile's luminance (light moved, which the mean hides),
the total light's ratio, and for a `snell` stop the angle of Snell's window. A missing, mis-sized or non-finite picture
fails its stop.

Temporal stability (RT-ZERO-CIRCLE-SPEC 5.2 item 2). The `gates` column of stops.tsv names what else a stop needs, and
the frames sit under --rt-dir next to the stop's picture:

    <rt-dir>/<stop>/still/   `flicker`: at least 8 consecutive frames (pfm, png or ppm, in numeric order of their names)
                             from a still camera. Mean temporal flicker, measured as tools/rt-eval/flickppm.py does,
                             in 8-bit luminance levels, must be under 0.35 with --denoiser rr (DLSS Ray Reconstruction,
                             the transformer model) and under 0.65 with --denoiser builtin (the default, the weaker one).
    <rt-dir>/<stop>/cut/     `cut`: frames spanning one camera cut, and cut.txt beside them: one whole number, the index
                             (from 0) of the first frame of the new shot (lines starting with # are notes). At least 16
                             frames from the cut on. Frames from the cut on whose mean luminance is over 1 % or whose
                             chroma is over 0.5 points off the settled value (the mean of the last 8 frames) are swings;
                             the stop passes at 0.
    <rt-dir>/<stop>/fresh.*  `cut` too: the new shot's first frame from the same run made with no history at any frame
                             (--diagnostics rt-no-history). The new shot's first frame must be it: at most 20 pixels a
                             million more than 8 levels off in a channel (a history kept across the cut shows the old
                             shot's light).

What the pictures are is judged before what they show: a reference that is the live picture to the last bit (its run drew
the live look), two still frames that are one picture, a picture held after the cut, and rows the window cut off are no
pictures of what was asked. So is a picture of a run that failed: a run's result.json and run.log stand beside its
pictures (capture.py puts them there), and what they say is read wherever they are. --need-runs: both must be there.

    <rt-dir>/<stop>/run/            the run of the stop's picture and its still frames
    <rt-dir>/<stop>/run-cut/        the run of the cut's frames, and run-fresh/ the one of fresh.*
    <ref-dir>/<stop>/run/           the reference's: its log must say that it drew the reference

Exit 0: every stop passes; 1: a stop fails; 2: the tool could not judge (no stop table, no stop in it or named, a folder
missing, or a stop whose pictures are not what was asked, whose gate has no frames, too few, frames of two sizes, a bad
cut.txt: a missing gate is never a pass). numpy and Pillow only.
"""
import argparse
import hashlib
import json
import math
import pathlib
import re
import sys

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import metrics  # noqa: E402
import visual_loop  # noqa: E402

STOPS = HERE / "stops.tsv"
EXTENSIONS = (".pfm", ".png", ".ppm")
# (figure, bound, kind): kind "most" passes at or under the bound, "least" at or over it.
LIMITS = (
    ("luminance_pct", 5.0, "most"),
    ("chroma_pct", 4.0, "most"),
    ("ssim", 0.85, "least"),
    ("psnr_db", 28.0, "least"),
    ("fireflies_ppm", 20.0, "most"),
    ("tile_pct", 15.0, "most"),
    ("energy_low", 0.95, "least"),
    ("energy_high", 1.05, "most"),
)
SNELL_FOV = 120.0
SNELL_TOLERANCE = 1.5
GATES = ("flicker", "cut")
STILL_DIR, CUT_DIR, CUT_FILE, FRESH = "still", "cut", "cut.txt", "fresh"
# A mean over fewer frames than this is too noisy to judge a flicker of a third of a level by.
MIN_STILL_FRAMES = 8
# The runs whose pictures a stop is judged by (the folders beside them), the gate each is for, and which look it drew.
RUNS = (("rt", "run", "", "live"), ("ref", "run", "", "reference"), ("rt", "run-cut", "cut", "live"), ("rt", "run-fresh", "cut", "live"))
# The summary line the tracer writes while it draws the reference (core/rt_glue.cpp), and the one it writes at its start.
REFERENCE_SAID, TRACER_STARTED = "(the reference: 1024 samples, no filter)", "[rt] ray tracing started"
# A channel of 8-bit 1 in linear light: a row with none above it is black.
BLACK_ROW = 1.0 / 255.0 / 12.92
# Frames from the cut on: the last SETTLE_FRAMES settle the value, as many again before it show the settling.
MIN_FRAMES_AFTER_CUT = 2 * metrics.SETTLE_FRAMES


def read_stops(path=STOPS):
    """The rows of the stop table. A sixth cell, `gates`, lists the stability gates of the stop (comma separated, from
    GATES; `-` or empty: none); a row of five cells has none."""
    rows = []
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cells = line.split("\t")
        if cells[0] == "stop":
            continue
        if len(cells) not in (5, 6):
            raise ValueError("%s: a row of %d cells (5 or 6 needed): %r" % (path, len(cells), line))
        row = dict(zip(("stop", "title", "tests", "replay", "check", "gates"), cells + [""] * (6 - len(cells))))
        gates = [g.strip() for g in row["gates"].split(",") if g.strip() not in ("", "-")]
        unknown = [g for g in gates if g not in GATES]
        if unknown:
            raise ValueError("%s: stop %s: no gate %s (the gates are %s)" % (path, row["stop"], ", ".join(unknown), ", ".join(GATES)))
        row["gates"] = ",".join(gates)
        rows.append(row)
    names = [r["stop"] for r in rows]
    if len(set(names)) != len(names):
        raise ValueError("%s: a stop named twice" % path)
    return rows


def find(folder, stop):
    for ext in EXTENSIONS:
        p = pathlib.Path(folder) / (stop + ext)
        if p.is_file():
            return p
    return None


def figures(test, ref):
    ratio = metrics.energy_ratio(test, ref)
    return {
        "luminance_pct": metrics.mean_luminance_error_pct(test, ref),
        "chroma_pct": metrics.chroma_error_pct(test, ref),
        "ssim": metrics.ssim(test, ref),
        "psnr_db": metrics.psnr(test, ref),
        "fireflies_ppm": metrics.fireflies_per_million(test, ref),
        "tile_pct": metrics.worst_tile_error_pct(test, ref),
        "energy_low": ratio,
        "energy_high": ratio,
    }


def judge(row, rt_dir, ref_dir):
    """One stop's result: {"stop", "pass", "why": [...], "figures": {...}}."""
    stop = row["stop"]
    out = {"stop": stop, "pass": False, "why": [], "figures": {}}
    rt_path, ref_path = find(rt_dir, stop), find(ref_dir, stop)
    if rt_path is None or ref_path is None:
        out["why"].append("no %s picture" % ("ray-traced" if rt_path is None else "reference"))
        return out
    test, ref = metrics.read_linear(rt_path), metrics.read_linear(ref_path)
    if test.shape != ref.shape:
        out["why"].append("sizes differ: %s and %s" % (test.shape[1::-1], ref.shape[1::-1]))
        return out
    if not metrics.finite(test) or not metrics.finite(ref):
        out["why"].append("a pixel is not a finite number (%s)" % ("ray-traced" if not metrics.finite(test) else "reference"))
        return out
    f = figures(test, ref)
    for name, bound, kind in LIMITS:
        value = f[name]
        bad = value > bound if kind == "most" else value < bound
        if bad:
            out["why"].append("%s %.4g %s %.4g" % (name, value, "over" if kind == "most" else "under", bound))
    if row["check"] == "snell":
        angle = metrics.snell_window_degrees(test, SNELL_FOV)
        f["snell_degrees"] = angle
        if angle is None:
            out["why"].append("no Snell's window seen")
        elif abs(angle - metrics.SNELL_DEGREES) > SNELL_TOLERANCE:
            out["why"].append("Snell's window %.2f degrees, not %.2f +- %.1f" % (angle, metrics.SNELL_DEGREES, SNELL_TOLERANCE))
    out["figures"] = {k: (None if v is None else (v if math.isfinite(v) else "inf")) for k, v in f.items()}
    out["pass"] = not out["why"]
    return out


def frame_files(folder):
    """The pictures of a folder in numeric order of their names (frame2 before frame10), None if there is no folder."""
    folder = pathlib.Path(folder)
    if not folder.is_dir():
        return None
    files = [p for p in folder.iterdir() if p.is_file() and p.suffix.lower() in EXTENSIONS]
    return sorted(files, key=lambda p: [int(t) if t.isdigit() else t for t in re.split(r"(\d+)", p.name.lower())])


def read_cut(folder):
    """The cut frame index of <folder>/cut.txt: the first whole number on a line not starting with #."""
    text = (pathlib.Path(folder) / CUT_FILE).read_text(encoding="utf-8")
    lines = [l.strip() for l in text.splitlines() if l.strip() and not l.strip().startswith("#")]
    if len(lines) != 1 or not re.fullmatch(r"\d+", lines[0]):
        raise ValueError("%s is not one whole number (the first frame of the new shot)" % CUT_FILE)
    return int(lines[0])


def alike(frames):
    """The first two frames that are one picture, or None. Every traced frame has noise of its own."""
    seen = {}
    for i, frame in enumerate(frames):
        mark = hashlib.sha256(np.ascontiguousarray(frame)).digest()
        if mark in seen:
            return seen[mark], i
        seen[mark] = i
    return None


def what_pictures(row, rt_dir, ref_dir):
    """Why the stop's two pictures cannot be a ray-traced picture and its reference (judge() says what is missing)."""
    rt_path, ref_path = find(rt_dir, row["stop"]), find(ref_dir, row["stop"])
    if rt_path is None or ref_path is None:
        return []
    test, ref = metrics.read_linear(rt_path), metrics.read_linear(ref_path)
    if test.shape != ref.shape:
        return []
    faults = []
    if np.array_equal(test, ref):
        faults.append("the reference is the ray-traced picture to the last bit: its run drew the live look")
    cut = int(((test.max((1, 2)) <= BLACK_ROW) & (ref.max((1, 2)) > BLACK_ROW)).sum())
    if cut:
        faults.append("%d rows of the ray-traced picture are black and the reference's are not" % cut)
    return faults


def what_run(folder, look):
    """Why the run kept in `folder` is no passed run that drew `look` ("live" or "reference"), and its program and renderer."""
    faults = visual_loop.result_faults(folder)
    log = folder / "run.log"
    text = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
    if not text:
        return faults + ["the run left no run.log"], None
    seen = visual_loop.observed(folder)
    if seen["device_lost"]:
        faults.append("the graphics device was lost")
    if not seen["started"] or seen["gave_up"] or not seen["passes"]:
        faults.append("the tracer did not draw (a fallback picture)")
    if seen["refused"]:
        faults.append("%d of the tracer's passes were refused" % seen["refused"])
    if seen["software"] != "0":
        faults.append("the run does not say it drew on a hardware adapter")
    if not seen["ended"]:
        faults.append("run.log stops before the game's own last line")
    if (REFERENCE_SAID in text) != (look == "reference"):
        faults.append("its log does not say that it drew the reference" if look == "reference" else "its log says that it drew the reference")
    try:
        result = json.loads((folder / "result.json").read_text(encoding="utf-8"))
        made = (result.get("renderer"), tuple(sorted((result.get("binaries") or {}).items())))
    except (OSError, ValueError, AttributeError):
        made = None
    return faults, made


def what_runs(row, rt_dir, ref_dir, needed):
    """Why the runs kept beside a stop's pictures do not stand for them; `needed`: one that is not there is a fault."""
    gates, faults, made = row.get("gates", "").split(","), [], {}
    for side, name, gate, look in RUNS:
        if gate and gate not in gates:
            continue
        folder = pathlib.Path(rt_dir if side == "rt" else ref_dir) / row["stop"] / name
        if not folder.is_dir():
            if needed:
                faults.append("no record of its run (%s/%s/%s)" % (side, row["stop"], name))
            continue
        why, by = what_run(folder, look)
        faults += ["%s/%s/%s: %s" % (side, row["stop"], name, w) for w in why]
        made[side + "/" + name] = by
    if len(set(made.values())) > 1:
        faults.append("its pictures are of two programs or renderers (%s)" % ", ".join(sorted(made)))
    return faults


def judge_flicker(folder, denoiser, out):
    files = frame_files(folder)
    if files is None:
        out["bad_input"].append("no folder %s for the flicker gate" % folder)
        return
    if len(files) < MIN_STILL_FRAMES:
        out["bad_input"].append("%d still frames in %s (%d needed)" % (len(files), folder, MIN_STILL_FRAMES))
        return
    frames, finite = [], True
    for path in files:
        if path.suffix.lower() == ".pfm":
            linear = metrics.read_pfm(path)
            finite = finite and metrics.finite(linear)
            frames.append(metrics.display8(linear))
        else:
            frames.append(metrics.read_display8(path))
    if len({fr.shape for fr in frames}) != 1:
        out["bad_input"].append("the still frames in %s are of different sizes" % folder)
        return
    same = alike(frames)
    if same is not None:
        out["bad_input"].append("the still frames %s and %s in %s are one picture: it was never drawn again" % (files[same[0]].name, files[same[1]].name, folder))
        return
    limit = metrics.FLICKER_LIMITS[denoiser]
    value = metrics.flicker_levels(frames)
    out["figures"]["flicker_levels"] = value
    out["figures"]["flicker_limit"] = limit
    if not finite:
        out["why"].append("a still frame has a pixel that is not a finite number")
    if not value < limit:
        out["why"].append("flicker %.3g levels, not under %.3g (%s)" % (value, limit, denoiser))


def judge_cut(folder, out):
    files = frame_files(folder)
    if files is None:
        out["bad_input"].append("no folder %s for the cut gate" % folder)
        return
    try:
        cut = read_cut(folder)
    except (OSError, ValueError) as error:
        out["bad_input"].append("%s: %s" % (folder, error))
        return
    if cut < 1 or len(files) - cut < MIN_FRAMES_AFTER_CUT:
        out["bad_input"].append("%s: a cut at frame %d of %d (frame 1 or later, and %d frames from the cut on, are needed)" % (
            folder, cut, len(files), MIN_FRAMES_AFTER_CUT))
        return
    stats, finite, shapes, before = [], True, set(), None
    for i, path in enumerate(files):
        linear = metrics.read_linear(path)
        if i >= cut and before is not None and np.array_equal(before, linear):
            out["bad_input"].append("the cut frame %s in %s is the one before it: the picture was held" % (path.name, folder))
            return
        before = linear
        shapes.add(linear.shape)
        finite = finite and metrics.finite(linear)
        stats.append(metrics.frame_stats(np.nan_to_num(linear, nan=0.0, posinf=0.0, neginf=0.0)))
    if len(shapes) != 1:
        out["bad_input"].append("the cut frames in %s are of different sizes" % folder)
        return
    s = metrics.swing(stats, cut)
    out["figures"].update(cut_frame=cut, cut_swing_frames=len(s["frames"]), cut_swing_at=s["frames"],
                          cut_luminance_pct_max=s["luminance_pct_max"], cut_chroma_points_max=s["chroma_points_max"])
    if not finite:
        out["why"].append("a cut frame has a pixel that is not a finite number")
    judge_fresh(folder, files[cut], next(iter(shapes)), out)
    if s["frames"]:
        out["why"].append("%d frames swing after the cut (frames %s; luminance up to %.2f %%, chroma up to %.2f points off)" % (
            len(s["frames"]), ", ".join(map(str, s["frames"])), s["luminance_pct_max"], s["chroma_points_max"]))


def judge_fresh(folder, first, shape, out):
    """The new shot's first frame (`first`) against the history-free frame beside the cut folder."""
    fresh = find(pathlib.Path(folder).parent, FRESH)
    if fresh is None:
        out["bad_input"].append("no %s beside %s (the new shot's first frame with no history)" % (FRESH, folder))
        return
    linear = metrics.read_linear(fresh)
    if linear.shape != shape:
        out["bad_input"].append("%s is not the cut frames' size" % fresh)
        return
    if not metrics.finite(linear):
        out["why"].append("the history-free frame has a pixel that is not a finite number")
    clean = lambda x: np.nan_to_num(x, nan=0.0, posinf=0.0, neginf=0.0)
    ppm = metrics.fresh_mismatch_ppm(clean(metrics.read_linear(first)), clean(linear))
    out["figures"]["cut_fresh_ppm"] = ppm
    if not ppm <= metrics.FRESH_PPM:
        out["why"].append("the new shot's first frame is not the history-free one: %.0f pixels a million over %d levels off "
                          "(%g allowed): history kept across the cut" % (ppm, metrics.FRESH_LEVELS, metrics.FRESH_PPM))


def judge_stability(row, rt_dir, denoiser="builtin"):
    """The stability gates of a stop: {"bad_input": [...], "why": [...], "figures": {...}}. bad_input: the frames a gate
    needs are not there or cannot be read (exit 2); why: the gate's figures are over their limits (exit 1)."""
    out = {"bad_input": [], "why": [], "figures": {}}
    gates = [g for g in row.get("gates", "").split(",") if g]
    try:
        if "flicker" in gates:
            judge_flicker(pathlib.Path(rt_dir) / row["stop"] / STILL_DIR, denoiser, out)
        if "cut" in gates:
            judge_cut(pathlib.Path(rt_dir) / row["stop"] / CUT_DIR, out)
    except (OSError, ValueError) as error:  # a picture that does not read
        out["bad_input"].append("unreadable frame: %s" % error)
    return out


def judge_stop(row, rt_dir, ref_dir, denoiser="builtin", need_runs=False):
    """judge() and judge_stability() in one result. "bad_input" lists what could not be judged: pictures that are not what
    was asked, runs that failed, and what the stop's gates miss."""
    out = judge(row, rt_dir, ref_dir)
    st = judge_stability(row, rt_dir, denoiser)
    st["bad_input"] = what_pictures(row, rt_dir, ref_dir) + what_runs(row, rt_dir, ref_dir, need_runs) + st["bad_input"]
    out["why"] += st["why"] + ["bad input: " + b for b in st["bad_input"]]
    out["bad_input"] = st["bad_input"]
    out["figures"].update(st["figures"])
    out["pass"] = not out["why"]
    return out


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--rt-dir", required=True,
                   help="the ray-traced pictures <stop>.pfm|png|ppm, and the stability frames <stop>/still/ and <stop>/cut/")
    p.add_argument("--ref-dir", required=True)
    p.add_argument("--denoiser", choices=sorted(metrics.FLICKER_LIMITS), default="builtin",
                   help="sets the still-camera flicker limit: rr = DLSS Ray Reconstruction transformer, under %.2f levels; "
                        "builtin = the built-in denoiser, under %.2f levels (default, the weaker denoiser)" % (
                            metrics.FLICKER_LIMITS["rr"], metrics.FLICKER_LIMITS["builtin"]))
    p.add_argument("--stops", default=str(STOPS))
    p.add_argument("--only", default="")
    p.add_argument("--report", default="")
    p.add_argument("--need-runs", action="store_true", help="every picture's run.log and result.json must stand beside it")
    args = p.parse_args(argv)
    for folder in (args.rt_dir, args.ref_dir):
        if not pathlib.Path(folder).is_dir():
            print("rt_verify: no folder %s" % folder)
            return 2
    try:
        rows = read_stops(args.stops)
    except (OSError, ValueError) as error:
        print("rt_verify: the stop table: %s" % error)
        return 2
    if args.only:
        wanted = {s.strip() for s in args.only.split(",") if s.strip()}
        unknown = wanted - {r["stop"] for r in rows}
        if unknown:
            print("rt_verify: no stop %s" % ", ".join(sorted(unknown)))
            return 2
        rows = [r for r in rows if r["stop"] in wanted]
    if not rows:
        print("rt_verify: no stop to judge")
        return 2
    results = [judge_stop(r, args.rt_dir, args.ref_dir, args.denoiser, args.need_runs) for r in rows]
    for r in results:
        f = r["figures"]
        line = ""
        if "luminance_pct" in f:
            line = "lum %.2f%% chroma %.2f%% ssim %.3f psnr %s fireflies %.1f tile %.1f%% energy %.3f" % (
                f["luminance_pct"], f["chroma_pct"], f["ssim"], f["psnr_db"] if f["psnr_db"] == "inf" else "%.1f" % f["psnr_db"],
                f["fireflies_ppm"], f["tile_pct"], f["energy_low"])
        if "flicker_levels" in f:
            line += " flicker %.3f/%.2f" % (f["flicker_levels"], f["flicker_limit"])
        if "cut_swing_frames" in f:
            line += " cut swings %d" % f["cut_swing_frames"]
        if "cut_fresh_ppm" in f:
            line += " fresh %.1f ppm" % f["cut_fresh_ppm"]
        status = "pass" if r["pass"] else ("BAD INPUT" if r["bad_input"] else "FAIL")
        print("%-22s %s  %s%s" % (r["stop"], status, line.strip(), "" if r["pass"] else "  (" + "; ".join(r["why"]) + ")"))
    unjudged = [r["stop"] for r in results if r["bad_input"]]
    failed = [r["stop"] for r in results if not r["pass"] and not r["bad_input"]]
    print("rt_verify: %d of %d stops pass%s%s" % (sum(r["pass"] for r in results), len(results), "" if not failed else "; failed: " + ", ".join(failed),
                                                 "" if not unjudged else "; could not judge: " + ", ".join(unjudged)))
    if args.report:
        pathlib.Path(args.report).write_text(json.dumps({"denoiser": args.denoiser, "stops": results}, indent=1), encoding="utf-8")
    return 2 if unjudged else (1 if failed else 0)


if __name__ == "__main__":
    sys.exit(main())
