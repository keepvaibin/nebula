"""rt_probe.py: one question about one place of a ray-traced stage, answered by the probes the game already has (--diagnostics rt-*).

python -X utf8 -I tools/rt_verify/rt_probe.py --bin BIN --pak game.pak --work NEW_FOLDER --stage HeavenlyBeachGalaxy
       --eye 2600 700 -1200 --at 200 600 -2700 [--fov 45] [--frame 160] [--box X Y W H] --ask material reflection cost
python -X utf8 -I tools/rt_verify/rt_probe.py --self-test

--ask, each a start of its own (the game takes one view a start):
  material    each thing on screen: its material's name, its pixels, where its middle is (rt-items), the largest first
  reflection  the light each pixel mirrors, sharp or broad (rt-view-specular): the mean of the box, and how far its pixels spread round it. It
              cannot say whether a reflection ray was traced there: a rough surface's broad light shows in it too
  light       the traced light alone (rt-view-light), the mean of the box
  source      which part of the tracer draws the pixel (rt-view-source), the mean of the box
  cost        the card's time for each pass (rt-pass-times)
  history     how far the box is from the same box traced with no history (rt-no-history), and beside it how far two starts with nothing
              changed are from each other: only what is over that is the history's

The game is started by luma_test.py: hidden, with no sound, on saves and settings of its own. The caller holds the graphics card (fleet.py).
The pictures are 1280 x 720 and the box is in their pixels (default: the whole picture, the player's counters included).
Exit 0: answered. 2: no answer, said why. A run is no answer when its tracer did not start, gave up, had a pass refused or never said that
its passes ran; when the card was lost; when it did not keep hidden and silent; and when its census or its pass times are not whole.
"""
import argparse
import json
import pathlib
import re
import subprocess
import sys

TREE = pathlib.Path(__file__).resolve().parents[2]
ASKS = {"material": "rt-items", "reflection": "rt-view-specular", "light": "rt-view-light", "source": "rt-view-source", "cost": "rt-pass-times",
        "history": "rt-no-history"}
PLAIN = "plain"
# The whole line of an item, whatever its name is: "code-drawn water [...]" and "(no item: ...)" are items too (rt_glue.cpp rt_print_items).
ITEM = re.compile(r"\[rt\]   item (\d+): (\d+) pixels about (-?\d+) (-?\d+): (.+)")
CENSUS = re.compile(r"\[rt\] frame (\d+): items on screen \((\d+)x(\d+) render pixels\): (\d+)")
PASSES = re.compile(r"\[rt\] pass times (\d+)x(\d+) parts 0x[0-9A-Fa-f]+, mean of (\d+) frames: walk ([\d.]+) ms \((\d+) passes in \d+ levels\); (.+)")
WALK = re.compile(r"\[rt\].*scene (\w+), (\d+) passes \((\d+) refused\)")        # every 300 frames (rt_glue.cpp)
# Words by which the tracer says, at once and not only every 300 frames, that some of its work was not done.
UNDONE = re.compile(r"\[rt\] (?:frame \d+: )?(.*(?:the driver refused|was refused|were refused|could not all be recorded|no pass could be recorded|tracer gave up"
                    r"|did not start the tracer|ray tracing is off).*)")


class NoAnswer(Exception):
    pass


def checked(log):
    """The log of a run whose tracer drew, hidden and with no sound."""
    if "[rt] ray tracing started" not in log:
        raise NoAnswer("the tracer did not start")
    if re.search(r"DEVICE REMOVED|device lost|DEVICE_LOST", log, re.I):
        raise NoAnswer("the graphics card was lost")
    if "host: audio output" in log:
        raise NoAnswer("the run opened a sound device")
    undone = UNDONE.search(log)
    if undone:
        raise NoAnswer("the tracer left work undone: %s" % undone.group(1)[:160])
    walks = [(scene, int(passes), int(refused)) for scene, passes, refused in WALK.findall(log)]
    if any(refused for _, _, refused in walks):
        raise NoAnswer("%d of the tracer's passes were refused" % max(refused for _, _, refused in walks))
    if not walks or walks[-1][0] != "built" or not walks[-1][1]:
        raise NoAnswer("the run does not say that the tracer's passes ran")
    return log


