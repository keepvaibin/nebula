"""harness_paths_test.py: a test's "paths" (FRAME-MODEL 2.7.3, 2.7.4), which path the switched steps' groups draw by,
without the game.

python -X utf8 -I tools/test_driver/tests/harness_paths_test.py [--work <folder>]

1. The runner (tools/lumacore/luma_test.py): a test without "paths" writes no paths line; "old", "new", "both" and
   "both plain-unlit blended" write `paths <the same>`; "", "sideways", "old plain-unlit", "both Plain" and a number
   are harness errors that name the key; a bare test and `paths both` with "time": "real" are refused.
2. The host half (tools/test_driver/extension/harness.cpp, built as harness_wait_test.py builds it):
   - no paths line: the game is never told a path; `paths old` is mode 1 with no group at every frame; `paths new`
     is mode 2 with every group of the switch; `paths new blended` mode 2 with the blended group's bit alone;
   - `paths both plain-unlit`: mode 3 once, at the frame a picture is asked, with plain unlit's bit; the picture lists'
     presents get <name>.old.ppm and <name>.new.ppm and the frame's own present the picture itself; two pictures asked
     at one frame are compared at that frame and the next; no other frame is a picture frame;
   - a group the switch does not have (`paths both shiny`), `paths old plain-unlit` and `paths sideways` are refused
     (the run does not start).
Exit 0 only when every check holds.
"""
import json
import pathlib
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools" / "lumacore"))
sys.path.insert(0, str(TREE / "tools" / "lumacore" / "tests"))
import harness_wait_test  # noqa: E402
import luma_test  # noqa: E402

BASE = {"harness": 1, "name": "t", "about": "a", "steps": [{"at": 10, "end": True}], "expect": [{"no_log": "never"}]}

# The switch's groups in Game/Render/RenderPath.hpp's order: their bits.
GROUPS = ["plain-unlit", "plain-lit", "alpha-tested", "blended", "water-indirect", "billboard", "player-light",
          "reflection-alpha", "player-opacity", "flexible-coordinates"]
EVERY = (1 << len(GROUPS)) - 1


def bit(name):
    return 1 << GROUPS.index(name)


def read(work, name, extra):
    folder = work / name
    folder.mkdir()
    (folder / "test.json").write_text(json.dumps(dict(BASE, **extra)), encoding="utf-8")
    return luma_test.read_test(folder)


def run(exe, work, name, lines, frames=12):
    """The host half on a plan with `lines`, presented each frame: (exit code, stdout lines but the clock's)."""
    out = work / ("half-" + name)
    out.mkdir()
    (out / "pictures").mkdir()
    plan = out / "plan.txt"
    plan.write_text("harness 1\nout %s\nbare 1\n%s" % (out.as_posix(), "".join(l + "\n" for l in lines)), encoding="utf-8")
    result = subprocess.run([str(exe), "--presents", str(plan), str(frames)], capture_output=True, text=True)
    return result.returncode, [l for l in result.stdout.splitlines() if not l.startswith("clock ")], out


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    # 1. The runner.
    plain = read(work, "plain", {})
    check(plain.get("paths", "absent") is None, "a test without the key has no paths: %r" % plain.get("paths", "absent"))
    check(not any(l.startswith("paths") for l in luma_test.plan_text(plain, work / "out").splitlines()),
          "a plan without the key has no paths line")
    for n, value in enumerate(("old", "new", "both", "both plain-unlit blended", "new  water-indirect")):
        t = read(work, "good%d" % n, {"paths": value})
        line = "paths " + " ".join(value.split())
        check(line in luma_test.plan_text(t, work / "out").splitlines(), "\"paths\": %r writes `%s`" % (value, line))
    for n, (bad, extra) in enumerate((("", {}), ("sideways", {}), ("old plain-unlit", {}), ("both Plain", {}), (5, {}),
                                      ("both", {"bare": True}), ("both", {"time": "real"}))):
        try:
            read(work, "bad%d" % n, dict({"paths": bad}, **extra))
            failed.append("no harness error for paths %r %r" % (bad, extra))
        except luma_test.HarnessError as error:
            check("paths" in str(error), "the error for paths %r %r names the key: %s" % (bad, extra, error))

    # 2. The host half.
    exe = harness_wait_test.build(work)

    def modes(lines):
        return [tuple(int(x) for x in l.split()[1:]) for l in lines if l.startswith("paths ")]

    code, lines, _ = run(exe, work, "none", ["step 4 picture p", "step 4 end"])
    check(code == 0 and not modes(lines), "no paths line: no path told (%d, %s)" % (code, lines))
    code, lines, _ = run(exe, work, "old", ["paths old", "step 4 end"])
    check(code == 0 and modes(lines) and all(m == (1, 0) for m in modes(lines)), "paths old: mode 1, no group: %s" % lines)
    code, lines, _ = run(exe, work, "new", ["paths new", "step 4 end"])
    check(code == 0 and modes(lines) and all(m == (2, EVERY) for m in modes(lines)), "paths new: every group: %s" % lines)
    code, lines, _ = run(exe, work, "new-one", ["paths new blended", "step 4 end"])
    check(code == 0 and modes(lines) and all(m == (2, bit("blended")) for m in modes(lines)), "paths new blended: %s" % lines)

    code, lines, out = run(exe, work, "both", ["paths both plain-unlit", "step 3 picture a", "step 3 picture b",
                                                 "step 6 picture c", "step 8 end"])
    both = [l for l in lines if l.startswith("paths ") or l.startswith("compared ") or l.startswith("picture ")]
    pictures = out.as_posix() + "/pictures/"
    want = ["paths 3 %d" % bit("plain-unlit"), "compared %sa.old.ppm" % pictures, "compared %sa.new.ppm" % pictures,
            "picture %sa.ppm" % pictures,
            "paths 3 %d" % bit("plain-unlit"), "compared %sb.old.ppm" % pictures, "compared %sb.new.ppm" % pictures,
            "picture %sb.ppm" % pictures,
            "paths 3 %d" % bit("plain-unlit"), "compared %sc.old.ppm" % pictures, "compared %sc.new.ppm" % pictures,
            "picture %sc.ppm" % pictures]
    check(code == 0 and both == want, "paths both: each picture compared at its frame, then kept:\n  %s\nwanted\n  %s"
          % ("\n  ".join(both), "\n  ".join(want)))

    for name, line in (("shiny", "paths both shiny"), ("old-group", "paths old plain-unlit"), ("sideways", "paths sideways"),
                       ("empty", "paths")):
        code, lines, _ = run(exe, work, name, [line, "step 4 end"])
        check(code != 0 and not modes(lines), "`%s` is refused: exit %d, %s" % (line, code, lines))

    for f in failed:
        print("FAIL", f)
    print("harness_paths_test: %s" % ("pass" if not failed else "%d failed" % len(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
