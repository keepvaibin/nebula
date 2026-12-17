"""capture.py: the stops' pictures for rt_verify.py, ray traced as the player sees them and as the reference.

    python -X utf8 -I tools/rt_verify/capture.py --bin BIN --pak PAK --renderer d3d12|vulkan --out DIR
                                                  [--only STOP[,STOP]] [--lock FILE] [--gpu-validation 0|1]

Each stop with a route (ROUTES: a stage and scenario started and left to play with no input, and the game frame of its
picture) is run by tools/lumacore/luma_test.py with ray tracing on, twice: once as the player sees it, with the frames
the stop's gates need, and once under --diagnostics rt-reference (the sun pass at 1024 samples a pixel and no filter,
core/rt_walk.h). The pictures go where rt_verify.py reads them:

    DIR/rt/<stop>.png              the picture, real time
    DIR/rt/<stop>/still/NN.png     8 frames from the picture's on (`flicker`)
    DIR/rt/<stop>/cut/NN.png       20 frames from 2 before a camera cut, and cut.txt (`cut`)
    DIR/rt/<stop>/fresh.png        the new shot's first frame with no history (`cut`)
    DIR/ref/<stop>.png             the same frame, the reference
    DIR/rt|ref/<stop>/run*/        the result.json and run.log of the run each was taken from, which rt_verify.py reads

A `cut` stop's camera cut is made in play by a third run: at the picture's frame it calls MR::resetCameraMan (the game
camera set again behind Mario, without blending: one cut, a frame or two later) and takes a picture every frame. (A
larger turn first, Mario run toward the camera, makes the game hold its picture over the cut: the cut's own frame is
never shown, and no picture is the history-free one to compare.) The cut's
frame is the first the run's log names from then on ("[rt] camera cut at game frame N", core/rt_glue.cpp, less the game
frame the test's frame 0 is: "harness: frame 0 is game frame N"); the frames from 2 before it are kept. A run that names
none has no cut frames, and rt_verify.py says so. Pictures the same as the one before from that frame on are the old shot
held, and the new shot starts after them. A fourth run, the third again under --diagnostics rt-no-history (no history at
any frame), gives DIR/rt/<stop>/fresh.png: the new shot's first frame as it must be. Its frames before the cut must not
be the third run's: where they are, the switch did nothing and the run proves nothing. A stop with no route is listed and
left out. Then rt_verify.py judges the stops captured (its exit is this tool's: 0 every stop passes, 1 one fails, 2 it
could not judge).
"""
import argparse
import json
import pathlib
import re
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parent.parent
sys.path.insert(0, str(HERE))
import rt_verify  # noqa: E402

LUMA_TEST = TREE / "tools" / "lumacore" / "luma_test.py"
STILL_FRAMES = 8
CUT_BEFORE = 2
CUT_FRAMES = CUT_BEFORE + 2 * rt_verify.metrics.SETTLE_FRAMES + 2
# The picture's game frame: past each stage's opening, the camera behind Mario.
FRAME = 400

# stop: (stage, scenario), or the reason it has no route yet. A route is a stage's start with no input; the stops whose
# place is past the start need a recorded input route first.
ROUTES = {
    "01-gateway-planet": ("HeavensDoorGalaxy", 2),  # star 1 opens with a demo that waits for a button
    "02-good-egg-start": ("EggStarGalaxy", 1),
    "03-good-egg-glass": ("EggStarGalaxy", 1),  # the capsule stands in the start's view, behind the flowers
    "04-honeyhive-falls": ("HoneyBeeKingdomGalaxy", 1),
    "05-beach-bowl-ocean": ("HeavenlyBeachGalaxy", 1),
    "06-beach-bowl-under": "under the water is past the start: it needs an input route",
    "07-sea-slide-cut": ("OceanRingGalaxy", 1),
    "08-gusty-garden": ("CosmosGardenGalaxy", 1),
    "09-freezeflame": ("IceVolcanoGalaxy", 1),
    "10-melty-molten": ("HellProminenceGalaxy", 1),
    "11-ghostly-mansion": ("PhantomGalaxy", 1),
    "12-library": "the library is a room of the Comet Observatory away from its start: it needs an input route",
    "13-beacon-jewels": ("AstroGalaxy", 1),  # the Comet Observatory's start: the beacon ahead
    "14-moving-planets": ("FactoryGalaxy", 1),
    "15-star-reactor": ("KoopaBattleVs1Galaxy", 1),
    "16-mod-gold-mario": "it needs the gold Mario mod and its light, which the tree does not hold yet",
}
CUT_LINE = re.compile(r"^\[rt\] camera cut at game frame (\d+)", re.M)
FRAME0_LINE = re.compile(r"harness: frame 0 is game frame (\d+)")
# The cut run's pictures run this many frames past CUT_FRAMES, for the frames the cut comes after its call.
CUT_SLACK = 6
RESET_CAMERA = {"call": "MR::resetCameraMan", "signature": "void()", "args": []}