def named(text):
    """An item's name: what stands before its "(set ...)" or "[...]"."""
    return "(no item)" if text.startswith("(no item") else re.split(r" [(\[]", text, maxsplit=1)[0].strip()


def materials(log):
    """The last census of the run, as [{"material", "pixels", "at", "item"}], the largest first."""
    heads = list(CENSUS.finditer(log))
    if not heads:
        raise NoAnswer("the run wrote no census of its items")
    last = heads[-1]
    if not log.endswith("\n"):
        raise NoAnswer("the log stops in the middle of a line")
    rows = [{"material": named(m.group(5)), "pixels": int(m.group(2)), "at": [int(m.group(3)), int(m.group(4))], "item": int(m.group(1))}
            for m in ITEM.finditer(log, last.end())]
    if not rows or len(rows) != int(last.group(4)) or len({r["item"] for r in rows}) != len(rows):
        raise NoAnswer("the census of frame %s says %s items and %d lines name one" % (last.group(1), last.group(4), len({r["item"] for r in rows})))
    return {"frame": int(last.group(1)), "size": [int(last.group(2)), int(last.group(3))], "items": sorted(rows, key=lambda r: -r["pixels"])}


def cost(log):
    found = PASSES.findall(log)
    if not found:
        raise NoAnswer("the run wrote no pass times")
    w, h, frames, walk, count, text = found[-1]
    words = text.split()
    try:
        passes = dict(zip(words[::2], map(float, words[1::2]), strict=True))
    except ValueError:
        raise NoAnswer("the pass times cannot be read: %s" % text[-60:]) from None
    if len(passes) != int(count):
        raise NoAnswer("the pass times say %s passes and name %d" % (count, len(passes)))
    return {"size": [int(w), int(h)], "frames": int(frames), "walk_ms": float(walk), "passes": dict(sorted(passes.items(), key=lambda p: -p[1]))}


def box_of(picture, box):
    from PIL import Image
    image = Image.open(picture).convert("RGB")
    x, y, w, h = box or (0, 0, *image.size)
    if w <= 0 or h <= 0 or x < 0 or y < 0 or x + w > image.size[0] or y + h > image.size[1]:
        raise NoAnswer("the box %s is not inside the picture of %dx%d" % (box, *image.size))
    data = image.crop((x, y, x + w, y + h)).tobytes()
    return list(zip(data[::3], data[1::3], data[2::3]))


def mean(pixels):
    return [round(sum(p[c] for p in pixels) / len(pixels), 2) for c in range(3)]


def spread(pixels):
    """How far the pixels are from their mean (root mean square, in levels)."""
    middle = [sum(p[c] for p in pixels) / len(pixels) for c in range(3)]
    return round((sum((p[c] - middle[c]) ** 2 for p in pixels for c in range(3)) / (3 * len(pixels))) ** 0.5, 2)


def apart(a, b):
    if len(a) != len(b):
        raise NoAnswer("the two pictures are not the same size")
    return round((sum((x - y) ** 2 for p, q in zip(a, b) for x, y in zip(p, q)) / (3 * len(a))) ** 0.5, 3)


def fixture(args, name, diagnostics):
    test = {"harness": 1, "name": "rt-probe-" + name, "about": "rt_probe.py asks: " + name, "diagnostics": diagnostics, "renderers": [args.renderer], "window": [1280, 720],
            "stage": {"name": args.stage, "scenario": args.scenario}, "save": {"spin": True}, "settings": ["GALAXY_LOOK=ray_traced"] + args.setting,
            "limit_seconds": args.limit,
            "steps": [{"at": 60, "camera": {"eye": args.eye, "at": args.at, "fov_y": args.fov}}, {"at": args.frame, "picture": "seen"},
                      {"at": args.frame + 40, "end": True}],
            "expect": [{"fact": "camera.pos", "near": args.eye, "within": 1}]}
    folder = args.work / "tests" / name
    folder.mkdir(parents=True)
    (folder / "test.json").write_text(json.dumps(test, indent=1), encoding="utf-8")
    return folder


