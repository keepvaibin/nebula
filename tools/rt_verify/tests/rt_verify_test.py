"""rt_verify_test.py: rt_verify.py passes a picture equal to its reference or within a denoiser's noise, and refuses each
fault its figures are for: light gained, a hue shift, a blur, fireflies, light moved between tiles, a wrong Snell's
window, a missing, mis-sized or non-finite picture. Then each figure is broken in turn (a planted fault in the tool) and
the case it is for must stop being refused.

    python -X utf8 -I tools/rt_verify/tests/rt_verify_test.py
"""
import math
import pathlib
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
            write(rt, s, ref)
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


def main():
    run_cases()
    other_faults()
    exit_codes()
    shipped_table()
    planted()
    print("rt_verify_test: %s" % ("all pass" if not FAILS else "%d failed" % len(FAILS)))
    return 1 if FAILS else 0


if __name__ == "__main__":
    sys.exit(main())
