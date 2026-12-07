"""harness_near_test.py: a test's "near" pictures (luma_test.py read_near, near_apart, near_checks), without a game.

  1. read_near refuses a near block that is not whole or not right: a key missing or unknown, a renderer the test does
     not run, a bound of more than 8 levels, a hash that is not 64 lower-case hex digits, a picture no step takes, and a
     picture an expectation judges too;
  2. near_apart moves the named pictures of the near renderer's run out of pictures/ (the gate judges that folder bit for
     bit) to near/, and leaves another renderer's run and the pictures near does not name where they are;
  3. near_checks passes a picture equal to the stored one and one off by at most the bound, and refuses a picture off by
     one level more than the bound on one pixel, a picture off on one pixel more than the bound, a picture of another
     size and a run that took no picture; a run of another adapter or driver is not judged; a stored picture missing from
     the store, or not holding the pixels its hash names, stops the run (a harness error);
  4. its hash of a picture is the gate's (tools/gate/pictures.py pixel_hash).
Exit 0 only when every check holds.
"""
import importlib.util
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import luma_test  # noqa: E402

W, H = 64, 32
MACHINE = ["NVIDIA GeForce RTX 5090", "32.0.16.1088"]
LOG = ['gpu: "NVIDIA GeForce RTX 5090" api=d3d11 feature-level=b100', "[gpu] driver=32.0.16.1088"]
OTHER_LOG = ['gpu: "NVIDIA GeForce RTX 5090" api=d3d11 feature-level=b100', "[gpu] driver=32.0.16.2000"]


def base_picture():
    return bytes((x * 3 + y * 5 + k * 40) % 256 for y in range(H) for x in range(W) for k in range(3))


def changed(rgb, pixels, by):
    """The picture with `pixels` pixels' green channel raised by `by` levels (spread over the picture)."""
    out = bytearray(rgb)
    for i in range(pixels):
        at = ((i * 37) % (W * H)) * 3 + 1
        out[at] = out[at] + by if out[at] + by <= 255 else out[at] - by
    return bytes(out)


