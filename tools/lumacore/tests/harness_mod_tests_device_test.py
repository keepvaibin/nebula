"""harness_mod_tests_device_test.py: mod_tests.py on an Android device (N-2043), without a device.

python -X utf8 -I tools/lumacore/tests/harness_mod_tests_device_test.py

1. device_platform: the mod platform of test-bin-<ABI> (arm64-v8a: android-arm64, x86_64: android-x64; android-arm64 else).
2. platforms_of: a mod naming none is built for the device's; one naming this computer's platform for each it names and the
   device's (the game refuses a mod naming a platform whose library is missing); one naming only others keeps them.
3. pc_start_only: a test of a start only a computer's game makes (import by start argument, hidden game files, a safe start
   asked), or whose "systems" leave Android out, is named, so a device run leaves it out; every other test is run.
   device_left_out: a test continuing from one left out is left out, naming it (tests/mods: consent/6401c-import-loads); so
   is a test needing a disc other than the device's game (tests/mods: safestart/6606 and 6607 on the US disc).
4. run_unit: a device run gives the runner --device (and --device-lock when given) and no --pak; a computer's run gives --pak.
5. DARK_RUNS: on a device, once 3 runs in a row drew no frame (timeout, frames -1) the rest are not started and judge names
   why; a run that drew resets the count; a computer's runs are never stopped.
The runner is not started: subprocess.run is replaced by one that records what it was given.
Exit 0 when every case holds.
"""
import argparse
import inspect
import json
import pathlib
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import mod_tests  # noqa: E402


