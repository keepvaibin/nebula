"""harness_freeze_test.py: the `freeze` step (the world held for still pictures), without the game.

python -X utf8 -I tools/lumacore/tests/harness_freeze_test.py

The runner (tools/lumacore/luma_test.py) and the game half's source (tools/test_driver/luma_test/luma_test.c):
- {"freeze": true} is the plan line `game freeze 1` at its frame, {"freeze": false} `game freeze 0`; the steps after it keep
  their frames (the frames go on while the world is held), so a picture 64 frames later is at that frame;
- anything but true or false (1, "yes", a list) is a harness error that names the step; a bare test (no game half) has none;
- the game half takes the line `freeze` with 1 or 0 only, holds the world through the time service's hold and lets it go
  through its release, and answers the line as failed without the time service (the step ends as setup-failed instead of
  taking a moving picture as a still one).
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


def main():
    got = lines([{"at": 240, "freeze": True}, {"at": 304, "picture": "still"}, {"at": 320, "freeze": False},
                 {"at": 330, "end": True}])
    check(got == [(240, "game freeze 1"), (304, "picture still"), (320, "game freeze 0"), (330, "end")],
          "the plan lines of a freeze, a picture 64 frames on, a let-go and the end: %s" % got)
    got = lines([{"at": 100, "freeze": True}, {"at": 400, "end": True}])
    check(got == [(100, "game freeze 1"), (400, "end")], "a freeze held to the end: %s" % got)

    for bad in (1, 0, "yes", [True], None, 64):
        why = refused([{"at": 100, "freeze": bad}, {"at": 400, "end": True}])
        check(why is not None and "steps[0].freeze" in why, "freeze %r refused, naming the step: %s" % (bad, why))
    why = refused([{"at": 100, "freeze": True}, {"at": 400, "end": True}], bare=True)
    check(why is not None and "bare test" in why, "a bare test refuses freeze: %s" % why)
    why = refused([{"at": 100, "freeze": True, "frames": 64}, {"at": 400, "end": True}])
    check(why is not None and "frames" in why, "freeze takes no frames: %s" % why)

    source = (TREE / "tools/test_driver/luma_test/luma_test.c").read_text(encoding="utf-8")
    handler = re.search(r'if \(same\(w\.word\[0\], "freeze"\) && w\.count == 2u\) \{(.*?)\n    \}\n', source, re.S)
    check(handler is not None, "the game half has a freeze line")
    if handler is not None:
        body = handler.group(1)
        check('same(w.word[1], "1")' in body and 'same(w.word[1], "0")' in body, "the game half takes 1 or 0 only")
        check("time_service->hold(self)" in body and "time_service->release(self)" in body,
              "the game half holds and lets go through the time service")
        check(re.search(r"time_service == 0\)\s*\{\s*finish\(0,", body) is not None,
              "the game half fails the line without the time service")
        check(body.count("finish(0,") >= 3 and "finish(1, 0)" in body, "every refusal answers the line as failed")

    print("\n".join(failed) if failed else "harness freeze: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
