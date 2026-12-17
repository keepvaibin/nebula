"""The visual loop (tools/rt_verify/visual_loop.py) around made captures: what it says of a run that failed, of nothing asked, of pictures that are
not the asked build's. The harness and the search for a reference are stood in for; the loop's own checks and the real judge run."""
import argparse
import json
import sys
import types

from prove import Absent, probe
from probes_visual import quiet, save, world

LOG = """[gpu] adapter="NVIDIA GeForce RTX 5090" vram-mb=32187 software=0
[gpu] driver=32.0.16.1088
[rt] ray tracing started
[rt] scene built, 38 passes (0 refused)
[rt] denoiser: DLSS Ray Reconstruction (preset E)
[rt] parts: preset high sun high
[Renderer] DLSS 2560x1440 -> 3840x2160
[   12.000] host: the game ended
"""


def passed(name, program_sha, renderer="d3d12"):
    """A result.json of a run that passed, as the harness writes it."""
    return {"test": name, "renderer": renderer, "verdict": "pass", "kind": "pass", "exit": 0, "reason": "", "checks": [{"check": "end", "result": "pass"}],
            "binaries": {"Nebula.exe": program_sha}}


def loop_of(t):
    for name in ("visual_loop", "shimmer_judge"):      # what a probe stands in for must not reach the next one
        sys.modules.pop(name, None)
    return t.module("tools/rt_verify/visual_loop.py")


def look(t, log=LOG, modes="still,moving", targets="x", result=None, change=None, moving=lambda shift, k, at: shift(k), early=False, wrong=(0,)):
    """`visual_loop.py look` over one sound made capture, changed. `early`: this program has no reference, another one's are there. `wrong`: the exits
    that take the capture for good."""
    loop = loop_of(t)
    import numpy as np
    sj = loop.sj
    scene, rng = world(np, 760, 1340), np.random.default_rng(9)
    h, w = 720, 1280       # the loop's own check of histories needs 50 blocks of 96 pixels
    shift = lambda k: sj.sample(scene, *[g.astype(np.float32) + o for g, o in zip(np.mgrid[0:h, 0:w][::-1], (4 + 2.6 * k, 4 + 1.1 * k))])
    at = np.linspace(0, 1, w)[None, :, None]          # each pixel's place from left to right
    target = sj.Target("x", "made", "Stage", sj.Camera((0, 0, 0), (0, 0, -1), 45), ((0.1, 0.1, 0.9, 0.9),))
    run = t.work / "out" / "runs" / "x" / "runs" / "shimmer-x-traced" / "shimmer-x-traced" / "d3d12"
    for i in range(sj.FRAMES):
        save(np, run / "pictures" / ("s%d.png" % i), shift(0) + rng.normal(0, 0.0015, (h, w, 3)))
    for i, k in enumerate(sj.moving_places()):
        save(np, run / "pictures" / ("m%d.png" % i), moving(shift, k, at) + rng.normal(0, 0.0015, (h, w, 3)))
    (run / "facts.jsonl").write_text("".join(json.dumps({"key": "picture.m%d" % i, "value": {"game_frame": 1000 + i}}) + "\n" for i in range(sj.FRAMES)))
    (run / "run.log").write_text(log)
    (run / "result.json").write_text(json.dumps({**passed("shimmer-x-traced", loop.file_sha(program(t, "the program"))), **(result or {})}))
    there = {}
    for pose in [loop.HELD, *sj.moving_places()]:
        folder = t.work / "kept" / str(pose)
        folder.mkdir(parents=True)
        names = {}
        for name in loop.pose_names(pose):
            np.save(folder / (name + ".npy"), (np.clip(shift(0 if pose == loop.HELD else pose), 0, 1) * 255 + 0.5).astype(np.uint8))
            names[name] = loop.file_sha(folder / (name + ".npy"))
        there[pose] = (folder, {"pictures": names})
    if change:
        change(t, run, loop)
    loop.find = lambda args, target, poses: ({}, {p: there[p] for p in poses})
    if early:
        if not hasattr(loop, "of_other_sources"):
            raise Absent("visual_loop.py look --early")
        loop.find, loop.of_other_sources = (lambda args, target, poses: ({p: {} for p in poses}, {})), (lambda store, target, idents: {p: there[p] for p in idents})
    loop.sj.BY_KEY = {"x": target}
    loop.sj.TARGETS = [target]
    args = argparse.Namespace(targets=targets, modes=modes, out=t.work / "out", store=t.work / "store", paths=loop.WHOLE_PATHS, renderer="d3d12", denoiser="dlss",
                              bin=t.work / "bin", pak=t.work / "pak", early=early)
    try:
        code, lines = quiet(loop.cmd_look, args)
    except Exception as error:  # noqa: BLE001 - as Python ends the program: its text and exit 1
        return False, "ends with %s: %s" % (type(error).__name__, error)
    record = t.work / "out" / "look-d3d12.json"
    says = early and record.is_file() and json.loads(record.read_text(encoding="utf-8")).get("certifies") is not False
    return code in wrong or bool(says), "exit %s: %s%s" % (code, "the record certifies; " if says else "", " | ".join(l[:90] for l in lines))


