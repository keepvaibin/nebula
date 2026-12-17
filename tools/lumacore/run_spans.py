"""run_spans.py: where the time of each test run went, from the folders the runner left. Python 3, standard library.

    run_spans.py <folder> [<folder> ...] [--tsv <file>] [--label <text>]

Every result.json under the folders is one run. Nothing is run and nothing is changed. The spans, in seconds:

  place      the runner's folder, copies and hashes, from the run folder's first file to the game's start
  main       the game's start to its main
  boot       main to the renderer's first step (disc, game module, settings, mods)
  window     the renderer's window and display
  device     "device and streamline": the graphics device and, beside it, Streamline's start (one span: they overlap)
  sl_device  Streamline given the device (its plugins and NVIDIA's library start here)
  rest       the rest of the renderer's start
  frame      the renderer's end to the first game frame
  zero       the first game frame to the harness's frame 0 (the title, the stage's load and warm-up)
  steps      frame 0 to the host's "the game ended"
  exit       the host's "the game ended" to the process's end
  after      the process's end to result.json (pictures, checks): the card is not used, but whoever runs this still holds it

A span the log does not show is empty, never 0. `game` is the runner's own measure of the process; `total` is place, game and after.
"""
import argparse
import json
import pathlib
import re
import sys

STAMP = re.compile(r"^\[\s*(\d+\.\d{3})\] ")
BOOT = re.compile(r"^\[boot\] renderer (.+?) (\d+) ms")
FIELDS = ("place", "main", "boot", "window", "device", "sl_device", "rest", "frame", "zero", "steps", "exit", "after", "game", "total")


def spans_of(folder):
    """The spans of one run folder (result.json beside run.log)."""
    result = json.loads((folder / "result.json").read_text(encoding="utf-8"))
    out = {"test": result.get("test"), "renderer": result.get("renderer"), "verdict": result.get("verdict"), "frames": result.get("frames")}
    try:
        lines = (folder / "run.log").read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return out
    at, device_total = {}, 0.0
    last = None
    main_ms = None
    for line in lines:
        m = STAMP.match(line)
        if m:
            last = float(m.group(1))
            for key, text in (("main", "boot: main at"), ("settings", "boot: settings and mods at"), ("renderer", "boot: renderer started"),
                              ("frame", "boot: first game frame"), ("zero", "harness: frame 0 is game frame"), ("ended", "host: the game ended")):
                if text in line and key not in at:
                    at[key] = last
            if "boot: main at" in line and main_ms is None:
                main_ms = int(line.split("boot: main at")[1].split()[0]) / 1000.0
            continue
        b = BOOT.match(line)
        if b and "renderer" not in at:
            name, seconds = b.group(1), int(b.group(2)) / 1000.0
            key = {"window and display": "window", "device and streamline": "device", "streamline: device set": "sl_device"}.get(name)
            if key:
                out[key] = round(seconds, 3)
                device_total += seconds
    began = main_ms if main_ms is not None else 0.0
    # The log's clock starts at the host's first line; the process's own clock ("main at N ms") counts from its creation.
    shift = began - at["main"] if "main" in at else 0.0

    def span(key, a, b):
        if a in at and b in at:
            out[key] = round(at[b] - at[a], 3)
    if main_ms is not None:
        out["main"] = round(main_ms, 3)
    span("boot", "main", "settings")
    if "settings" in at and "renderer" in at:
        out["rest"] = round(at["renderer"] - at["settings"] - device_total, 3)
    span("frame", "renderer", "frame")
    span("zero", "frame", "zero")
    game = result.get("seconds")
    end = at.get("ended", last)
    if "zero" in at and end is not None:
        out["steps"] = round(end - at["zero"], 3)
    if isinstance(game, (int, float)) and end is not None:
        out["exit"] = round(game - end - shift, 3)
        out["game"] = game
    try:
        started = (folder / "plan.txt").stat().st_mtime        # the last file the runner writes before it starts the game
        out["place"] = round(started - folder.stat().st_ctime, 3)
        out["after"] = round((folder / "result.json").stat().st_mtime - started - out["game"], 3)
        out["total"] = round(out["place"] + out["game"] + out["after"], 3)
    except (OSError, KeyError, TypeError):
        pass
    return out


def main():
    parser = argparse.ArgumentParser(description="Where the time of each test run went.")
    parser.add_argument("folders", nargs="+")
    parser.add_argument("--tsv")
    parser.add_argument("--label", default="")
    args = parser.parse_args()
    rows = []
    for given in args.folders:
        for path in sorted(pathlib.Path(given).rglob("result.json")):
            row = spans_of(path.parent)
            row["folder"] = path.parent.as_posix()
            rows.append(row)
    head = ("test", "renderer", "verdict", "frames") + FIELDS
    table = [[str(r.get(k, "") if r.get(k) is not None else "") for k in head] + [args.label, r["folder"]] for r in rows]
    if args.tsv:
        pathlib.Path(args.tsv).write_text("\n".join("\t".join(r) for r in [list(head) + ["label", "folder"]] + table) + "\n", encoding="utf-8")
    print("%-26s %-7s %-8s %6s" % head[:4] + "".join(" %8s" % f for f in FIELDS))
    for r in table:
        print("%-26s %-7s %-8s %6s" % tuple(r[:4]) + "".join(" %8s" % v for v in r[4:4 + len(FIELDS)]))
    return 0 if rows else 1


if __name__ == "__main__":
    sys.exit(main())
