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
    DIR/ref/<stop>.png             the same frame, the reference

A `cut` stop's camera cut is the first its real-time run's log names after the picture's frame ("[rt] camera cut at game
frame N", core/rt_glue.cpp); a third run takes the frames around it. A stop whose run names none has no cut frames, and
rt_verify.py says so. A stop with no route is listed and left out. Then rt_verify.py judges the stops captured (its
exit is this tool's: 0 every stop passes, 1 one fails, 2 it could not judge).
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
    "01-gateway-planet": ("HeavensDoorGalaxy", 1),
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
    "12-library": "the library is a room of the Comet Observatory past its start: it needs an input route",
    "13-beacon-jewels": "the Comet Observatory is no stage a test starts: it needs a route from the save's hub",
    "14-moving-planets": ("FactoryGalaxy", 1),
    "15-star-reactor": ("KoopaBattleVs1Galaxy", 1),
    "16-mod-gold-mario": "it needs the gold Mario mod and its light, which the tree does not hold yet",
}
CUT_LINE = re.compile(r"^\[rt\] camera cut at game frame (\d+)", re.M)


def test_json(name, stage, scenario, pictures, about):
    """A luma_test test: the stage started, ray tracing on, a picture at each (frame, name), the end after the last."""
    steps = [{"at": frame, "picture": picture} for frame, picture in pictures]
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

    cuts = {}
    for stop in routed:
        run = live_runs.get(stop)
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
            if "cut" in stops[stop]["gates"]:
                text = (run / "run.log").read_text(encoding="utf-8", errors="replace")
                later = [int(m) for m in CUT_LINE.findall(text) if int(m) > CUT_BEFORE]
                if later:
                    cuts[stop] = later[0]
                else:
                    print("capture: %s: its run names no camera cut" % stop)
        shot = picture(ref_runs[stop], "picture") if stop in ref_runs else None
        if shot is not None:
            shutil.copyfile(shot, ref_dir / (stop + ".png"))

    if cuts:
        cut_tests = {}
        for stop, at in cuts.items():
            frames = [(at - CUT_BEFORE + i, "cut%02d" % i) for i in range(CUT_FRAMES)]
            cut_tests[stop] = test_json(stop, *ROUTES[stop], frames, "rt_verify stop %s, its camera cut" % stop)
        write_suite(scratch / "suite-cut", cut_tests)
        cut_runs = run_suite(args, scratch / "suite-cut", scratch / "cut")
        for stop in cuts:
            folder = rt_dir / stop / "cut"
            folder.mkdir(parents=True)
            run = cut_runs.get(stop)
            for i in range(CUT_FRAMES):
                shot = picture(run, "cut%02d" % i) if run is not None else None
                if shot is not None:
                    shutil.copyfile(shot, folder / ("cut%02d.png" % i))
            (folder / "cut.txt").write_text("# the first frame of the new shot (game frame %d)\n%d\n" % (cuts[stop], CUT_BEFORE),
                                            encoding="utf-8")

    command = [sys.executable, "-X", "utf8", "-I", str(HERE / "rt_verify.py"), "--rt-dir", str(rt_dir), "--ref-dir",
               str(ref_dir), "--report", str(out / "report.json"), "--only", ",".join(routed)]
    print("capture: %s" % " ".join(command), flush=True)
    return subprocess.run(command, check=False).returncode


if __name__ == "__main__":
    sys.exit(main())