def test_json(name, stage, scenario, pictures, about, calls=()):
    """A luma_test test: the stage started, ray tracing on, a picture at each (frame, name) and each (frame, call) made,
    the end after the last."""
    steps = [dict(call, at=frame) for frame, call in calls]
    steps += [{"at": frame, "picture": picture} for frame, picture in pictures]
    steps.sort(key=lambda step: step["at"])
    steps.append({"at": max(frame for frame, _ in pictures) + 10, "end": True})
    return {
        "harness": 1,
        "name": name,
        "about": about,
        "stage": {"name": stage, "scenario": scenario},
        "limit_seconds": 600,
        "settings": ["GALAXY_RAY_TRACING=1"],
        "steps": steps,
        "expect": [],
    }


def write_suite(folder, tests):
    if folder.exists():
        shutil.rmtree(folder)
    for name, test in tests.items():
        (folder / name).mkdir(parents=True)
        (folder / name / "test.json").write_text(json.dumps(test, indent=2) + "\n", encoding="utf-8")
    suite = {"harness": 1, "tests": list(tests)}
    (folder / "suite.json").write_text(json.dumps(suite, indent=2) + "\n", encoding="utf-8")


def run_suite(args, suite, work, diagnostics=None):
    """luma_test over every test of `suite`; the run folders by test name."""
    if work.exists():
        shutil.rmtree(work)
    command = [sys.executable, "-X", "utf8", "-I", str(LUMA_TEST), "run", str(suite / "suite.json"), "--bin", args.bin, "--renderer",
               args.renderer, "--work", str(work), "--pak", args.pak, "--who", "G", "--gpu-validation",
               str(args.gpu_validation), "--lock", args.lock]
    if diagnostics:
        command += ["--diagnostics", diagnostics]
    print("capture: %s" % " ".join(command), flush=True)
    subprocess.run(command, check=False)
    found = {}
    for log in work.rglob("run.log"):
        found[log.parent.parent.name] = log.parent
    return found


def picture(run_folder, name):
    path = run_folder / "pictures" / (name + ".png")
    return path if path.is_file() else None


def keep_run(run, folder):
    """What the run says of itself, beside the pictures taken from it."""
    for name in ("result.json", "run.log"):
        if run is not None and (run / name).is_file():
            folder.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(run / name, folder / name)


def logged_cut(run):
    """The test frame of the first camera cut a run's log names from the call on (FRAME to FRAME + CUT_SLACK), or None."""
    text = (run / "run.log").read_text(encoding="utf-8", errors="replace") if run is not None else ""
    zero = FRAME0_LINE.search(text)
    later = [int(m) - int(zero.group(1)) for m in CUT_LINE.findall(text)] if zero else []
    later = [at for at in later if FRAME <= at <= FRAME + CUT_SLACK]
    return later[0] if later else None


def same_picture(a, b):
    """Two pictures with the same pixels (False when either is missing)."""
    if a is None or b is None:
        return False
    return bool((rt_verify.metrics.read_display8(a) == rt_verify.metrics.read_display8(b)).all())