def main():
    failures = []

    def check(ok, what):
        if not ok:
            failures.append(what)

    check(mod_tests.device_platform("D:/x/test-bin-arm64-v8a") == "android-arm64", "test-bin-arm64-v8a is android-arm64")
    check(mod_tests.device_platform("D:/x/test-bin-x86_64") == "android-x64", "test-bin-x86_64 is android-x64")
    check(mod_tests.device_platform("D:/x/bins") == "android-arm64", "a folder naming no ABI: android-arm64")

    host = mod_tests.HOST_PLATFORM
    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)

        def mod(name, manifest):
            folder = t / name
            folder.mkdir()
            (folder / "luma.json").write_text(json.dumps(manifest), encoding="utf-8")
            return folder

        plain = mod("plain", {"id": "plain"})
        mine = mod("mine", {"id": "mine", "code": {"platforms": [host, "linux-arm64"]}})
        other = mod("other", {"id": "other", "code": {"platforms": ["macos-arm64"]}})
        check(mod_tests.platforms_of(plain) == [host], "no platforms: this computer's")
        check(mod_tests.platforms_of(plain, "android-arm64") == ["android-arm64"], "no platforms on a device: the device's")
        check(mod_tests.platforms_of(mine, "android-arm64") == [host, "linux-arm64", "android-arm64"],
              "every platform named and the device's: %s" % mod_tests.platforms_of(mine, "android-arm64"))
        check(mod_tests.platforms_of(mine) == [host, "linux-arm64"], "on this computer the list as written")
        check(mod_tests.platforms_of(other, "android-arm64") == ["macos-arm64"], "a mod built for others only keeps them")

        check(mod_tests.pc_start_only({"mods": [{"path": "../m", "install": "import"}]}) != "", "import by start argument")
        check(mod_tests.pc_start_only({"hide_game_files": ["NebulaData/x"]}) != "", "hidden game files")
        check(mod_tests.pc_start_only({"safe_start": "asked"}) != "", "a safe start asked by argument")
        check(mod_tests.pc_start_only({"safe_start": "crash", "mods": ["../m", {"path": "../n", "install": "placed"}]}) == "",
              "a placed mod and the crash record's safe start run on a device")
        check(mod_tests.pc_start_only({"systems": ["windows", "linux", "macos"]}) != ""
              and mod_tests.pc_start_only({"systems": ["windows", "android"]}) == "",
              "a test whose systems leave Android out is left out on a device; one that names Android runs")
        chain = {"a": {"name": "a", "mods": [{"path": "../m", "install": "import"}]}, "b": {"name": "b", "continue_from": "a"},
                 "c": {"name": "c", "continue_from": "b"}, "d": {"name": "d"}, "e": {"name": "e", "continue_from": "d"}}
        check(mod_tests.device_left_out(chain, "a") == mod_tests.pc_start_only(chain["a"]) != ""
              and "continues from a" in mod_tests.device_left_out(chain, "b")
              and "continues from a" in mod_tests.device_left_out(chain, "c")
              and mod_tests.device_left_out(chain, "d") == mod_tests.device_left_out(chain, "e") == "",
              "a test continuing (at any distance) from one left out on a device is left out, naming it; others run")
        consent = mod_tests.TESTS / "consent"
        consent_tests = {n: json.loads((consent / n / "test.json").read_text(encoding="utf-8"))
                         for n in ("6401-import", "6401c-import-loads")}
        check("continues from 6401-import" in mod_tests.device_left_out(consent_tests, "6401c-import-loads"),
              "tests/mods: consent/6401c-import-loads is left out on a device with 6401-import")
        discs = {"j": {"name": "j", "disc": "RMGJ01"}, "k": {"name": "k", "continue_from": "j"}, "u": {"name": "u", "disc": "RMGE01"},
                 "n": {"name": "n"}}
        check(mod_tests.device_left_out(discs, "j", "RMGE01") == "needs disc RMGJ01: the device's game is RMGE01"
              and "continues from j" in mod_tests.device_left_out(discs, "k", "RMGE01")
              and mod_tests.device_left_out(discs, "u", "RMGE01") == mod_tests.device_left_out(discs, "n", "RMGE01") == ""
              and mod_tests.device_left_out(discs, "j", "RMGJ01") == "" and "needs disc RMGE01" in mod_tests.device_left_out(discs, "u", "RMGJ01")
              and mod_tests.device_left_out(discs, "j") == mod_tests.device_left_out(discs, "j", None) == "",
              "a test needing a disc other than the device's game is left out (and one continuing from it), naming both; "
              "the device's own disc, no disc named and an unknown device game run")
        safestart = mod_tests.TESTS / "safestart"
        safestart_tests = {n: json.loads((safestart / n / "test.json").read_text(encoding="utf-8"))
                           for n in ("6605-notice-narrow", "6606-notice-unspaced", "6607-notice-long-words")}
        check("needs disc RMGJ01" in mod_tests.device_left_out(safestart_tests, "6606-notice-unspaced", "RMGE01")
              and "needs disc RMGP01" in mod_tests.device_left_out(safestart_tests, "6607-notice-long-words", "RMGE01")
              and mod_tests.device_left_out(safestart_tests, "6605-notice-narrow", "RMGE01") == "",
              "tests/mods: safestart/6606 and 6607 are left out on a device whose game is the US disc; 6605 runs")
        plan = inspect.getsource(mod_tests.plan_origin)
        check("device_left_out(tests, name, disc)" in plan and "disc = device_disc(args.device)" in plan
              and "pc_start_only(test)" not in plan,
              "a device run leaves out by device_left_out (the chain and the device's disc), not by the test alone")
        listed = sorted("%s/%s" % (p.parent.parent.name, p.parent.name) for p in mod_tests.TESTS.glob("*/*/test.json")
                        if mod_tests.pc_start_only(json.loads(p.read_text(encoding="utf-8"))))
        # The eleven divide-fault guard tests name windows and linux (12-07): an integer divide by zero does not trap on arm64.
        divide = [n for n in listed if n.startswith("guard/") and (n.endswith("-divide") or n.endswith("-divide-bare"))]
        check("import/6102-import-refused" in listed and "draw/2404-draw-text" not in listed and len(divide) == 11
              and all(n in divide for n in listed if n.startswith("guard/")) and len(listed) - len(divide) < 20,
              "tests/mods: the import tests and the divide faults are left out on a device, the drawing ones are not: %s" % listed)

        seen = []
        real = subprocess.run

        def fake(cmd, **kw):
            seen.append([str(c) for c in cmd])
            return subprocess.CompletedProcess(cmd, 0)
        subprocess.run = fake
        try:
            unit = {"origin": "", "suite": t / "draw", "index": 0, "tag": "", "tests": ["2404-draw-text"], "run_root": t / "runs"}
            base = dict(bin="B", renderer="vulkan", commit="c", wait_while=None, pak="P.pak")
            mod_tests.run_unit(argparse.Namespace(device="SER", device_lock="L", **base), unit, t / "w1")
            mod_tests.run_unit(argparse.Namespace(device=None, device_lock=None, **base), unit, t / "w2")
            mod_tests.run_unit(argparse.Namespace(**base), unit, t / "w3")
        finally:
            subprocess.run = real
        dev, pc, old = seen
        check("--device" in dev and dev[dev.index("--device") + 1] == "SER" and "--device-lock" in dev and "--pak" not in dev,
              "a device run: --device and --device-lock, no --pak: %s" % dev)
        check("--device" not in pc and "--pak" in pc and "--device" not in old and "--pak" in old,
              "a computer's run: --pak, no --device (and an args without the device fields)")

    # 5. Dark runs: the fake runner files each test's result, drawn or not as `dark` says.
    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        started = []
        dark = {}

        def runner(cmd, **kw):
            name = cmd[cmd.index("--test") + 1]
            started.append(name)
            folder = t / "runs" / "runs" / "guard" / name / "vulkan"
            folder.mkdir(parents=True, exist_ok=True)
            result = {"verdict": "timeout", "frames": -1} if dark[name] else {"verdict": "pass", "frames": 900}
            (folder / "result.json").write_text(json.dumps(result), encoding="utf-8")
            return subprocess.CompletedProcess(cmd, 0)

        def go(names, device):
            started.clear()
            args = argparse.Namespace(bin="B", renderer="vulkan", commit="c", wait_while=None, pak="P.pak", device=device,
                                      device_lock=None)
            for i, name in enumerate(names):
                unit = {"origin": "", "suite": t / "guard", "index": i, "tag": "", "tests": [name], "run_root": t / "runs"}
                mod_tests.run_unit(args, unit, t / ("w-%s-%s" % (device, i)))
            return args

        real = subprocess.run
        subprocess.run = runner
        try:
            names = ["a", "b", "c", "d", "e", "f", "g"]
            dark.update({"a": True, "b": False, "c": True, "d": True, "e": True, "f": True, "g": True})
            args = go(names, "SER")
            check(started == ["a", "b", "c", "d", "e"], "three dark runs in a row stop the device's run, b reset it: %s" % started)
            check("3 runs in a row on SER drew no frame (the last guard/e)" in getattr(args, "dark_stop", ""),
                  "the reason names the device and the last dark run: %r" % getattr(args, "dark_stop", ""))
            log = t / "w-SER-5" / "logs" / "guard-vulkan-5.log"
            check(log.exists() and "not started" in log.read_text(encoding="utf-8"), "a test not started says so in its log")
            rows = mod_tests.judge(args, [("guard", t / "guard", "f", None, False)], t / "runs", {})
            check(rows and rows[0][2] == "no-result" and rows[0][3].startswith("not started: 3 runs in a row"),
                  "judge's row for a test not started gives the reason: %s" % rows)
            for name in names:
                (t / "runs" / "runs" / "guard" / name / "vulkan" / "result.json").unlink(missing_ok=True)
            go(names, None)
            check(started == names, "a computer's dark runs never stop the run: %s" % started)
        finally:
            subprocess.run = real

    for f in failures:
        print("FAIL:", f)
    print("mod_tests on a device: %s" % ("holds" if not failures else "%d failures" % len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
