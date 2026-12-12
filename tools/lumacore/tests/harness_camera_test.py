"""harness_camera_test.py: the `camera` step (the picture's camera held at a place), without the game.

python -X utf8 -I tools/lumacore/tests/harness_camera_test.py

The runner (tools/lumacore/luma_test.py) and the game half's source (tools/test_driver/luma_test/luma_test.c):
- {"camera": {"eye", "at", "fov_y"}} is the plan line `game camera` with eye, at, up (default 0 1 0) and fov_y as ten
  fixed-point numbers at its frame (the game half reads no exponent); {"camera": false} is `game camera off`;
- refused, naming the step: a point that is not three finite numbers, a missing eye, at or fov_y, an eye at the point it
  looks at, an up that is zero or along the look, a field of view not above 1 and under 179 degrees, an unknown key,
  anything but an object or false, and a camera step in a bare test (no game half);
- the game half takes `camera off` or ten numbers, holds the camera through draw.view's main_eye and gives it back with
  a null eye, fails the line without the service or when the service refuses, and reads the held camera back a frame
  later as camera.pos and camera.watch (once given back, camera.back.pos and camera.back.watch).
Exit 0 when every case holds.
"""
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

failed = []


def check(ok, what):
    if not ok:
        failed.append("FAILED: " + what)


def lines(steps, bare=False):
    return [(s["at"], s["line"]) for s in luma_test.read_steps({"steps": steps}, bare, None)]


def refused(steps, bare=False):
    try:
        luma_test.read_steps({"steps": steps}, bare, None)
    except luma_test.HarnessError as error:
        return str(error)
    return None


DOME = {"eye": [-150, 150, -150], "at": [-505, 1164, -505], "fov_y": 60}


def main():
    got = lines([{"at": 120, "camera": DOME}, {"at": 180, "picture": "dome"}, {"at": 200, "camera": False},
                 {"at": 240, "end": True}])
    want = [(120, "game camera -150.0000 150.0000 -150.0000 -505.0000 1164.0000 -505.0000 0.0000 1.0000 0.0000 60.0000"),
            (180, "picture dome"), (200, "game camera off"), (240, "end")]
    check(got == want, "the plan lines of a camera, a picture, the camera given back and the end: %s" % got)
    got = lines([{"at": 10, "camera": dict(DOME, up=[0, 0, 1], fov_y=45.5)}, {"at": 20, "end": True}])
    check(got[0][1].endswith(" 0.0000 0.0000 1.0000 45.5000"), "up and a fractional fov_y are written: %s" % got[0][1])
    check(len(got[0][1].split()) == 12, "the line is game, camera and ten numbers: %s" % got[0][1])
    check(all("e" not in n.lower() for n in got[0][1].split()[2:]), "no number is written with an exponent")
    got = lines([{"at": 10, "camera": dict(DOME, eye=[1e-7, 2.5e6, -3], at=[5e6, 2.5e6, 0])}, {"at": 20, "end": True}])
    check(got[0][1].split()[2:5] == ["0.0000", "2500000.0000", "-3.0000"], "small and large numbers fixed-point: %s" % got[0][1])

    bad_cases = {
        "eye missing": {"at": [0, 0, 1], "fov_y": 60},
        "at missing": {"eye": [0, 0, 0], "fov_y": 60},
        "fov_y missing": {"eye": [0, 0, 0], "at": [0, 0, 1]},
        "eye of two": dict(DOME, eye=[0, 0]),
        "eye with a string": dict(DOME, eye=[0, "1", 0]),
        "eye with a bool": dict(DOME, eye=[0, True, 0]),
        "eye NaN": dict(DOME, eye=[float("nan"), 0, 0]),
        "at infinite": dict(DOME, at=[float("inf"), 0, 0]),
        "eye at the look": dict(DOME, at=list(DOME["eye"])),
        "up zero": dict(DOME, up=[0, 0, 0]),
        "up along the look": dict(DOME, up=[-355, 1014, -355]),
        "fov_y 1": dict(DOME, fov_y=1),
        "fov_y 179": dict(DOME, fov_y=179),
        "fov_y 0": dict(DOME, fov_y=0),
        "fov_y a bool": dict(DOME, fov_y=True),
        "fov_y a string": dict(DOME, fov_y="60"),
        "an unknown key": dict(DOME, roll=10),
    }
    for name, bad in bad_cases.items():
        why = refused([{"at": 100, "camera": bad}, {"at": 400, "end": True}])
        check(why is not None and "steps[0].camera" in why, "%s refused, naming the step: %s" % (name, why))
    for bad in (True, 1, "dome", [DOME], None):
        why = refused([{"at": 100, "camera": bad}, {"at": 400, "end": True}])
        check(why is not None and "steps[0].camera" in why, "camera %r refused, naming the step: %s" % (bad, why))
    why = refused([{"at": 100, "camera": DOME}, {"at": 400, "end": True}], bare=True)
    check(why is not None and "bare test" in why, "a bare test refuses camera: %s" % why)
    why = refused([{"at": 100, "camera": DOME, "frames": 4}, {"at": 400, "end": True}])
    check(why is not None and "frames" in why, "camera takes no frames: %s" % why)

    source = (TREE / "tools/test_driver/luma_test/luma_test.c").read_text(encoding="utf-8")
    handler = re.search(r'if \(same\(w\.word\[0\], "camera"\) && \(w\.count == 2u \|\| w\.count == 11u\)\) \{(.*?)\n    \}\n', source, re.S)
    check(handler is not None, "the game half has a camera line of 2 or 11 words")
    if handler is not None:
        body = handler.group(1)
        check('same(w.word[1], "off")' in body, "the game half takes `camera off`")
        check("view_service->main_eye(self, 0)" in body and "view_service->main_eye(self, &eye)" in body,
              "the game half holds the camera through main_eye and gives it back with a null eye")
        check(re.search(r"view_service == 0\)\s*\{\s*finish\(0,", body) is not None,
              "the game half fails the line without the draw.view service")
        check("to_float(" in body and "10u" in body, "the game half reads ten numbers")
        check(body.count("finish(0,") >= 5 and body.count("finish(1, 0)") == 2, "every refusal answers the line as failed")
        check("camera_tell = 1u" in body, "a held camera is read back a frame later")
    check(re.search(r'LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_VIEW_NAME, "1\.1", &view_service', source) is not None,
          "draw.view 1.1 (main_eye) is an optional import")
    check('camera_back ? "camera.back.pos" : "camera.pos"' in source and 'camera_back ? "camera.back.watch" : "camera.watch"' in source,
          "the camera is read back as camera.pos and camera.watch, and once given back as camera.back.pos and .watch")
    if handler is not None:
        check(handler.group(1).count("camera_tell = 1u") == 2 and "camera_back = 1" in handler.group(1),
              "both the hold and the give-back are read back a frame later")

    print("\n".join(failed) if failed else "harness camera: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