def program(t, text):
    path = t.work / "bin" / "Nebula.exe"
    path.parent.mkdir(exist_ok=True)
    path.write_bytes(text.encode())
    return path


@probe("loop.look.sound", "good", "visual_loop.look", "a sound capture of the asked build")
def sound(t):
    return look(t)


def broken(name, what, **how):
    @probe("loop." + name, "broken", "visual_loop.look", what)
    def run(t):
        return look(t, **how)
    return run


broken("look.mode-misspelt", "--modes stil: nothing is judged", modes="stil")
broken("look.no-target", "--targets with nothing in it: nothing is judged", targets=",")
broken("look.run-failed", "the pictures are good and the run they come from failed", result={"verdict": "fail", "kind": "fail", "exit": 4})
broken("look.no-result", "the run left no result.json", change=lambda t, run, loop: (run / "result.json").unlink())
broken("look.other-build", "the pictures are of an earlier build than the one named by --bin", change=lambda t, run, loop: program(t, "a later program"))
broken("look.log-cut", "run.log stops in its middle", log=LOG.replace("[   12.000] host: the game ended\n", ""))
broken("look.other-preset", "the tracer ran with the low preset", log=LOG.replace("preset high sun high", "preset low sun low"))
broken("look.software", "a program drew the pictures, not a graphics card", log=LOG.replace("NVIDIA GeForce RTX 5090", "Microsoft Basic Render Driver").replace("software=0", "software=1"))
broken("look.lost-in-vulkan", "the card was lost, in Vulkan's words", log=LOG + "[vulkan] VK_ERROR_DEVICE_LOST\n")
broken("look.tracer-off", "the tracer did not start", log=LOG.replace("[rt] ray tracing started\n", ""))
broken("look.passes-refused", "two of the tracer's passes were refused", log=LOG.replace("(0 refused)", "(2 refused)"))


def trail(name, what, moving, kind="broken"):
    @probe("loop.trail." + name, kind, "visual_loop.history_of", what)
    def run(t):
        said, detail = look(t, modes="moving", moving=moving)
        return said, detail[detail.find("history") - 8:] if "history" in detail else detail
    return run


trail("none", "no trail, only the noise every picture has", lambda shift, k, at: shift(k), "good")
trail("half", "each moving picture holds half of the one before", lambda shift, k, at: 0.5 * shift(k) + 0.5 * shift(k - 1))
trail("long", "each holds what an average of eight pictures holds (an eighth new, the rest older)",
      lambda shift, k, at: sum((0.125 * 0.875 ** n if n < 7 else 0.875 ** 7) * shift(k - n) for n in range(8)))
trail("third-of-the-picture", "the left 35 hundredths show the picture before, the rest is right: a trail behind a character or on the water alone",
      lambda shift, k, at: shift(k - 1) * (at < 0.35) + shift(k) * (at >= 0.35))
trail("two-back", "each holds half of the picture two before", lambda shift, k, at: 0.5 * shift(k) + 0.5 * shift(k - 2))


trail("narrow", "an eighth of the width shows the picture before: behind one character", lambda shift, k, at: shift(k - 1) * (at < 0.125) + shift(k) * (at >= 0.125))
trail("third-weaker", "the left 35 hundredths hold 45 hundredths of the picture before (over the whole picture a quarter is refused)",
      lambda shift, k, at: (0.45 * shift(k - 1) + 0.55 * shift(k)) * (at < 0.35) + shift(k) * (at >= 0.35))


@probe("loop.early.no-pass", "broken", "visual_loop.look --early", "sound pictures judged against another program's references: an early word, so neither exit 0 nor a record that certifies")
def early_word(t):
    return look(t, early=True)


@probe("loop.early.trail", "broken", "visual_loop.look --early", "a trail of half the picture before, judged against another program's references: refused, not `provisional` (exit 3)")
def early_trail(t):
    return look(t, early=True, wrong=(0, 3), modes="moving", moving=lambda shift, k, at: 0.5 * shift(k) + 0.5 * shift(k - 1))


@probe("loop.early.sound", "good", "visual_loop.look --early", "sound pictures get their early word (exit 3)")
def early_sound(t):
    said, detail = look(t, early=True, wrong=(3,))
    return said and "certifies;" not in detail, detail


