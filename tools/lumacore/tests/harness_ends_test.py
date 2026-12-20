"""harness_ends_test.py: a test's "ends", "crash-at-stop" above all, without the game.

python -X utf8 -I tools/lumacore/tests/harness_ends_test.py [--work <folder>]

Judges run folders written here (run.log, facts.jsonl, a dump) with luma_test.evaluate:
- crash-at-stop: the end step reached, then a crash line, a dump and a code that is not 0: every check passes and the
  verdict is a pass;
- crash-at-stop with a crash before the end step: the verdict is "crashed";
- crash-at-stop that stopped cleanly: its crash checks fail;
- crash-at-stop without a "crash: " log expectation, or an unknown ends: refused when the test is read;
- ends "end" with a crash after the end step: still "crashed";
- ends "crash": a crash before the end step passes its checks, as before.
- ends "crash" on an Android device (HOST android-arm64, whatever computer runs the harness): no dump asked for, a signal's
  end (128 + the signal) passes and a code of 0 does not.
- a picture reference's "{renderer}" on an Android run names android-<renderer>; on a PC the renderer alone.
Exit 0 when every case holds.
"""
import json
import pathlib
import platform
import sys
import tempfile
import types

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

CRASH = "[   1.250] crash: access violation at 0x0000000000000010"
CRASH_CODE = -11 if platform.system() != "Windows" else 0xC0000005


def write_test(folder, ends, expect_crash=True):
    folder.mkdir()
    expect = [{"log": "crash: "}] if expect_crash else []
    (folder / "test.json").write_text(json.dumps({"harness": 1, "name": folder.name, "about": "ends", "bare": True,
                                                  "ends": ends, "steps": [{"at": 10, "end": True}],
                                                  "expect": expect}), encoding="utf-8")


