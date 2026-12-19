"""harness_devices_test.py: the `controller` and `mouse` steps (a run's own controllers and mouse), without the game.

python -X utf8 -I tools/lumacore/tests/harness_devices_test.py [--work <folder>]

- the host half gives the plan's controllers and mouse at each frame: plugged in, held for their frames, let go, a mouse
  where it last was, unplugged;
- a plan without such a step gives none (the machine's own are played);
- a controller held before it is plugged in, and a malformed line, end the run with the reason;
- the runner writes the plan lines, and refuses malformed steps.
Exit 0 when every case holds.
"""
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent))
import harness_wait_test  # noqa: E402
import luma_test  # noqa: E402
from harness_steps_test import run  # noqa: E402

STEPS = [
    {"at": 0, "controller": {"number": 1, "plug": "xbox"}},
    {"at": 0, "mouse": {"plug": True}},
    {"at": 4, "controller": {"number": 2, "plug": "playstation"}},
    {"at": 6, "controller": {"number": 2, "hold": ["SOUTH"], "right": [0.5, -1], "frames": 2}},
    {"at": 7, "controller": {"number": 1, "left": [0, 1], "triggers": [0, 1], "frames": 1}},
    {"at": 10, "mouse": {"at": [1, 0.5], "hold": ["LEFT"], "frames": 2}},
    {"at": 14, "controller": {"number": 2, "unplug": True}},
    {"at": 16, "mouse": {"unplug": True}},
    {"at": 20, "end": True},
]
LINES = ["controller 1 plug xbox", "mouse plug", "controller 2 plug playstation",
         "controller 2 play SOUTH 0.0 0.0 0.5 -1.0 0.0 0.0 2", "controller 1 play - 0.0 1.0 0.0 0.0 0.0 1.0 1",
         "mouse play 1.0 0.5 LEFT 2", "controller 2 unplug", "mouse unplug", "end"]
REST = " pad 1 0 0 0,0 0,0 0,0"
SECOND = " pad 2 2 0 0,0 0,0 0,0"
DEVICES = [(0, REST + " mouse 0,0 0"), (4, REST + SECOND + " mouse 0,0 0"),
           (6, REST + " pad 2 2 1000 0,0 0.5,-1 0,0 mouse 0,0 0"),
           (7, " pad 1 0 0 0,1 0,0 0,1 pad 2 2 1000 0,0 0.5,-1 0,0 mouse 0,0 0"),
           (8, REST + SECOND + " mouse 0,0 0"), (10, REST + SECOND + " mouse 1,0 1"), (12, REST + SECOND + " mouse 1,0 0"),
           (14, REST + " mouse 1,0 0"), (16, REST)]


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    exe = harness_wait_test.build(work)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append("FAILED: " + what)

    steps = luma_test.read_steps({"steps": STEPS}, False, None)
    check([s["line"] for s in steps] == LINES, "the plan lines: %s" % [s["line"] for s in steps])
    plan = "".join("step %d %s\n" % (s["at"], line) for s, line in zip(STEPS, LINES))
    end, printed = run(exe, work, "devices", plan, False)
    check(end is not None and end["key"] == "harness.end", "the run ends: %s" % end)
    seen = [l.split(" ", 2) for l in printed if l.startswith("devices ")]
    base = int(seen[0][1]) if seen else 0
    got = [(int(w[1]) - base, " " + w[2] if len(w) > 2 else "") for w in seen]
    # The host asks before frame 0 too: nothing is attached then.
    want = DEVICES
    if got and got[0][1] == "":
        got = [(f - (got[1][0] if len(got) > 1 else 0), what) for f, what in got[1:]]
    check(got == want, "the devices given:\n  %s\n  wanted\n  %s" % (got, want))

    end, printed = run(exe, work, "none", "step 5 hold A 3\nstep 20 end\n", False)
    check(not [l for l in printed if l.startswith("devices ")], "a plan without them gives no devices: %s" % printed)
    end, _ = run(exe, work, "unplugged", "step 5 controller 1 play SOUTH 0 0 0 0 0 0 3\nstep 20 end\n", False)
    check(end is not None and "controller 1 is not plugged in" in str(end["value"].get("reason")), "held unplugged: %s" % end)
    for name, line in (("five", "controller 5 plug xbox"), ("kind", "controller 1 plug wii"), ("button", "controller 1 play A 0 0 0 0 0 0 3"),
                       ("stick", "controller 1 play - 2 0 0 0 0 0 3"), ("frames", "controller 1 play - 0 0 0 0 0 0 0"),
                       ("mouse", "mouse play 0 0 SOUTH 3"), ("mouse_word", "mouse shake")):
        end, _ = run(exe, work, "bad_" + name, "step 5 %s\nstep 20 end\n" % line, False)
        check(end is not None and end["value"].get("verdict") == "harness-error", "%s refused: %s" % (line, end))
    for bad in ({"number": 0, "plug": "xbox"}, {"number": 5, "plug": "xbox"}, {"number": 1, "plug": True}, {"number": 1},
                {"number": 1, "plug": "xbox", "frames": 2}, {"number": 1, "hold": ["A"], "frames": 2}, {"number": 1, "hold": ["SOUTH"]},
                {"number": 1, "left": [0, 2], "frames": 2}, {"number": 1, "triggers": [-1, 0], "frames": 2}, {"number": 1, "frames": 2},
                {"number": 1, "unplug": False}):
        try:
            luma_test.read_steps({"steps": [{"at": 5, "controller": bad}, {"at": 20, "end": True}]}, False, None)
            check(False, "the runner took the controller step %s" % bad)
        except luma_test.HarnessError:
            pass
    for bad in ({"plug": "xbox"}, {"hold": ["LEFT"], "frames": 2}, {"at": [2, 0], "frames": 2}, {"at": [0, 0]}, {}):
        try:
            luma_test.read_steps({"steps": [{"at": 5, "mouse": bad}, {"at": 20, "end": True}]}, False, None)
            check(False, "the runner took the mouse step %s" % bad)
        except luma_test.HarnessError:
            pass
    print("\n".join(failed) if failed else "harness devices: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