def main():
    failed = []

    def check(name, ok):
        print("%s %s" % ("PASS" if ok else "FAIL", name))
        if not ok:
            failed.append(name)

    def refused(name, t, steps, renderers, expect=()):
        try:
            luma_test.read_near(t, steps, renderers, expect)
        except luma_test.HarnessError as error:
            check("refused: %s (%s)" % (name, error), True)
            return
        check("refused: %s" % name, False)

    rgb = base_picture()
    sha = luma_test.pixel_sha(W, H, rgb)
    steps = [{"picture": "arrive"}, {"picture": "later"}, {"end": True}]
    good = {"renderer": "d3d11", "machine": MACHINE, "levels": 4, "pixels": 10, "pictures": {"arrive": sha}}

    # 1. what read_near takes and refuses
    near = luma_test.read_near({"near": good}, steps, ["d3d12", "d3d11"])
    check("read_near takes a whole near block", near == {"renderer": "d3d11", "machine": tuple(MACHINE), "levels": 4, "pixels": 10,
                                                         "pictures": {"arrive": sha}})
    check("read_near of a test without near is None", luma_test.read_near({}, steps, ["d3d11"]) is None)
    for key in good:
        refused("near without %s" % key, {"near": {k: v for k, v in good.items() if k != key}}, steps, ["d3d11"])
    refused("an unknown key", {"near": dict(good, tolerance=1)}, steps, ["d3d11"])
    refused("a renderer the test does not run", {"near": good}, steps, ["d3d12", "vulkan"])
    refused("more than 8 levels", {"near": dict(good, levels=9)}, steps, ["d3d11"])
    refused("0 levels", {"near": dict(good, levels=0)}, steps, ["d3d11"])
    refused("0 pixels", {"near": dict(good, pixels=0)}, steps, ["d3d11"])
    refused("a machine of one text", {"near": dict(good, machine=["NVIDIA GeForce RTX 5090"])}, steps, ["d3d11"])
    refused("a hash in capitals", {"near": dict(good, pictures={"arrive": sha.upper()})}, steps, ["d3d11"])
    refused("a short hash", {"near": dict(good, pictures={"arrive": sha[:40]})}, steps, ["d3d11"])
    refused("a picture no step takes", {"near": dict(good, pictures={"after": sha})}, steps, ["d3d11"])
    refused("no pictures", {"near": dict(good, pictures={})}, steps, ["d3d11"])
    refused("a picture an expectation judges", {"near": good}, steps, ["d3d11"], [{"kind": "like", "picture": "arrive"}])

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        store = root / "store"
        ref = luma_test.near_store_path(sha, store)
        ref.parent.mkdir(parents=True)
        luma_test.write_png(ref, W, H, rgb)
        test = {"near": near}

        def run_with(name, pictures, renderer="d3d11"):
            run = root / name
            (run / "pictures").mkdir(parents=True)
            for pic, data in pictures.items():
                luma_test.write_png(run / "pictures" / (pic + ".png"), data[0], data[1], data[2])
            luma_test.near_apart(test, renderer, run)
            return run

        def judged(run, log=LOG, renderer="d3d11", store_=store):
            checks = []

            def add(name, ok, actual):
                checks.append((name, ok, actual))
                return ok
            luma_test.near_checks(test, renderer, run, log, add, store_)
            return checks

        # 2. near_apart
        run = run_with("apart", {"arrive": (W, H, rgb), "later": (W, H, rgb)})
        check("near_apart moves the near picture to near/", (run / "near" / "arrive.png").is_file()
              and not (run / "pictures" / "arrive.png").exists())
        check("near_apart leaves a picture near does not name", (run / "pictures" / "later.png").is_file())
        other = run_with("apart-d3d12", {"arrive": (W, H, rgb)}, renderer="d3d12")
        check("near_apart leaves another renderer's run as it is", (other / "pictures" / "arrive.png").is_file()
              and not (other / "near").exists())
        check("near_checks judges nothing of another renderer's run", judged(other, renderer="d3d12") == [])

        # 3. near_checks
        def verdict(name, pictures, want, log=LOG):
            got = judged(run_with(name, pictures), log)
            ok = len(got) == 1 and got[0][1] == want
            check("%s: %s (%s)" % (name, "passes" if want else "refused", got[0][2] if got else "no check"), ok)

        verdict("equal", {"arrive": (W, H, rgb)}, True)
        verdict("4 levels on 10 pixels", {"arrive": (W, H, changed(rgb, 10, 4))}, True)
        verdict("1 level on 10 pixels", {"arrive": (W, H, changed(rgb, 10, 1))}, True)
        verdict("5 levels on 1 pixel (planted)", {"arrive": (W, H, changed(rgb, 1, 5))}, False)
        verdict("1 level on 11 pixels (planted)", {"arrive": (W, H, changed(rgb, 11, 1))}, False)
        verdict("every pixel 1 level brighter (planted)", {"arrive": (W, H, changed(rgb, W * H, 1))}, False)
        small = bytes(rgb[:W * (H - 1) * 3])
        verdict("another size (planted)", {"arrive": (W, H - 1, small)}, False)
        verdict("no picture taken", {"later": (W, H, rgb)}, False)
        got = judged(run_with("other-driver", {"arrive": (W, H, changed(rgb, W * H, 9))}), OTHER_LOG)
        check("another driver's run is not judged (%s)" % (got[0][2] if got else "no check"),
              len(got) == 1 and got[0][1] and "not judged" in got[0][2])
        try:
            judged(run_with("no-store", {"arrive": (W, H, rgb)}), store_=root / "empty-store")
            check("a stored picture missing from the store stops the run", False)
        except luma_test.HarnessError:
            check("a stored picture missing from the store stops the run", True)
        luma_test.write_png(ref, W, H, changed(rgb, 1, 1))
        try:
            judged(run_with("bad-store", {"arrive": (W, H, rgb)}))
            check("a stored picture not holding its hash's pixels stops the run", False)
        except luma_test.HarnessError:
            check("a stored picture not holding its hash's pixels stops the run", True)

    # 4. the gate's hash
    spec = importlib.util.spec_from_file_location("gate_pictures", HERE.parent / "gate" / "pictures.py")
    gate = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(gate)
    check("the hash is the gate's", gate.pixel_hash(W, H, rgb) == sha)

    print("harness_near_test: %s" % ("every check holds" if not failed else "%d failed" % len(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