def capture(t, ended):
    """`visual_loop.py candidate` with a harness that ends with `ended` and leaves a sound log."""
    loop = loop_of(t)
    fake = types.ModuleType("luma_test")

    def run_tests(args):
        import pathlib
        name = json.loads((pathlib.Path(args.target) / "test.json").read_text())["name"]
        folder = pathlib.Path(args.work) / "runs" / name / name / args.renderer
        folder.mkdir(parents=True)
        (folder / "run.log").write_text(LOG)
        (folder / "result.json").write_text(json.dumps(passed(name, loop.file_sha(program(t, "the program")), args.renderer)))
        return ended
    fake.Place, fake.finish_pictures, fake.run_tests = type("Place", (), {}), None, run_tests
    sys.modules["luma_test"] = fake
    try:
        code, lines = quiet(loop.cmd_candidate, argparse.Namespace(targets="shore", from_start=False, denoiser="dlss", bin=t.work / "bin", pak=t.work, warm=None, renderer="d3d12",
                                                                   out=t.work / "out", agent=4))
    finally:
        del sys.modules["luma_test"]
    return code == 0, "exit %s: %s" % (code, " | ".join(l[:90] for l in lines))


@probe("loop.capture.sound", "good", "visual_loop.candidate", "the harness ends with 0")
def capture_good(t):
    return capture(t, 0)


@probe("loop.capture.run-failed", "broken", "visual_loop.candidate", "the harness ends with 1: a check of the run failed")
def capture_failed(t):
    return capture(t, 1)


@probe("loop.capture.no-answer", "broken", "visual_loop.candidate", "the harness gives no answer")
def capture_none(t):
    return capture(t, None)


# `visual_loop.py changed`: where the still pictures of two builds differ ------------------------------------------------------------------

def tiles(t, b=None, patch=None, noisy=0.0, again=3, ended="pass", swap=None):
    """`changed A B --again R...` on made captures: B is A's scene with `patch` (a colour in one tile), `noisy`: the share of that tile's pixels that
    differ between two runs of one program."""
    loop = loop_of(t)
    if not hasattr(loop, "cmd_changed"):
        raise FileNotFoundError("visual_loop.py has no `changed`")
    import numpy as np
    rng, flat = np.random.default_rng(5), np.random.default_rng(6).integers(60, 190, (384, 512, 3)).astype(np.uint8)

    def run(name, colour=None, verdict="pass"):
        folder = t.work / name / "runs" / "x" / "d3d12"
        for i in range(loop.sj.FRAMES):
            picture = np.clip(flat.astype(np.int16) + rng.integers(-1, 2, flat.shape), 0, 255)
            if noisy:
                tile = picture[128:256, 256:384]
                tile[rng.random(tile.shape[:2]) < noisy] += 12
            if colour is not None:
                picture[128:256, 256:384] = colour
            save(np, folder / "pictures" / ("s%d.png" % i), np.clip(picture, 0, 255) / 255.0)
        (folder / "run.log").write_text(LOG.replace("[rt] scene built", "[rt] frame 960: traced\\n[rt] scene built"))
        (folder / "result.json").write_text(json.dumps({**passed("x", "0" * 64), "verdict": verdict, "kind": verdict, "exit": 0 if verdict == "pass" else 4}))
        return t.work / name
    folders = {"a": run("a"), "b": run("b", patch, ended)}
    more = [run("r%d" % i) for i in range(again)]
    if swap:
        folders, more = swap(folders, more)
    try:
        code, lines = quiet(loop.cmd_changed, argparse.Namespace(a=folders["a"], b=folders["b"], again=more, most=8))
    except Exception as error:  # noqa: BLE001 - main turns the loop's own Fault into exit 2
        return False, "%s: %s" % (type(error).__name__, str(error)[:150])
    return code == 0, "exit %s: %s" % (code, " | ".join(l[:90] for l in lines))


def unchanged(name, kind, what, **how):
    @probe("loop.changed." + name, kind, "visual_loop.changed", what)
    def run(t):
        return tiles(t, **how)
    return run


unchanged("sound", "good", "two builds that draw the same, three repeats")
unchanged("tile", "broken", "one tile of 128 pixels has another colour", patch=(255, 0, 255))
unchanged("noisy-tile", "broken", "one tile has another colour, and 3 in 10 of its pixels differ between two runs of one program", patch=(255, 0, 255), noisy=0.17)
unchanged("same-folder", "broken", "the capture is compared with itself", swap=lambda f, m: ({"a": f["a"], "b": f["a"]}, m))
unchanged("its-own-repeat", "broken", "a tile has another colour, and the changed build's own capture is given as the repeat", patch=(255, 0, 255), swap=lambda f, m: (f, m[:1] + [f["b"]]))
unchanged("one-repeat", "broken", "one repeat is given where the program asks for three or more", again=1)
unchanged("failed-run", "broken", "the run behind the second capture failed", ended="fail")
