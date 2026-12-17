"""rt_verify_test.py: rt_verify.py passes a picture equal to its reference or within a denoiser's noise, and refuses each
fault its figures are for: light gained, a hue shift, a blur, fireflies, light moved between tiles, a wrong Snell's
window, a missing, mis-sized or non-finite picture; and the stability gates: a still camera's flicker over the limit of
its denoiser, a camera cut whose exposure or colour swings after it, frames missing; and pictures that are
not what was asked: the reference a copy, a still frame kept twice, a picture held, rows cut off, a run that failed or drew
the other look. Then each figure is broken in turn (a planted fault in the tool) and the case it is for must stop being
refused.

    python -X utf8 -I tools/rt_verify/tests/rt_verify_test.py
"""
import contextlib
import io
import json
import math
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

import numpy as np

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent
TREE = TOOL.parent.parent
sys.path.insert(0, str(TOOL))
import metrics  # noqa: E402
import rt_verify  # noqa: E402

FAILS = []


def check(ok, what):
    print(("ok   " if ok else "FAIL ") + what)
    if not ok:
        FAILS.append(what)


def scene(h=128, w=192, seed=7):
    """A linear HDR picture: a sky gradient, a lit ground with texture, a bright highlight and a dark shape."""
    rng = np.random.default_rng(seed)
    y, x = np.mgrid[0:h, 0:w] / np.array([h, w])[:, None, None]
    img = np.zeros((h, w, 3))
    img[..., 0] = 0.25 + 0.3 * y
    img[..., 1] = 0.35 + 0.2 * y
    img[..., 2] = 0.6 - 0.2 * y
    ground = y > 0.55
    texture = 0.15 * rng.random((h, w))
    img[ground] = np.stack([0.18 + texture, 0.32 + texture, 0.08 + 0.5 * texture], axis=-1)[ground]
    img[20:30, 140:150] = 3.0  # a highlight (HDR)
    img[70:100, 30:70] *= 0.15  # a shadowed shape
    return img


def write(folder, stop, img, ext=".pfm"):
    if ext == ".pfm":
        metrics.write_pfm(pathlib.Path(folder) / (stop + ext), img)
    else:
        from PIL import Image
        Image.fromarray((metrics.linear_to_srgb(img) * 255 + 0.5).astype(np.uint8)).save(pathlib.Path(folder) / (stop + ext))


def live(img, seed=21):
    """The picture as a real run draws it: its own noise, so it is never its reference to the last bit."""
    return np.clip(img * (1 + 0.004 * np.random.default_rng(seed).standard_normal(img.shape)), 0, None)


def judge_pair(test, ref, check_kind="", ext=".pfm"):
    with tempfile.TemporaryDirectory() as d:
        rt, rf = pathlib.Path(d, "rt"), pathlib.Path(d, "ref")
        rt.mkdir()
        rf.mkdir()
        if test is not None:
            write(rt, "s", test, ext)
        write(rf, "s", ref, ext)
        return rt_verify.judge({"stop": "s", "check": check_kind}, rt, rf)


def refused_for(result, figure):
    return (not result["pass"]) and any(w.startswith(figure) for w in result["why"])


def snell_picture(half_angle, fov=120.0, h=240, w=240):
    """Looking straight up from under water: inside the window the sky (bright), outside it the seabed reflected (dark)."""
    focal = (w / 2.0) / math.tan(math.radians(fov) / 2.0)
    yy, xx = np.indices((h, w))
    r = np.hypot(xx - (w - 1) / 2.0, yy - (h - 1) / 2.0)
    inside = r < focal * math.tan(math.radians(half_angle))
    img = np.empty((h, w, 3))
    img[...] = (0.02, 0.05, 0.06)
    img[inside] = (0.7, 0.85, 1.0)
    return img


def cases():
    """(name, test picture, reference, check kind, figure that must refuse it or None for a pass)."""
    ref = scene()
    rng = np.random.default_rng(3)
    lum = metrics.luminance(ref)[..., None]
    out = [
        ("the same picture passes", ref.copy(), ref, "", None),
        ("a denoiser's small noise passes", np.clip(ref * (1 + 0.01 * rng.standard_normal(ref.shape)), 0, None), ref, "", None),
        ("light gained (+10 %) is refused", ref * 1.10, ref, "", "luminance_pct"),
    ]
    hue = ref.copy()
    hue[..., 0] *= 1.12
    hue[..., 2] *= 0.88
    hue *= (lum / metrics.luminance(hue)[..., None])  # the same luminance at every pixel
    out.append(("a hue shift with the light kept is refused", hue, ref, "", "chroma_pct"))
    blur = ref.copy()
    for _ in range(4):
        blur = (np.roll(blur, 1, 0) + np.roll(blur, -1, 0) + np.roll(blur, 1, 1) + np.roll(blur, -1, 1) + blur) / 5.0
    out.append(("a blurred picture is refused", blur, ref, "", "ssim"))
    flies = ref.copy()
    pts = rng.integers(0, [ref.shape[0], ref.shape[1]], size=(60, 2))
    flies[pts[:, 0], pts[:, 1]] = 40.0
    out.append(("fireflies are refused", flies, ref, "", "fireflies_ppm"))
    out.append(("fireflies the reference has too pass", flies, flies.copy(), "", None))
    moved = ref.copy()
    moved[:16, :24] *= 2.5  # one tile of the 8 x 8 grid too bright
    moved *= ref.sum() / moved.sum()
    out.append(("light moved into one tile is refused", moved, ref, "", "tile_pct"))
    out.append(("Snell's window of 48.6 degrees passes", snell_picture(metrics.SNELL_DEGREES), snell_picture(metrics.SNELL_DEGREES), "snell", None))
    out.append(("Snell's window of 41 degrees is refused", snell_picture(41.0), snell_picture(41.0), "snell", "Snell's window"))
    flat = np.full((240, 240, 3), 0.3)
    out.append(("no Snell's window is refused", flat, flat, "snell", "no Snell's window"))
    return out