def judge(work, name, ends, log_lines, end_frame, code, dump):
    folder = work / name
    write_test(folder, ends)
    test = luma_test.read_test(folder)
    run = folder / "run"
    run.mkdir()
    (run / "run.log").write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    facts = [{"frame": end_frame, "key": "harness.end", "value": {"frame": end_frame}}] if end_frame is not None else []
    (run / "facts.jsonl").write_text("".join(json.dumps(f) + "\n" for f in facts), encoding="utf-8")
    if dump:
        (run / "nebula-crash.dmp").write_bytes(b"MDMP")
    verdict, _, checks, _ = luma_test.evaluate(test, "d3d12", run, {"code": code, "seconds": 1.0, "mods": []})
    return verdict, {c["check"]: c["result"] for c in checks}


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    verdict, checks = judge(work, "at_stop", "crash-at-stop", ["host: started", CRASH], 10, CRASH_CODE, True)
    check(verdict == "pass", "crash-at-stop after the end step: a pass: %s" % verdict)
    check(checks.get("the run reached its end step") == "pass", "crash-at-stop: end step reached: %s" % checks)
    check(checks.get("the game crashed while it stopped, after its end step") == "pass", "crash-at-stop: crash: %s" % checks)
    check(all(r == "pass" for r in checks.values()), "crash-at-stop: every check passes: %s" % checks)

    verdict, checks = judge(work, "at_stop_early", "crash-at-stop", ["host: started", CRASH], None, CRASH_CODE, True)
    check(verdict == "crashed", "crash-at-stop before the end step: crashed: %s" % verdict)

    verdict, checks = judge(work, "at_stop_clean", "crash-at-stop", ["host: started"], 10, 0, False)
    check(checks.get("the game crashed while it stopped, after its end step") == "fail",
          "crash-at-stop that stopped cleanly: the crash check fails: %s %s" % (verdict, checks))

    verdict, checks = judge(work, "end_then_crash", "end", ["host: started", CRASH], 10, CRASH_CODE, True)
    check(verdict == "crashed", "ends end with a crash after the end step: crashed: %s" % verdict)

    verdict, checks = judge(work, "crash", "crash", ["host: started", CRASH], None, CRASH_CODE, True)
    check(verdict == "pass" and checks.get("the game ended in a crash before its end step") == "pass",
          "ends crash: passes as before: %s %s" % (verdict, checks))

    kept = luma_test.HOST
    luma_test.HOST = dict(kept, platform="android-arm64")
    try:
        verdict, checks = judge(work, "android_crash", "crash", ["host: started", CRASH], None, 128 + 11, False)
        check(verdict == "pass" and checks.get("the game ended by a signal") == "pass" and "a crash dump was written" not in checks,
              "ends crash on Android: a SIGSEGV's end passes with no dump: %s %s" % (verdict, checks))
        verdict, checks = judge(work, "android_zero", "crash", ["host: started", CRASH], None, 0, False)
        check(checks.get("the game ended by a signal") == "fail", "ends crash on Android: code 0 is no signal: %s" % checks)
    finally:
        luma_test.HOST = kept

    for name, ends, expect_crash in (("no_line", "crash-at-stop", False), ("unknown", "crash-later", True)):
        folder = work / name
        write_test(folder, ends, expect_crash)
        try:
            luma_test.read_test(folder)
            check(False, "read_test took ends %s (crash expectation %s)" % (ends, expect_crash))
        except luma_test.HarnessError:
            pass

    # A picture reference on a device names the system with the renderer (its screen and GPU are its own).
    check(luma_test.ref_renderer("vulkan", "android-arm64") == "android-vulkan", "an Android run's references are refs/android-vulkan")
    check(luma_test.ref_renderer("vulkan", "windows-x64") == "vulkan" and luma_test.ref_renderer("d3d12", "") == "d3d12",
          "a PC run's references stay refs/<renderer>")
    # A reference shared by every PC renderer is the device's own in a folder of the device's name beside it (N-2043).
    f = pathlib.Path("T")
    check(luma_test.ref_path(f, "2404-f90", "vulkan", "android-arm64") == f / "android-vulkan" / "2404-f90"
          and luma_test.ref_path(f, "refs/a.png", "vulkan", "android-arm64") == f / "refs" / "android-vulkan" / "a.png",
          "a device's own copy of a reference shared by the PC's renderers")
    check(luma_test.ref_path(f, "2404-f90", "d3d12", "windows-x64") == f / "2404-f90"
          and luma_test.ref_path(f, "refs/{renderer}/x.png", "vulkan", "android-arm64") == f / "refs" / "android-vulkan" / "x.png"
          and luma_test.ref_path(f, "refs/{renderer}/x.png", "d3d11", "windows-x64") == f / "refs" / "d3d11" / "x.png",
          "a PC run reads the shared reference; a named renderer is named as before")

    # refs writes what a picture must look like, never what it must differ from out of that same picture (the check could
    # not pass then); a reference two checks name is the "like" one's picture.
    folder = work / "refs_test"
    folder.mkdir()
    (folder / "test.json").write_text(json.dumps({
        "harness": 1, "name": "refs_test", "about": "t", "bare": True, "steps": [{"at": 5, "picture": "on"}, {"at": 6, "picture": "off"}, {"at": 9, "end": True}],
        "expect": [{"picture": "on", "unlike": "refs/{renderer}/plain.png", "beyond": {"rmse": 4.0}},
                   {"picture": "on", "unlike": "refs/{renderer}/off.png", "beyond": {"rmse": 4.0}},
                   {"picture": "off", "like": "refs/{renderer}/off.png", "within": {"rmse": 1.0}},
                   {"picture": "on", "like": "refs/{renderer}/on.png", "within": {"rmse": 1.0}}]}), encoding="utf-8")
    (work / "refs_run" / "metal" / "pictures").mkdir(parents=True)
    for picture in ("on", "off"):
        (work / "refs_run" / "metal" / "pictures" / (picture + ".png")).write_bytes(picture.encode())
    luma_test.write_refs(types.SimpleNamespace(looked=True, target=str(folder), run=str(work / "refs_run" / "metal")))
    wrote = {p.name: p.read_bytes().decode() for p in (folder / "refs" / "metal").iterdir()}
    check(wrote == {"on.png": "on", "off.png": "off"}, "refs writes the like pictures alone: %s" % wrote)

    # A step taken on some systems only (the MODS page's buttons row is shorter on Android): left out elsewhere; never
    # an end, a picture or a step after a condition.
    plan = {"steps": [{"at": 5, "key": "right"}, {"at": 6, "key": "right", "systems": ["windows", "linux", "macos", "ios"]},
                      {"at": 7, "key": "space", "systems": ["android"]}, {"at": 20, "end": True}]}
    kept = {}
    for system in ("windows", "android"):
        luma_test.HOST_SYSTEM = system
        kept[system] = [x["line"] for x in luma_test.read_steps(plan, False, None)]
    check(kept == {"windows": ["key right", "key right", "end"], "android": ["key right", "key space", "end"]},
          "a step's systems keep it on those systems only: %s" % kept)
    for bad in ({"at": 20, "end": True, "systems": ["windows"]}, {"at": 5, "picture": "x", "systems": ["windows"]},
                {"at": 5, "key": "up", "systems": []}, {"at": 5, "key": "up", "systems": ["dos"]},
                {"after": {"fact": "a", "exists": True}, "key": "up", "systems": ["windows"]}):
        try:
            luma_test.read_steps({"steps": [bad, {"at": 30, "end": True}]}, False, None)
            check(False, "a step's systems: took %s" % bad)
        except luma_test.HarnessError:
            pass

    print("\n".join(failed) if failed else "harness ends: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
