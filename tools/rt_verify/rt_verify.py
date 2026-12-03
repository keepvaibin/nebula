"""rt_verify.py: the ray-traced pictures of the 16 stops against their 1024-sample references (RT-ZERO-CIRCLE-SPEC 5).

    python -X utf8 -I tools/rt_verify/rt_verify.py --rt-dir DIR --ref-dir DIR [--report OUT.json] [--only STOP[,STOP]]

Each stop of stops.tsv needs <stop>.pfm, .png or .ppm in both folders (the same frame, the same size). A stop passes when
every figure is inside LIMITS: mean luminance and chroma (energy and hue against the reference), SSIM and PSNR (the
picture's structure), fireflies the reference has not, the worst tile's luminance (light moved, which the mean hides),
the total light's ratio, and for a `snell` stop the angle of Snell's window. A missing, mis-sized or non-finite picture
fails its stop. Exit 0: every stop passes; 1: a stop fails; 2: the tool could not judge (no stop table, a folder
missing). numpy and Pillow only.
"""
import argparse
import json
import math
import pathlib
import sys

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import metrics  # noqa: E402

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


def read_stops(path=STOPS):
    rows = []
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines():
        if not line.strip() or line.startswith("#"):
            continue
        cells = line.split("\t")
        if cells[0] == "stop":
            continue
        if len(cells) != 5:
            raise ValueError("%s: a row of %d cells (5 needed): %r" % (path, len(cells), line))
        rows.append(dict(zip(("stop", "title", "tests", "replay", "check"), cells)))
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


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--rt-dir", required=True)
    p.add_argument("--ref-dir", required=True)
    p.add_argument("--stops", default=str(STOPS))
    p.add_argument("--only", default="")
    p.add_argument("--report", default="")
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
    results = [judge(r, args.rt_dir, args.ref_dir) for r in rows]
    for r in results:
        f = r["figures"]
        line = ("lum %.2f%% chroma %.2f%% ssim %.3f psnr %s fireflies %.1f tile %.1f%% energy %.3f" % (
            f["luminance_pct"], f["chroma_pct"], f["ssim"], f["psnr_db"] if f["psnr_db"] == "inf" else "%.1f" % f["psnr_db"],
            f["fireflies_ppm"], f["tile_pct"], f["energy_low"])) if f else ""
        print("%-22s %s  %s%s" % (r["stop"], "pass" if r["pass"] else "FAIL", line, "" if r["pass"] else "  (" + "; ".join(r["why"]) + ")"))
    failed = [r["stop"] for r in results if not r["pass"]]
    print("rt_verify: %d of %d stops pass%s" % (len(results) - len(failed), len(results), "" if not failed else "; failed: " + ", ".join(failed)))
    if args.report:
        pathlib.Path(args.report).write_text(json.dumps({"stops": results}, indent=1), encoding="utf-8")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