def run_cases():
    for name, test, ref, kind, figure in cases():
        r = judge_pair(test, ref, kind)
        if figure is None:
            check(r["pass"], "%s (%s)" % (name, "; ".join(r["why"]) or "passed"))
        else:
            check(refused_for(r, figure), "%s (%s)" % (name, "; ".join(r["why"]) or "passed"))


def other_faults():
    ref = scene()
    r = judge_pair(None, ref)
    check(not r["pass"] and r["why"] == ["no ray-traced picture"], "a missing picture fails its stop")
    r = judge_pair(scene(h=120), ref)
    check(not r["pass"] and r["why"][0].startswith("sizes differ"), "pictures of two sizes fail")
    nan = ref.copy()
    nan[5, 5, 1] = np.nan
    r = judge_pair(nan, ref)
    check(not r["pass"] and "finite" in r["why"][0], "a pixel that is not a number fails")
    r = judge_pair(ref, ref, ext=".png")
    check(r["pass"] and r["figures"]["psnr_db"] == "inf", "8-bit PNG pictures are read (sRGB decoded)")
    with tempfile.TemporaryDirectory() as d:
        p = pathlib.Path(d, "x.pfm")
        metrics.write_pfm(p, ref)
        back = metrics.read_pfm(p)
        check(back.shape == ref.shape and np.allclose(back, ref, atol=1e-6) and back[0, 0, 2] > back[-1, 0, 2],
              "a PFM reads back as written, top row first")
    deg = metrics.snell_window_degrees(snell_picture(metrics.SNELL_DEGREES), 120.0)
    check(deg is not None and abs(deg - metrics.SNELL_DEGREES) < 0.5, "Snell's window is measured within half a degree (%.2f)" % (deg or -1))


def exit_codes():
    with tempfile.TemporaryDirectory() as d:
        rt, rf = pathlib.Path(d, "rt"), pathlib.Path(d, "ref")
        rt.mkdir()
        rf.mkdir()
        table = pathlib.Path(d, "stops.tsv")
        table.write_text("stop\ttitle\ttests\treplay\tcheck\na\tA\tt\t-\t\nb\tB\tt\t-\t\n", encoding="utf-8")
        ref = scene()
        for s in "ab":
            write(rf, s, ref)
            write(rt, s, live(ref))
        report = pathlib.Path(d, "r.json")
        check(rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table), "--report", str(report)]) == 0
              and report.is_file(), "every stop passing exits 0 and writes the report")
        write(rt, "b", ref * 1.2)
        check(rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table)]) == 1, "a failed stop exits 1")
        check(rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table), "--only", "a"]) == 0,
              "--only judges the stops named")
        check(rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table), "--only", "z"]) == 2,
              "--only with an unknown stop exits 2")
        check(rt_verify.main(["--rt-dir", str(pathlib.Path(d, "none")), "--ref-dir", str(rf), "--stops", str(table)]) == 2,
              "a missing folder exits 2")
        table.write_text("stop\ttitle\na\tA\n", encoding="utf-8")
        check(rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table)]) == 2, "a malformed table exits 2")


def shipped_table():
    rows = rt_verify.read_stops()
    check(len(rows) == 16, "stops.tsv has the 16 stops of RT-ZERO-CIRCLE-SPEC 5.1")
    check([r["stop"] for r in rows if r["check"] == "snell"] == ["06-beach-bowl-under"], "the under-water stop alone checks Snell's window")
    replays = [r["replay"] for r in rows if r["replay"] != "-"]
    missing = [n for n in replays if not (TREE / "tests" / "replays" / (n + ".tsv")).is_file()]
    check(not missing, "every replay a stop names is in tests/replays (%s)" % (", ".join(missing) or "all there"))

# --- temporal stability ------------------------------------------------------------------------------------------------

STILL_W, STILL_H, STILL_N = 960, 64, 12