def played(args, name, diagnostics):
    """(log, picture) of one start of the game."""
    runs = args.work / "runs" / name
    told = subprocess.run([sys.executable, "-X", "utf8", "-I", str(TREE / "tools" / "lumacore" / "luma_test.py"), "run",
                           str(fixture(args, name, diagnostics)), "--bin", args.bin, "--pak", args.pak, "--renderer", args.renderer, "--work", str(runs),
                           "--lock", str(args.work / "lock"), "--who", "rt_probe"], capture_output=True, text=True, encoding="utf-8", errors="replace")
    (args.work / (name + ".txt")).write_text(told.stdout + told.stderr, encoding="utf-8")
    logs, pictures = list(runs.rglob("run.log")), list(runs.rglob("pictures/seen.png"))
    if told.returncode != 0 or len(logs) != 1 or len(pictures) != 1:
        raise NoAnswer("the run did not pass: %s" % (told.stdout.strip().splitlines() or ["no word"])[0][:200])
    log = logs[0].read_text(encoding="utf-8", errors="replace")
    if "host: the game ended" not in log:
        raise NoAnswer("the log stops before the game's own last line")
    if sys.platform == "win32" and "host: started hidden" not in log:
        raise NoAnswer("the run was not hidden")
    return checked(log), pictures[0]


def answer(args):
    out = {"stage": args.stage, "scenario": args.scenario, "eye": args.eye, "at": args.at, "frame": args.frame, "renderer": args.renderer, "box": args.box}
    for ask in args.ask:
        log, picture = played(args, ask, [ASKS[ask]])
        if ask == "material":
            out[ask] = materials(log)
        elif ask == "cost":
            out[ask] = cost(log)
        else:
            pixels = box_of(picture, args.box)
            out[ask] = {"mean": mean(pixels), "picture": str(picture)}
            if ask == "reflection":
                out[ask]["spread"] = spread(pixels)
            if ask == "history":
                first, again = (box_of(played(args, PLAIN + n, [])[1], args.box) for n in ("", "-again"))
                out[ask].update(rmse_to_play=apart(pixels, first), rmse_of_two_plays=apart(first, again))
    (args.work / "answer.json").write_text(json.dumps(out, indent=1), encoding="utf-8")
    return out