def main():
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--bin", required=True)
    parser.add_argument("--pak", required=True)
    parser.add_argument("--renderer", required=True, choices=("d3d12", "vulkan"))
    parser.add_argument("--out", required=True)
    parser.add_argument("--only")
    parser.add_argument("--lock", default=str(pathlib.Path.home() / "rt-capture.lock"))
    parser.add_argument("--gpu-validation", type=int, choices=(0, 1), default=0)
    args = parser.parse_args()

    stops = {row["stop"]: row for row in rt_verify.read_stops()}
    wanted = [s for s in (args.only.split(",") if args.only else stops) if s]
    unknown = [s for s in wanted if s not in stops or s not in ROUTES]
    if unknown:
        print("capture: no stop %s" % ", ".join(unknown))
        return 2
    routed = [s for s in wanted if isinstance(ROUTES[s], tuple)]
    for stop in wanted:
        if not isinstance(ROUTES[stop], tuple):
            print("capture: %s left out: %s" % (stop, ROUTES[stop]))
    if not routed:
        return 2

    out = pathlib.Path(args.out).resolve()
    rt_dir, ref_dir, scratch = out / "rt", out / "ref", out / "runs"
    for folder in (rt_dir, ref_dir):
        if folder.exists():
            shutil.rmtree(folder)
        folder.mkdir(parents=True)

    stills = [(FRAME + i, "still%02d" % i) for i in range(STILL_FRAMES)]
    live = {stop: test_json(stop, *ROUTES[stop], stills, "rt_verify stop %s, real time" % stop) for stop in routed}
    reference = {stop: test_json(stop, *ROUTES[stop], [(FRAME, "picture")], "rt_verify stop %s, the reference" % stop)
                 for stop in routed}
    write_suite(scratch / "suite-live", live)
    write_suite(scratch / "suite-ref", reference)
    live_runs = run_suite(args, scratch / "suite-live", scratch / "live")
    ref_runs = run_suite(args, scratch / "suite-ref", scratch / "ref", "rt-reference")

    for stop in routed:
        run = live_runs.get(stop)
        keep_run(run, rt_dir / stop / "run")
        keep_run(ref_runs.get(stop), ref_dir / stop / "run")
        if run is not None:
            first = picture(run, "still00")
            if first is not None:
                shutil.copyfile(first, rt_dir / (stop + ".png"))
            still = rt_dir / stop / "still"
            still.mkdir(parents=True)
            for _, name in stills:
                shot = picture(run, name)
                if shot is not None:
                    shutil.copyfile(shot, still / (name + ".png"))
        shot = picture(ref_runs[stop], "picture") if stop in ref_runs else None
        if shot is not None:
            shutil.copyfile(shot, ref_dir / (stop + ".png"))

    cut_stops = [stop for stop in routed if "cut" in stops[stop]["gates"]]
    if cut_stops:
        frames = [(FRAME - CUT_BEFORE + i, "f%04d" % (FRAME - CUT_BEFORE + i)) for i in range(CUT_FRAMES + CUT_SLACK)]
        cut_tests = {stop: test_json(stop, *ROUTES[stop], frames, "rt_verify stop %s, a camera cut in play" % stop,
                                     calls=[(FRAME, RESET_CAMERA)])
                     for stop in cut_stops}
        write_suite(scratch / "suite-cut", cut_tests)
        cut_runs = run_suite(args, scratch / "suite-cut", scratch / "cut")
        fresh_runs = run_suite(args, scratch / "suite-cut", scratch / "fresh", "rt-no-history")
        for stop in cut_stops:
            run = cut_runs.get(stop)
            keep_run(run, rt_dir / stop / "run-cut")
            keep_run(fresh_runs.get(stop), rt_dir / stop / "run-fresh")
            logged = logged_cut(run)
            if logged is None:
                print("capture: %s: its cut run names no camera cut after the call" % stop)
                continue
            # The new shot's first picture: from the logged frame on, a picture the same as the one before is the old
            # shot's still (the game holds a frame or two around the reset).
            at = logged
            while at < FRAME + CUT_SLACK and same_picture(picture(run, "f%04d" % (at - 1)), picture(run, "f%04d" % at)):
                at += 1
            # The history-free run is the same play: its cut at the same frame, its picture of the new shot's first frame.
            fresh = fresh_runs.get(stop)
            early = "f%04d" % (FRAME - CUT_BEFORE)
            if fresh is not None and same_picture(picture(run, early), picture(fresh, early)):
                print("capture: %s: the history-free run draws the same picture before the cut: its switch did nothing" % stop)
            elif fresh is not None and logged_cut(fresh) == logged and picture(fresh, "f%04d" % at) is not None:
                (rt_dir / stop).mkdir(parents=True, exist_ok=True)
                shutil.copyfile(picture(fresh, "f%04d" % at), rt_dir / stop / "fresh.png")
            else:
                print("capture: %s: the history-free run has no picture of the same cut" % stop)
            first = at - CUT_BEFORE
            folder = rt_dir / stop / "cut"
            folder.mkdir(parents=True)
            for i in range(CUT_FRAMES):
                shot = picture(run, "f%04d" % (first + i)) if first >= FRAME - CUT_BEFORE else None
                if shot is not None:
                    shutil.copyfile(shot, folder / ("cut%02d.png" % i))
            (folder / "cut.txt").write_text("# the first frame of the new shot (the test's frame %d)\n%d\n" % (at, CUT_BEFORE),
                                            encoding="utf-8")

    command = [sys.executable, "-X", "utf8", "-I", str(HERE / "rt_verify.py"), "--rt-dir", str(rt_dir), "--ref-dir",
               str(ref_dir), "--report", str(out / "report.json"), "--need-runs", "--only", ",".join(routed)]
    print("capture: %s" % " ".join(command), flush=True)
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    sys.exit(main())