def still_base():
    yy, xx = np.mgrid[0:STILL_H, 0:STILL_W]
    return np.stack([60 + 100 * xx / STILL_W, 90 + 80 * yy / STILL_H, 120 + 0 * xx], axis=-1)


def still_frames(sigma, n=STILL_N, seed=1):
    """n 8-bit frames of one still picture, each with its own noise of `sigma` levels on every channel."""
    rng = np.random.default_rng(seed)
    base = still_base()
    return [np.clip(np.rint(base + rng.normal(0, sigma, base.shape)), 0, 255).astype(np.uint8) for _ in range(n)]


def put_frames(folder, frames, name="present_%d", ext=".png"):
    """Write 8-bit frames (uint8) or linear frames (float, as PFM) to a folder, creating it."""
    from PIL import Image
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    for i, fr in enumerate(frames):
        path = folder / ((name % i) + ext)
        if ext == ".pfm":
            metrics.write_pfm(path, fr)
        else:
            Image.fromarray(fr).save(path)


def stability(gates, build, denoiser="builtin"):
    """judge_stability of a stop `s` whose frames `build(rt_dir)` writes."""
    with tempfile.TemporaryDirectory() as d:
        rt = pathlib.Path(d, "rt")
        rt.mkdir()
        build(rt)
        return rt_verify.judge_stability({"stop": "s", "gates": gates}, rt, denoiser)


def still_result(frames, denoiser, ext=".png"):
    return stability("flicker", lambda rt: put_frames(rt / "s" / "still", frames, ext=ext), denoiser)


def flicker_refused(result):
    return any(w.startswith("flicker") for w in result["why"])


def flicker_cases():
    """(name, sigma, denoiser, whether the flicker gate must refuse it). Measured: 0.3 -> 0.28 levels, 0.5 -> 0.42,
    0.8 -> 0.62, 1.0 -> 0.76, 1.2 -> 0.90 (flicker_levels of still_frames)."""
    return [
        ("a still sequence at 0.28 levels passes with rr (limit 0.35)", 0.3, "rr", False),
        ("a still sequence at 0.42 levels is refused with rr (limit 0.35)", 0.5, "rr", True),
        ("a still sequence at 0.42 levels passes with builtin (limit 0.65)", 0.5, "builtin", False),
        ("a still sequence at 0.62 levels passes with builtin", 0.8, "builtin", False),
        ("a still sequence at 0.76 levels is refused with builtin", 1.0, "builtin", True),
        ("a still sequence at 0.90 levels is refused with rr", 1.2, "rr", True),
        ("a still sequence at 0.19 levels passes with both", 0.2, "rr", False),
    ]


def run_flicker_cases():
    for name, sigma, denoiser, refuse in flicker_cases():
        r = still_result(still_frames(sigma), denoiser)
        value = r["figures"].get("flicker_levels", -1)
        check(not r["bad_input"] and flicker_refused(r) == refuse, "%s (%.3f levels)" % (name, value))
    r = still_result(still_frames(0.2), "builtin")
    check(not r["why"] and r["figures"]["flicker_limit"] == 0.65, "the default limit is builtin's 0.65")
    r = still_result(still_frames(0.2), "rr")
    check(r["figures"]["flicker_limit"] == 0.35, "rr's limit is 0.35 levels")
    # The same noise as PFM (linear light) frames reads through the display form.
    lin = [metrics.srgb_to_linear(fr / 255.0) for fr in still_frames(0.5)]
    rp = still_result(lin, "rr", ext=".pfm")
    check(flicker_refused(rp) and 0.35 < rp["figures"]["flicker_levels"] < 0.65, "PFM still frames are measured too (%.3f)" % rp["figures"]["flicker_levels"])


def flickppm_number(frames, scale_w=None):
    """The mean flickppm.py prints for these frames written as present_N.ppm."""
    from PIL import Image
    with tempfile.TemporaryDirectory() as d:
        snap = pathlib.Path(d, "snap")
        snap.mkdir()
        for i, fr in enumerate(frames):
            Image.fromarray(fr).save(snap / ("present_%d.ppm" % i))
        cmd = [sys.executable, "-I", "-X", "utf8", str(TREE / "tools" / "rt-eval" / "flickppm.py"), str(snap), str(pathlib.Path(d, "out"))]
        if scale_w:
            cmd.append(str(scale_w))
        out = subprocess.run(cmd, capture_output=True, text=True, check=True).stdout
        return float(re.search(r"mean ([0-9.]+)", out).group(1))


