"""The visual judges (rt_verify.py, shimmer_judge.py, w7_visual_audit.py) as whole programs, on pictures made here: what they say of a capture
that is not what it claims to be. No game starts and no card is used."""
import contextlib
import io
import json
import os
import shutil
import types

from prove import probe


def world(np, height, width, seed=3):
    """A picture with edges and detail at several scales, 8-bit RGB as floats 0..1."""
    rng = np.random.default_rng(seed)
    out = np.zeros((height, width))
    for step, weight in ((48, 0.5), (16, 0.3), (5, 0.2)):
        coarse = rng.random((height // step + 2, width // step + 2))
        out += weight * np.kron(coarse, np.ones((step, step)))[:height, :width]
    # Softened, as a drawn picture is: a blocky one has edges no block match can follow.
    for _ in range(2):
        out = (out + np.roll(out, 1, 0) + np.roll(out, 1, 1) + np.roll(out, -1, 0) + np.roll(out, -1, 1)) / 5
    return np.stack([0.15 + 0.7 * out, 0.12 + 0.6 * out, 0.1 + 0.5 * out], axis=-1)


def save(np, path, picture):
    from PIL import Image
    path.parent.mkdir(parents=True, exist_ok=True)
    Image.fromarray((np.clip(picture, 0, 1) * 255 + 0.5).astype(np.uint8)).save(path)


def quiet(function, *args):
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        try:
            code = function(*args)
        except SystemExit as end:       # argparse's refusal: its exit code, as the program's own
            code = end.code if isinstance(end.code, int) else 0 if end.code is None else 1
    return code, [l for l in out.getvalue().splitlines() if l.strip()]


# rt_verify.py ----------------------------------------------------------------------------------------------------------------------


def verify(t, make, gates="flicker"):
    """rt_verify.main on one stop whose pictures `make(np, rt folder, ref folder)` writes."""
    module = t.module("tools/rt_verify/rt_verify.py")
    import numpy as np
    rt, ref, stops = t.work / "rt", t.work / "ref", t.work / "stops.tsv"
    rt.mkdir()
    ref.mkdir()
    stops.write_text("a\tA stop\tx\t-\t-\t%s\n" % gates if gates is not None else "# none\n")
    make(np, rt, ref)
    code, lines = quiet(module.main, ["--rt-dir", str(rt), "--ref-dir", str(ref), "--stops", str(stops)])
    return code == 0, "exit %s: %s" % (code, " ".join(lines[0].split()) if lines else "")


def traced(np, rt, ref, live=None, noise=0.004, frames=None):
    """A sound capture: the live picture is the reference with a little noise of its own, new in each still frame."""
    base, rng = world(np, 216, 384), np.random.default_rng(5)
    save(np, ref / "a.png", base)
    look = base if live is None else live(base)
    for i in range(8):
        picture = look + rng.normal(0, noise, base.shape)
        if i == 0:
            save(np, rt / "a.png", picture)
        save(np, rt / "a" / "still" / ("still%02d.png" % i), picture)


@probe("visual.verify.sound", "good", "rt_verify.main", "a live picture close to its reference, eight steady frames")
def v_good(t):
    return verify(t, lambda np, rt, ref: traced(np, rt, ref, noise=0.001))


@probe("visual.verify.dark", "broken", "rt_verify.main", "the live picture is a quarter darker than its reference")
def v_dark(t):
    return verify(t, lambda np, rt, ref: traced(np, rt, ref, live=lambda p: p * 0.75, noise=0.001))


@probe("visual.verify.no-reference", "broken", "rt_verify.main", "the reference is missing")
def v_none(t):
    def make(np, rt, ref):
        traced(np, rt, ref, noise=0.001)
        (ref / "a.png").unlink()
    return verify(t, make)


@probe("visual.verify.reference-is-the-picture", "broken", "rt_verify.main",
       "the reference run drew the live look (its --diagnostics name did nothing): the two files are the same, pixel for pixel")
def v_same(t):
    def make(np, rt, ref):
        traced(np, rt, ref, noise=0.001)
        shutil.copyfile(rt / "a.png", ref / "a.png")
    return verify(t, make)


@probe("visual.verify.both-black", "broken", "rt_verify.main", "both runs drew a black picture")
def v_black(t):
    def make(np, rt, ref):
        black = np.zeros((216, 384, 3))
        save(np, rt / "a.png", black)
        save(np, ref / "a.png", black)
        for i in range(8):
            save(np, rt / "a" / "still" / ("still%02d.png" % i), black)
    return verify(t, make)


@probe("visual.verify.one-frame-eight-times", "broken", "rt_verify.judge_flicker",
       "the eight still frames are one picture copied: a picture that was never drawn again cannot flicker")
def v_frozen(t):
    def make(np, rt, ref):
        traced(np, rt, ref, noise=0.001)
        for i in range(1, 8):
            shutil.copyfile(rt / "a" / "still" / "still00.png", rt / "a" / "still" / ("still%02d.png" % i))
    return verify(t, make)


@probe("visual.verify.no-stop", "broken", "rt_verify.main", "the table of stops has no row")
def v_no_stop(t):
    return verify(t, lambda np, rt, ref: None, gates=None)


@probe("visual.verify.cut-picture", "broken", "rt_verify.main", "the live picture's file ends in the middle (a full drive)")
def v_cut(t):
    def make(np, rt, ref):
        traced(np, rt, ref, noise=0.001)
        data = (rt / "a.png").read_bytes()
        (rt / "a.png").write_bytes(data[:len(data) // 2])
    try:
        return verify(t, make)
    except Exception as error:  # noqa: BLE001 - as Python ends the program: its text and exit 1
        return False, "ends with %s: %s" % (type(error).__name__, error)


# shimmer_judge.py --------------------------------------------------------------------------------------------------------------------


def shimmer(t, change=None, log="", noise=0.0015):
    """shimmer_judge.judge on one made target: a camera that slides over a world, the reference at each place; `change(np, shots)` spoils it."""
    module = t.module("tools/rt_verify/shimmer_judge.py")
    import numpy as np
    scene = world(np, 360, 560)
    h, w = 270, 480
    shift = lambda k: module.sample(scene, *[g.astype(np.float32) + o for g, o in zip(np.mgrid[0:h, 0:w][::-1], (20 + 1.3 * k, 20 + 0.4 * k))])
    rng = np.random.default_rng(9)
    shots = t.work / "shots" / "d3d12"
    live, ref = shots / "shimmer-x-traced", shots / "shimmer-x-reference"
    target = module.Target("x", "made", "Stage", module.Camera((0, 0, 0), (0, 0, -1), 45), ((0.1, 0.1, 0.9, 0.9),))
    for i in range(module.FRAMES):
        save(np, live / ("s%d.png" % i), shift(0) + rng.normal(0, noise, (h, w, 3)))
        save(np, ref / ("h%d.png" % i), shift(0) + rng.normal(0, noise / 2, (h, w, 3)))
    for i, k in enumerate(module.moving_places()):
        save(np, live / ("m%d.png" % i), shift(k) + rng.normal(0, noise, (h, w, 3)))
    for k in module.reference_places():
        save(np, ref / ("r%d.png" % k), shift(k))
    (live / "facts.jsonl").write_text("".join(json.dumps({"key": "picture.m%d" % i, "value": {"game_frame": 1000 + i}}) + "\n" for i in range(module.FRAMES)))
    (live / "run.log").write_text(log)
    if change:
        change(np, live, ref, module)
    code, lines = quiet(module.judge, t.work, "d3d12", [target])
    return code == 0, "exit %s: %s" % (code, " | ".join(l[:75] for l in lines))


@probe("visual.shimmer.sound", "good", "shimmer_judge.judge", "a steady picture, still and moving, as good as its reference")
def s_good(t):
    return shimmer(t)


@probe("visual.shimmer.noisy", "broken", "shimmer_judge.judge", "noise of three levels, new in each frame")
def s_noisy(t):
    return shimmer(t, noise=0.012)


@probe("visual.shimmer.frozen-camera", "broken", "shimmer_judge.judge_moving",
       "the eight moving frames all show the first place while the run's facts count on (a swap chain that kept its old picture)")
def s_frozen(t):
    def change(np, live, ref, module):
        for i in range(1, module.FRAMES):
            shutil.copyfile(live / "m0.png", live / ("m%d.png" % i))
    return shimmer(t, change)


@probe("visual.shimmer.one-frame-late", "broken", "shimmer_judge.judge_moving", "every moving frame shows the place two steps before the one its facts name")
def s_late(t):
    def change(np, live, ref, module):
        for i, k in enumerate(module.moving_places()):
            shutil.copyfile(ref / ("r%d.png" % max(k - 2, module.reference_places()[0])), live / ("m%d.png" % i))
    return shimmer(t, change)


@probe("visual.shimmer.still-copied", "broken", "shimmer_judge.judge_still", "the eight still frames are one picture copied: nothing was drawn to shimmer")
def s_copied(t):
    def change(np, live, ref, module):
        for i in range(1, module.FRAMES):
            shutil.copyfile(live / "s0.png", live / ("s%d.png" % i))
    return shimmer(t, change)


@probe("visual.shimmer.reference-is-the-picture", "broken", "shimmer_judge.judge",
       "the reference's held frames are the traced frames themselves, with three levels of new noise in each: the limit is made from the fault")
def s_self(t):
    def change(np, live, ref, module):
        for i in range(module.FRAMES):
            shutil.copyfile(live / ("s%d.png" % i), ref / ("h%d.png" % i))
        for i, k in enumerate(module.moving_places()):
            shutil.copyfile(live / ("m%d.png" % i), ref / ("r%d.png" % k))
    return shimmer(t, change, noise=0.012)


@probe("visual.shimmer.half-the-light", "broken", "shimmer_judge._mean_check", "the traced picture has 55 hundredths of the reference's light")
def s_dark(t):
    def change(np, live, ref, module):
        for i in range(module.FRAMES):
            for n in ("s%d.png" % i, "m%d.png" % i):
                save(np, live / n, module.load(live / n) * 0.55)
    return shimmer(t, change)


@probe("visual.shimmer.clipped", "broken", "shimmer_judge.judge", "the lowest twelfth of each traced picture is black (a window the desktop clipped), the reference is whole")
def s_clipped(t):
    def change(np, live, ref, module):
        for i in range(module.FRAMES):
            for n in ("s%d.png" % i, "m%d.png" % i):
                picture = np.array(module.load(live / n))
                picture[-60:] = 0
                save(np, live / n, picture)
    return shimmer(t, change)


@probe("visual.shimmer.lost-card", "broken", "shimmer_judge.judge", "the pictures are there and the run's log says that the card was lost")
def s_lost(t):
    return shimmer(t, log="[Renderer] DEVICE REMOVED reason=0x887a0006\n[render] the graphics card was reset\n")


@probe("visual.shimmer.no-target", "broken", "shimmer_judge.judge", "no target at all")
def s_none(t):
    module = t.module("tools/rt_verify/shimmer_judge.py")
    code, lines = quiet(module.judge, t.work, "d3d12", [])
    return code == 0, "exit %s: %s" % (code, lines)


# w7_visual_audit.py -----------------------------------------------------------------------------------------------------------------------


def audit(t, log="", result=None, scenes=1):
    """The audit's judge() with one scene whose own checks pass when the picture is there: what the program round them looks at."""
    module = t.module("tools/verify/w7_visual_audit.py")
    import numpy as np
    from verdict import Finding
    kept = module.scenes.SCENES, module.scenes.SEQUENCES, module.scenes.judge_scene
    first = kept[0][0]
    module.scenes.SCENES, module.scenes.SEQUENCES = kept[0][:scenes], ()
    module.scenes.judge_scene = lambda scene, look, shots: [Finding("made", 0.0, 1.0, "x")]
    folder = t.work / "shots" / ("scene-%02d-%s" % (first.number, first.key))
    save(np, folder / "held.png", world(np, 54, 96))
    (folder / "run.log").write_text(log)
    if result is not None:
        (folder / "result.json").write_text(json.dumps(result))
    try:
        code, lines = quiet(module.judge, t.work)
    finally:
        module.scenes.SCENES, module.scenes.SEQUENCES, module.scenes.judge_scene = kept
    return code == 0, "exit %s: %s" % (code, lines[-1][:80] if lines else "")


@probe("visual.audit.sound", "good", "w7_visual_audit.judge", "one scene, its checks pass, its run passed")
def a_good(t):
    return audit(t, result={"verdict": "pass", "kind": "pass"})


@probe("visual.audit.failed-run", "broken", "w7_visual_audit.judge", "the pictures are good and the run they come from failed (result.json beside them)")
def a_failed(t):
    return audit(t, result={"verdict": "crash", "kind": "fail", "reason": "a dump was written"})


@probe("visual.audit.lost-card", "broken", "w7_visual_audit.judge", "the pictures are good and their run.log says that the card was lost")
def a_lost(t):
    return audit(t, log="[Renderer] DEVICE REMOVED reason=0x887a0006\n", result={"verdict": "pass", "kind": "pass"})


@probe("visual.audit.no-result", "broken", "w7_visual_audit.judge", "pictures with no result.json beside them: nobody knows what run they are of")
def a_unknown(t):
    return audit(t)


@probe("visual.audit.no-scene", "broken", "w7_visual_audit.judge", "nothing to judge at all")
def a_none(t):
    return audit(t, scenes=0)


@probe("visual.audit.only-misspelt", "broken", "w7_visual_audit.main capture", "capture --only with a name no run has")
def a_misspelt(t):
    module = t.module("tools/verify/w7_visual_audit.py")
    (t.work / "o").mkdir()
    code, lines = quiet(module.main, ["capture", "--out", str(t.work / "o"), "--only", "scene-01-shoer", "--bin", "x", "--pak", "x", "--warm", "x"])
    return code == 0, "exit %s: %s" % (code, lines)


# tools/rt_verify/rt_probe.py: what it answers from a run's log.
ANSWERED = ("[rt] ray tracing started\n[rt] scene built, 38 passes (0 refused)\n[rt] frame 64: items on screen (1280x720 render pixels): 2\n"
            "[rt]   item 7: 20 pixels about 640 300: rock2_v (set 1, 2 lights, unlit)\n[rt]   item 9: 500 pixels about 10 20: sand_v (set 2)\n")


def asked(name, kind, what, log):
    @probe("visual.rt-probe." + name, kind, "rt_probe.materials", what)
    def run(t):
        tool = t.module("tools/rt_verify/rt_probe.py")
        try:
            got = tool.materials(tool.checked(log))
        except tool.NoAnswer as no:
            return False, "no answer: %s" % no
        return True, "answers with %d of the census's items" % len(got["items"])
    return run


asked("sound", "good", "a whole census", ANSWERED)
asked("census-short", "broken", "the census says 2 items and one line of them is there", ANSWERED.replace("[rt]   item 9: 500 pixels about 10 20: sand_v (set 2)\n", ""))
asked("passes-refused", "broken", "two of the tracer's passes were refused: what is on screen is not what the tracer would show", ANSWERED.replace("(0 refused)", "(2 refused)"))
asked("card-lost", "broken", "the card was lost", ANSWERED + "[vulkan] VK_ERROR_DEVICE_LOST\n")