def self_test():
    bad = []

    def check(ok, what):
        print("%s  %s" % ("holds" if ok else "FAILS", what))
        bad.extend([] if ok else [what])

    def refused(call, why):
        try:
            call()
        except NoAnswer as no:
            return why in str(no)
        return False
    ran = "[rt] frame 21: 9 instances, scene none, 0 passes (0 refused)\n[rt] frame 321: 9 instances, scene built, 38 passes (0 refused)\n"
    log = ("[rt] ray tracing started\n" + ran + "[rt] frame 32: items on screen (1280x720 render pixels): 1\n[rt]   item 4: 99 pixels about 1 2: old_v (set 1, 2 lights)\n"
           "[rt] frame 64: items on screen (1280x720 render pixels): 2\n[rt]   item 7: 20 pixels about 640 300: rock2_v (set 1, 2 lights, unlit)\n[rt]     lamp kind 1: 2 cd\n"
           "[rt]   item 9: 500 pixels about 10 20: code-drawn water [sea kind 1 alpha 1]\n"
           "[rt] pass times 1280x720 parts 0xFFF, mean of 300 frames: walk 2.678 ms (2 passes in 2 levels); sun 0.071 reflect 0.157\n")
    got = materials(checked(log))
    check([r["material"] for r in got["items"]] == ["code-drawn water", "rock2_v"] and got["frame"] == 64, "the last census alone, the largest first")
    check(cost(log)["walk_ms"] == 2.678 and list(cost(log)["passes"]) == ["reflect", "sun"], "the passes, the dearest first")
    check(refused(lambda: checked(log.replace("ray tracing started", "x")), "did not start"), "a run without the tracer is no answer")
    check(refused(lambda: checked(log + "[    1.941] host: audio output 48000 Hz"), "sound"), "nor one with sound")
    check(refused(lambda: checked(log + "DEVICE REMOVED"), "lost"), "nor one that lost the card")
    check(refused(lambda: materials("[rt] ray tracing started\n"), "no census"), "no census: no answer")
    check(refused(lambda: materials(log.split("[rt]   item 7")[0]), "says 2 items and 0 "), "a census cut off does not fall back on the one before")
    check(refused(lambda: materials("\n".join(l for l in log.splitlines() if "item 9" not in l) + "\n"), "says 2 items and 1 "), "nor does one that lost a line answer")
    check(refused(lambda: materials(log.replace("item 9:", "item 7:")), "says 2 items and 1 "), "nor one that names an item twice")
    check(refused(lambda: materials(log[:log.index("[sea") + 2]), "middle of a line"), "nor one cut in its last line")
    check([named(t) for t in ("(no item: a traced pixel the item map names none)", "?", "rock_v(4) (set 1)")] == ["(no item)", "?", "rock_v(4)"], "the names an item may have")
    check(refused(lambda: checked(log.replace("38 passes (0 refused)", "38 passes (2 refused)")), "2 of the tracer's passes"), "a refused pass is no answer")
    check(refused(lambda: checked(log.replace(ran, "")), "does not say"), "nor a run that never says its passes ran")
    check(refused(lambda: checked(log + "[rt] frame 621: 0 instances, scene none, 0 passes (0 refused)\n"), "does not say"), "nor one whose tracer stopped later")
    check(refused(lambda: checked(log + "[rt] pass 12: the driver refused its pipeline (80070057)\n"), "left work undone"), "nor one told of between two summaries")
    check(refused(lambda: cost("[rt] ray tracing started"), "no pass times"), "no pass times: no answer")
    check(refused(lambda: cost(log.replace(" reflect 0.157", "")), "say 2 passes and name 1"), "nor do times with a pass missing answer")
    check(refused(lambda: cost(log.replace("reflect 0.157", "reflect")), "cannot be read"), "nor times that are cut")
    check(spread([(5, 5, 5)] * 3) == 0.0 and spread([(0, 0, 0), (10, 10, 10)]) == 5.0, "the spread of a box")
    check(apart([(0, 0, 0)], [(3, 3, 3)]) == 3.0 and refused(lambda: apart([(0, 0, 0)], []), "same size"), "the distance of two boxes")
    launch = (TREE / "runtime" / "include" / "galaxy" / "launch_args.h").read_text(encoding="utf-8")
    check(all('{"%s"' % d in launch for d in ASKS.values()), "the game knows each probe by its name")
    print("rt_probe: %s" % ("holds" if not bad else "FAILS"))
    return 1 if bad else 0


def main():
    p = argparse.ArgumentParser(description="One question about one place of a ray-traced stage.")
    p.add_argument("--self-test", action="store_true")
    p.add_argument("--ask", nargs="+", choices=sorted(ASKS))
    for name in ("--bin", "--pak", "--stage"):
        p.add_argument(name)
    p.add_argument("--work", type=pathlib.Path)
    p.add_argument("--scenario", type=int, default=1)
    p.add_argument("--eye", type=float, nargs=3)
    p.add_argument("--at", type=float, nargs=3)
    p.add_argument("--fov", type=float, default=45.0)
    p.add_argument("--frame", type=int, default=160)
    p.add_argument("--box", type=int, nargs=4)
    p.add_argument("--renderer", choices=("d3d12", "vulkan"), default="d3d12")
    p.add_argument("--setting", action="append", default=[], help="a setting of the run, NAME=value")
    p.add_argument("--limit", type=int, default=120)
    args = p.parse_args()
    if args.self_test:
        return self_test()
    missing = [n for n in ("ask", "bin", "pak", "work", "stage", "eye", "at") if not getattr(args, n)]
    if missing:
        p.error("also needed: %s" % ", ".join("--" + m for m in missing))
    if args.work.exists():
        p.error("--work %s is there already: each question has a folder of its own" % args.work)
    if args.frame < 100:
        p.error("--frame from 100: the camera is set at 60")
    args.ask = list(dict.fromkeys(args.ask))
    args.work = args.work.resolve()
    args.work.mkdir(parents=True)
    try:
        out = answer(args)
    except NoAnswer as no:
        print("rt_probe: no answer: %s" % no)
        return 2
    if "material" in out:
        out["material"]["items"] = out["material"]["items"][:12]
    print(json.dumps(out, indent=1))
    return 0


if __name__ == "__main__":
    sys.exit(main())