def flicker_agrees_with_flickppm():
    ours = lambda fr, **k: metrics.flicker_levels(fr, **k)
    frames = still_frames(0.8)
    a, b = flickppm_number(frames), ours(frames)
    check(abs(a - b) < 6e-4, "flicker agrees with flickppm.py at its 960 width (%.4f and %.4f)" % (b, a))
    small = [fr[:, :320][::2] for fr in still_frames(0.9)]  # 320 x 32: flickppm scales it up to 960
    a, b = flickppm_number(small), ours(small)
    check(abs(a - b) < 6e-4, "flicker agrees with flickppm.py on frames it scales up (%.4f and %.4f)" % (b, a))
    a, b = flickppm_number(small, 160), ours(small, width=160)
    check(abs(a - b) < 6e-4, "flicker agrees with flickppm.py at another width (%.4f and %.4f)" % (b, a))
    # The gate reads present_N.ppm in numeric order (2 before 10) and gives the same number as the tool.
    r = still_result(frames, "builtin", ext=".ppm")
    check(abs(r["figures"]["flicker_levels"] - flickppm_number(frames)) < 6e-4, "the gate on present_N.ppm frames gives flickppm.py's number")
    # Order matters to the measure: frame 10 and 11 read after 9, not after 1.
    wild = still_frames(0.2)
    wild[10] = np.clip(wild[10].astype(int) + 40, 0, 255).astype(np.uint8)
    r = still_result(wild, "builtin", ext=".ppm")
    check(abs(r["figures"]["flicker_levels"] - flickppm_number(wild)) < 6e-4, "frames 10 and 11 are read after 9 (numeric order)")


def exit_without_frames():
    """The exit code for a stop whose pictures are right and whose gates have no frames at all."""
    with tempfile.TemporaryDirectory() as d:
        rt, rf = pathlib.Path(d, "rt"), pathlib.Path(d, "ref")
        rt.mkdir()
        rf.mkdir()
        table = pathlib.Path(d, "stops.tsv")
        table.write_text("stop\ttitle\ttests\treplay\tcheck\tgates\na\tA\tt\t-\t\tflicker,cut\n", encoding="utf-8")
        write(rf, "a", scene())
        write(rt, "a", live(scene()))
        return rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table)])


def missing_frames():
    check(exit_without_frames() == 2, "a stop with right pictures and no stability frames exits 2, not 0")
    r = stability("flicker", lambda rt: None)
    check(r["bad_input"] and not r["why"], "no still folder is bad input, not a pass")
    r = stability("flicker", lambda rt: put_frames(rt / "s" / "still", still_frames(0.2, n=rt_verify.MIN_STILL_FRAMES - 1)))
    check(r["bad_input"], "too few still frames are bad input")
    mixed = still_frames(0.2)
    mixed[5] = mixed[5][:, :480]
    r = stability("flicker", lambda rt: put_frames(rt / "s" / "still", mixed))
    check(r["bad_input"], "still frames of two sizes are bad input")
    r = stability("cut", lambda rt: None)
    check(r["bad_input"], "no cut folder is bad input")
    r = stability("cut", lambda rt: put_frames(rt / "s" / "cut", cut_frames(), ext=".pfm"))
    check(r["bad_input"], "cut frames without a cut.txt are bad input")
    for text, what in (("abc", "a cut.txt that is no number"), ("0", "a cut at frame 0"), ("20", "a cut with too few frames after it")):
        def build(rt, text=text):
            put_frames(rt / "s" / "cut", cut_frames(), ext=".pfm")
            (rt / "s" / "cut" / "cut.txt").write_text(text, encoding="utf-8")
        check(stability("cut", build)["bad_input"], "%s is bad input" % what)
    r = stability("flicker,cut", lambda rt: put_frames(rt / "s" / "still", still_frames(0.2)))
    check(r["bad_input"] and not flicker_refused(r), "a stop with a cut gate and no cut frames is bad input though its stills are good")
    r = stability("", lambda rt: None)
    check(not r["bad_input"] and not r["why"], "a stop with no gates needs no frames")


CUT_N, CUT_AT = 30, 10


def cut_frames(post=None, pre=None, noise=0.01, seed=11):
    """Linear frames of a camera cut at CUT_AT: the shot before, then the new shot (a different scene). `post(i, frame)`
    changes the frame i (counted from the cut) and `pre(i, frame)` the frame i before it. Per-frame noise of `noise`."""
    rng = np.random.default_rng(seed)
    a, b = scene(h=48, w=64, seed=1) * 0.5, scene(h=48, w=64, seed=2)
    frames = []
    for i in range(CUT_N):
        fr = (a if i < CUT_AT else b) * (1 + noise * rng.standard_normal(a.shape))
        if i < CUT_AT and pre:
            fr = pre(i, fr)
        if i >= CUT_AT and post:
            fr = post(i - CUT_AT, fr)
        frames.append(fr)
    return frames


def cut_result(frames, cut=CUT_AT, fresh=None):
    """The cut gate on `frames`; the history-free frame is `fresh` (the new shot's first frame itself when None)."""
    def build(rt):
        put_frames(rt / "s" / "cut", frames, name="f%03d", ext=".pfm")
        (rt / "s" / "cut" / "cut.txt").write_text("# the first frame of the new shot\n%d\n" % cut, encoding="utf-8")
        metrics.write_pfm(rt / "s" / "fresh.pfm", frames[cut] if fresh is None else fresh)
    return stability("cut", build)


