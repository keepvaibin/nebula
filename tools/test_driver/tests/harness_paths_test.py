"""harness_paths_test.py: a test's "paths" (FRAME-MODEL 2.7.3, 2.7.4), which path the switched steps' groups draw by,
without the game.

python -X utf8 -I tools/test_driver/tests/harness_paths_test.py [--work <folder>]

1. The runner (tools/lumacore/luma_test.py): a test without "paths" writes no paths line; "old", "new", "new plain-unlit
   blended" write `paths <the same>`; "", "sideways", "old plain-unlit", "both", "new Plain" and a number are harness errors
   that name the key; a bare test with paths is refused.
2. The host half (tools/test_driver/extension/harness.cpp, built as harness_wait_test.py builds it):
   - no paths line: the game is never told a path; `paths old` is mode 1 with no group at every frame; `paths new`
     is mode 2 with every group of the switch (F7's one, "chunks", since R4.9 took step 4's seven); `paths new chunks`
     mode 2 with that group's bit alone;
   - with pictures asked, `paths new` is the same at every frame, picture frames too, and each picture is
     kept once under its own name: the gate's comparison (FRAME-MODEL 2.7.4) is a second run of the plan, never a second
     picture of one frame;
   - a group the switch does not have (`paths new shiny`, `paths new blended`, step 4's `paths new site-strips`),
     `paths old plain-unlit`, `paths both` and `paths sideways` are refused (the run does not start).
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

# The switch's groups in Game/Render/RenderPath.hpp's order: their bits. Step 3's ten names are no group since its last
# landing (R3.13), step 4's seven none since R4.9; F7's "chunks" is the one group.
GROUPS = ["chunks"]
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
    for n, value in enumerate(("old", "new", "new plain-unlit blended", "new  water-indirect")):
        t = read(work, "good%d" % n, {"paths": value})
        line = "paths " + " ".join(value.split())
        check(line in luma_test.plan_text(t, work / "out").splitlines(), "\"paths\": %r writes `%s`" % (value, line))
    for n, (bad, extra) in enumerate((("", {}), ("sideways", {}), ("old plain-unlit", {}), ("both", {}), ("both plain-unlit", {}),
                                      ("new Plain", {}), (5, {}), ("new", {"bare": True}))):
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
    check(code != 0 and not modes(lines), "paths new blended: no such group any more, refused: %s" % lines)
    code, lines, _ = run(exe, work, "new-chunks", ["paths new chunks", "step 4 end"])
    check(code == 0 and modes(lines) and all(m == (2, bit("chunks")) for m in modes(lines)),
          "paths new chunks: mode 2 with its bit alone: %s" % lines)

    code, lines, out = run(exe, work, "pictures", ["paths new", "step 3 picture a", "step 3 picture b",
                                                     "step 6 picture c", "step 8 end"])
    told = [l for l in lines if l.startswith("paths ")]
    kept = [l for l in lines if l.startswith("picture ")]
    pictures = out.as_posix() + "/pictures/"
    check(code == 0 and told and all(l == "paths 2 %d" % EVERY for l in told),
          "paths new: mode 2 at every frame, picture frames too: %s" % lines)
    check(kept == ["picture %s%s.ppm" % (pictures, n) for n in ("a", "b", "c")],
          "each picture kept once under its own name, no second picture of a frame: %s" % kept)
    check(not any(".old" in l or ".new" in l or l.startswith("compared ") for l in lines), "no picture list's file: %s" % lines)

    for name, line in (("shiny", "paths new shiny"), ("step-4", "paths new site-strips"),
                       ("old-group", "paths old plain-unlit"), ("both", "paths both"),
                       ("sideways", "paths sideways"), ("empty", "paths")):
        code, lines, _ = run(exe, work, name, [line, "step 4 end"])
        check(code != 0 and not modes(lines), "`%s` is refused: exit %d, %s" % (line, code, lines))

    for f in failed:
        print("FAIL", f)
    print("harness_paths_test: %s" % ("pass" if not failed else "%d failed" % len(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