def ghosted(frames, share=0.005):
    """The cut's frames with the new shot's first frame carrying the old shot's light in a corner (`share` of its pixels):
    a history kept across the cut. The history-free frame is the clean one."""
    out = [f.copy() for f in frames]
    h, w = out[CUT_AT].shape[:2]
    side = int(round(math.sqrt(share * h * w)))
    out[CUT_AT][:side, :side] = out[CUT_AT - 1][:side, :side]
    return out, frames[CUT_AT]


def run_fresh_cases():
    frames = cut_frames()
    r = cut_result(frames)
    check(not r["why"] and not r["bad_input"] and r["figures"]["cut_fresh_ppm"] == 0.0, "a new shot's first frame that is the history-free one passes")
    near = frames[CUT_AT] * 1.004  # under a level of 8-bit sRGB anywhere
    r = cut_result(frames, fresh=near)
    check(not r["why"] and r["figures"]["cut_fresh_ppm"] <= metrics.FRESH_PPM, "a history-free frame a rounding off passes (%.1f ppm)" % r["figures"]["cut_fresh_ppm"])
    ghost, clean = ghosted(frames)
    r = cut_result(ghost, fresh=clean)
    check(not r["bad_input"] and any("history" in w for w in r["why"]) and not r["figures"]["cut_swing_at"],
          "the old shot's light in 0.5 %% of the new shot's first frame is refused by the fresh frame alone (%.0f ppm)" % r["figures"]["cut_fresh_ppm"])

    def no_fresh(rt):
        put_frames(rt / "s" / "cut", frames, name="f%03d", ext=".pfm")
        (rt / "s" / "cut" / "cut.txt").write_text("%d" % CUT_AT, encoding="utf-8")
    check(bool(stability("cut", no_fresh)["bad_input"]), "cut frames with no history-free frame are bad input")
    r = cut_result(frames, fresh=frames[CUT_AT][:, :32])
    check(bool(r["bad_input"]), "a history-free frame of another size is bad input")


def exposure_swing(i, fr):
    return fr * (1.30, 1.15, 1.05)[i] if i < 3 else fr


def white_balance_drift(i, fr):
    """The colour starts 6 % off (red up, blue down, the luminance kept) and settles over 6 frames: no exposure swing."""
    k = 0.06 * max(0.0, 1 - i / 6.0)
    out = fr * np.array([1 + k, 1.0, 1 - k])
    return out * (metrics.luminance(fr).mean() / metrics.luminance(out).mean())


def cut_cases():
    """(name, frames, frames that must swing)."""
    wild_before = lambda i, fr: fr * (2.0 if i % 2 else 0.4) * np.array([1.2, 1.0, 0.8])
    return [
        ("a cut that settles at once passes", cut_frames(), []),
        ("a 3-frame exposure swing after the cut is refused, counting 3", cut_frames(post=exposure_swing), [10, 11, 12]),
        ("a white-balance drift alone after the cut is refused", cut_frames(post=white_balance_drift), None),
        ("a wild exposure and colour before the cut is not counted", cut_frames(pre=wild_before), []),
    ]


def run_cut_cases():
    for name, frames, expect in cut_cases():
        r = cut_result(frames)
        f = r["figures"]
        swings = f.get("cut_swing_at")
        if expect == []:
            check(not r["bad_input"] and not r["why"] and swings == [], "%s (max %.2f %%, %.2f points)" % (name, f["cut_luminance_pct_max"], f["cut_chroma_points_max"]))
        elif expect is not None:
            check(not r["bad_input"] and swings == expect and f["cut_swing_frames"] == 3 and any("swing" in w for w in r["why"]), "%s (%s)" % (name, swings))
        else:
            check(not r["bad_input"] and bool(swings) and f["cut_luminance_pct_max"] < 1.0 and f["cut_chroma_points_max"] > 0.5,
                  "%s (frames %s; luminance up to %.2f %%, chroma %.2f points)" % (name, swings, f["cut_luminance_pct_max"], f["cut_chroma_points_max"]))


def stability_exit_codes():
    with tempfile.TemporaryDirectory() as d:
        rt, rf = pathlib.Path(d, "rt"), pathlib.Path(d, "ref")
        rt.mkdir()
        rf.mkdir()
        table = pathlib.Path(d, "stops.tsv")
        table.write_text("stop\ttitle\ttests\treplay\tcheck\tgates\na\tA\tt\t-\t\tflicker\nb\tB\tt\t-\t\tflicker,cut\n", encoding="utf-8")
        ref = scene()
        for s in "ab":
            write(rf, s, ref)
            write(rt, s, live(ref))
        argv = ["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table)]
        put_frames(rt / "a" / "still", still_frames(0.2))
        put_frames(rt / "b" / "still", still_frames(0.2))
        check(rt_verify.main(argv + ["--only", "a"]) == 0, "a stop with good still frames exits 0")
        check(rt_verify.main(argv) == 2, "a stop with a cut gate and no cut frames exits 2")
        put_frames(rt / "b" / "cut", cut_frames(), name="f%03d", ext=".pfm")
        (rt / "b" / "cut" / "cut.txt").write_text("10", encoding="utf-8")
        metrics.write_pfm(rt / "b" / "fresh.pfm", cut_frames()[10])
        report = pathlib.Path(d, "r.json")
        check(rt_verify.main(argv + ["--report", str(report)]) == 0 and "cut_swing_frames" in report.read_text(encoding="utf-8"),
              "good still and cut frames exit 0 and the report has the figures")
        put_frames(rt / "a" / "still", still_frames(1.0))
        check(rt_verify.main(argv) == 1, "a flicker of 0.76 levels exits 1 with builtin")
        check(rt_verify.main(argv + ["--denoiser", "rr", "--only", "b"]) == 0, "--denoiser rr judges the stops with its own limit")
        put_frames(rt / "a" / "still", still_frames(0.5))
        check(rt_verify.main(argv + ["--denoiser", "rr"]) == 1 and rt_verify.main(argv) == 0, "0.42 levels: exit 1 with rr, 0 with builtin")
        put_frames(rt / "a" / "still", still_frames(1.0))
        shutil.rmtree(rt / "b" / "still")
        put_frames(rt / "b" / "still", still_frames(0.2)[:3])
        check(rt_verify.main(argv) == 2, "a stop failing and another with frames missing exits 2 (not all could be judged)")
        table.write_text("stop\ttitle\ttests\treplay\tcheck\tgates\na\tA\tt\t-\t\twobble\n", encoding="utf-8")
        check(rt_verify.main(argv) == 2, "a stop table naming an unknown gate exits 2")


def stability_table():
    rows = {r["stop"]: r for r in rt_verify.read_stops()}
    check(all("flicker" in r["gates"].split(",") for r in rows.values()), "every stop has the static flicker gate")
    check(sorted(s for s, r in rows.items() if "cut" in r["gates"].split(",")) == ["04-honeyhive-falls", "07-sea-slide-cut"],
          "the cut gate is on stop 4 and the camera-cut stop 7")
    check(rt_verify.read_stops(HERE.parent / "stops.tsv")[0]["gates"] != "", "the table's gates column is read")


# --- what the pictures and their runs are ---------------------------------------------------------------------------------

LOG = ('[gpu] adapter="NVIDIA GeForce RTX 5090" vendor=0x10de software=0\n[rt] ray tracing started\n[rt] scene built, 38 passes (0 refused)\n'
       "[rt] frame 300: 40 instances, 38 passes (0 refused), factor applied%s; pixels named 1\n[   12.000] host: the game ended\n")
PASSED = {"verdict": "pass", "kind": "pass", "exit": 0, "checks": [{"check": "the run ended", "result": "pass"}], "renderer": "d3d12",
          "binaries": {"Nebula.exe": "aa"}}


def whole_stop(d, gates="flicker", change=None, runs=True, argv=()):
    """The exit code and the words of the tool on one sound stop after `change(rt, ref)`."""
    d = pathlib.Path(d)
    rt, rf, table = d / "rt", d / "ref", d / "stops.tsv"
    for folder in (rt, rf):
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir()
    table.write_text("a\tA\tt\t-\t\t%s\n" % gates, encoding="utf-8")
    write(rf, "a", scene())
    write(rt, "a", live(scene()))
    put_frames(rt / "a" / "still", still_frames(0.2))
    if "cut" in gates:
        put_frames(rt / "a" / "cut", cut_frames(), name="f%03d", ext=".pfm")
        (rt / "a" / "cut" / "cut.txt").write_text("%d" % CUT_AT, encoding="utf-8")
        metrics.write_pfm(rt / "a" / "fresh.pfm", cut_frames()[CUT_AT])
    if runs:
        for folder, look in ((rt / "a" / "run", ""), (rf / "a" / "run", " (the reference: 1024 samples, no filter)"), (rt / "a" / "run-cut", ""), (rt / "a" / "run-fresh", "")):
            folder.mkdir(parents=True)
            (folder / "run.log").write_text(LOG % look, encoding="utf-8")
            (folder / "result.json").write_text(json.dumps(PASSED), encoding="utf-8")
    if change:
        change(rt, rf)
    said = io.StringIO()
    with contextlib.redirect_stdout(said):
        code = rt_verify.main(["--rt-dir", str(rt), "--ref-dir", str(rf), "--stops", str(table), *argv])
    return code, said.getvalue()


def log_line(side, name, old, new):
    def change(rt, rf):
        path = (rt if side == "rt" else rf) / "a" / name / "run.log"
        text = path.read_text(encoding="utf-8")
        assert old in text
        path.write_text(text.replace(old, new), encoding="utf-8")
    return change


def said_result(side, name, **facts):
    return lambda rt, rf: ((rt if side == "rt" else rf) / "a" / name / "result.json").write_text(json.dumps({**PASSED, **facts}), encoding="utf-8")


def copied_still(rt, rf):
    shutil.copyfile(rt / "a" / "still" / "present_2.png", rt / "a" / "still" / "present_7.png")


def held_cut(rt, rf):
    shutil.copyfile(rt / "a" / "cut" / "f014.pfm", rt / "a" / "cut" / "f015.pfm")


def cut_band(rt, rf):
    write(rf, "a", scene(h=512))
    picture = live(scene(h=512))
    picture[-1:] = 0.0  # one row of 512: within every figure's limit
    write(rt, "a", picture)


def faults_of_input():
    """(name, gates, the change, words the tool must say, the rule that finds it)."""
    other = {"binaries": {"Nebula.exe": "bb"}}
    return (
        ("the reference is a copy of the live picture", "flicker", lambda rt, rf: shutil.copyfile(rt / "a.pfm", rf / "a.pfm"), "to the last bit", "what_pictures"),
        ("the window cut off the lowest rows", "flicker", cut_band, "1 rows of the ray-traced picture are black", "what_pictures"),
        ("one still frame is another", "flicker", copied_still, "are one picture", "alike"),
        ("the picture was held after the cut", "flicker,cut", held_cut, "the picture was held", None),
        ("the live run failed", "flicker", said_result("rt", "run", verdict="fail", kind="crash"), "the run ended fail", "what_runs"),
        ("the live run lost the card", "flicker", log_line("rt", "run", "factor", "VK_ERROR_DEVICE_LOST factor"), "the graphics device was lost", "what_runs"),
        ("the tracer never started", "flicker", log_line("rt", "run", "[rt] ray tracing started\n", ""), "the tracer did not draw", "what_runs"),
        ("a pass of the tracer was refused", "flicker", log_line("rt", "run", "built, 38 passes (0", "built, 38 passes (2"), "2 of the tracer's passes", "what_runs"),
        ("a program drew the pictures", "flicker", log_line("rt", "run", "software=0", "software=1"), "hardware adapter", "what_runs"),
        ("the live log ends early", "flicker", log_line("rt", "run", "host: the game ended", ""), "run.log stops", "what_runs"),
        ("the reference run drew the live look", "flicker", log_line("ref", "run", " (the reference: 1024 samples, no filter)", ""), "does not say that it drew the reference", "what_runs"),
        ("the live run drew the reference", "flicker", log_line("rt", "run", "factor applied", "factor applied (the reference: 1024 samples, no filter)"), "says that it drew the reference", "what_runs"),
        ("the reference is another program's", "flicker", said_result("ref", "run", **other), "two programs or renderers", "what_runs"),
        ("the history-free run is another program's", "flicker,cut", said_result("rt", "run-fresh", **other), "two programs or renderers", "what_runs"),
        ("the run left no log", "flicker", lambda rt, rf: (rf / "a" / "run" / "run.log").unlink(), "left no run.log", "what_runs"),
    )


def run_input_faults():
    with tempfile.TemporaryDirectory() as d:
        for gates in ("flicker", "flicker,cut"):
            code, said = whole_stop(d, gates, argv=["--need-runs"])
            check(code == 0, "a sound stop with its runs passes (%s)" % gates + ("" if code == 0 else said))
        code, said = whole_stop(d, "flicker", change=lambda rt, rf: shutil.rmtree(rt / "a" / "run-cut"), argv=["--need-runs"])
        check(code == 0, "a stop without a cut gate needs no run of a cut")
        check(whole_stop(d, runs=False)[0] == 0, "pictures of no known run are judged as they are without --need-runs")
        code, said = whole_stop(d, runs=False, argv=["--need-runs"])
        check(code == 2 and "no record of its run (ref/a/run)" in said, "with --need-runs a picture of no known run is not judged")
        for name, gates, change, words, _ in faults_of_input():
            code, said = whole_stop(d, gates, change)
            check(code == 2 and words in said, "%s: exit %d%s" % (name, code, "" if words in said else " " + said))
        table = pathlib.Path(d, "empty.tsv")
        table.write_text("# none\n", encoding="utf-8")
        for what, argv in (("a table with no stop", ["--stops", str(table)]), ("--only with no name in it", ["--only", ","])):
            said = io.StringIO()
            with contextlib.redirect_stdout(said):
                code = rt_verify.main(["--rt-dir", str(pathlib.Path(d, "rt")), "--ref-dir", str(pathlib.Path(d, "ref")), "--stops", str(pathlib.Path(d, "stops.tsv")), *argv])
            check(code == 2 and "no stop to judge" in said.getvalue(), "%s exits 2" % what)
        # Each rule left out: its cases must pass the tool again, or they prove nothing about it.
        for rule, nothing in (("what_pictures", lambda *a: []), ("alike", lambda frames: None), ("what_runs", lambda *a: [])):
            real = getattr(rt_verify, rule)
            setattr(rt_verify, rule, nothing)
            try:
                left = [name for name, gates, change, _, by in faults_of_input() if by == rule and whole_stop(d, gates, change)[0] != 0]
            finally:
                setattr(rt_verify, rule, real)
            check(not left, "planted: without %s its cases pass%s" % (rule, "" if not left else ", but not " + "; ".join(left)))


def planted():
    """Each figure broken to always pass: the case it is for must no longer be refused (else that case proves nothing)."""
    by_case = {c[0]: c for c in cases()}
    plants = (
        ("mean_luminance_error_pct", lambda a, b: 0.0, "light gained (+10 %) is refused"),
        ("chroma_error_pct", lambda a, b: 0.0, "a hue shift with the light kept is refused"),
        ("ssim", lambda a, b: 1.0, "a blurred picture is refused"),
        ("fireflies_per_million", lambda a, b: 0.0, "fireflies are refused"),
        ("worst_tile_error_pct", lambda a, b: 0.0, "light moved into one tile is refused"),
        ("snell_window_degrees", lambda a, fov: metrics.SNELL_DEGREES, "Snell's window of 41 degrees is refused"),
    )
    for name, fake, case in plants:
        real = getattr(metrics, name)
        setattr(metrics, name, fake)
        try:
            _, test, ref, kind, figure = by_case[case]
            r = judge_pair(test, ref, kind)
        finally:
            setattr(metrics, name, real)
        check(not refused_for(r, figure), "planted: %s always passing, '%s' is no longer refused" % (name, case))
    planted_stability()


def planted_stability():
    """Each stability rule broken in turn; the case that proves it must stop being refused (and say so)."""
    def plant(owner, name, fake, what, still_ok):
        real = getattr(owner, name)
        setattr(owner, name, fake)
        try:
            ok = still_ok()
        finally:
            setattr(owner, name, real)
        check(ok, "planted: %s, %s" % (what, "the case it is for is no longer refused" if ok else "STILL REFUSED"))

    mid_rr = lambda: not flicker_refused(still_result(still_frames(0.5), "rr"))        # refused with the true limits
    high_builtin = lambda: not flicker_refused(still_result(still_frames(1.0), "builtin"))
    # limits swapped between rr and builtin: rr's 0.42-level case passes (0.65 for rr) and builtin's 0.62 case is refused (0.35)
    plant(metrics, "FLICKER_LIMITS", {"rr": 0.65, "builtin": 0.35}, "the limits swapped between rr and builtin (rr case)", mid_rr)
    plant(metrics, "FLICKER_LIMITS", {"rr": 0.65, "builtin": 0.35}, "the limits swapped between rr and builtin (builtin case)",
          lambda: flicker_refused(still_result(still_frames(0.8), "builtin")))
    plant(metrics, "FLICKER_LIMITS", {"rr": 0.35, "builtin": 100.0}, "builtin's limit made unreachable", high_builtin)
    plant(metrics, "flicker_levels", lambda frames, width=960: 0.0, "the flicker measure always zero", high_builtin)
    real_swing = metrics.swing
    wild_before = lambda i, fr: fr * (2.0 if i % 2 else 0.4) * np.array([1.2, 1.0, 0.8])
    plant(metrics, "swing", lambda stats, cut, **k: real_swing(stats, 1, **k), "the swing counted from frame 1, before the cut",
          lambda: bool(cut_result(cut_frames(pre=wild_before))["why"]))
    plant(metrics, "swing", lambda stats, cut, **k: real_swing(stats, cut, chroma_points=math.inf, **k), "chroma ignored",
          lambda: not bool(cut_result(cut_frames(post=white_balance_drift))["why"]))
    plant(metrics, "swing", lambda stats, cut, **k: real_swing(stats, cut, luminance_pct=math.inf, **k), "luminance ignored",
          lambda: not bool(cut_result(cut_frames(post=exposure_swing))["why"]))
    ghost = lambda: not bool(cut_result(ghosted(cut_frames())[0], fresh=ghosted(cut_frames())[1])["why"])
    plant(metrics, "fresh_mismatch_ppm", lambda test, fresh, levels=8: 0.0, "the history-free comparison always zero", ghost)
    plant(metrics, "FRESH_PPM", math.inf, "the history-free limit made unreachable", ghost)
    real_stability = rt_verify.judge_stability

    def passes_missing(row, rt_dir, denoiser="builtin"):
        r = real_stability(row, rt_dir, denoiser)
        r["bad_input"] = []
        return r
    plant(rt_verify, "judge_stability", passes_missing, "missing frames passed", lambda: exit_without_frames() != 2)


def main():
    run_cases()
    other_faults()
    exit_codes()
    shipped_table()
    stability_table()
    run_flicker_cases()
    flicker_agrees_with_flickppm()
    missing_frames()
    run_cut_cases()
    run_fresh_cases()
    stability_exit_codes()
    run_input_faults()
    planted()
    print("rt_verify_test: %s" % ("all pass" if not FAILS else "%d failed" % len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
