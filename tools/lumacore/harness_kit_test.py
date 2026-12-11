"""The test kit as it ships beside the game, with no source tree around it (MODQA-020).

LumaLink's `lumalink test --bin <Nebula folder>` runs <folder>/tools/lumacore/luma_test.py, and LumaLink's Setup installs
the same files in its test folder. They are luma_test.py and capabilities.json in tools/lumacore, and settings_args.py in
tools/verify. The kit has no tools/gate (the source tree's own run control) and no luma_test_android.py. This test copies
those files to a folder of their own and checks two things. The runner gets through its imports and refuses with a plain
message (a held run lock, a device run). settings_args.py runs. No game is started.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[2]
KIT = {"tools/lumacore/luma_test.py", "tools/lumacore/capabilities.json", "tools/verify/settings_args.py"}
ENV_EXIT = 3

failures = []


def expect(ok, what):
    if not ok:
        failures.append(what)
        print("FAIL: " + what)


def run(*arguments):
    done = subprocess.run([sys.executable, "-I", *map(str, arguments)], capture_output=True, text=True, timeout=120)
    return done.returncode, done.stdout + done.stderr


with tempfile.TemporaryDirectory() as temp:
    kit = pathlib.Path(temp) / "Nebula"
    for name in KIT:
        (kit / name).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(TREE / name, kit / name)
    runner = kit / "tools" / "lumacore" / "luma_test.py"
    held = pathlib.Path(temp) / "held.lock"
    held.write_text("harness_kit_test", encoding="utf-8")
    work = pathlib.Path(temp) / "work"

    code, out = run(runner, "run", kit / "none", "--bin", kit, "--work", work, "--lock", held)
    expect(code == ENV_EXIT and "run.lock held: harness_kit_test" in out, "the kit's runner gets to the run lock: %d %s" % (code, out.strip()[-300:]))

    code, out = run(runner, "run", kit / "none", "--bin", kit, "--work", work, "--lock", pathlib.Path(temp) / "free.lock",
                    "--device", "none")
    expect(code == ENV_EXIT and "--device runs need luma_test_android.py" in out, "a device run is refused plainly: %d %s" % (code, out.strip()[-300:]))

    code, out = run(runner, "run", kit / "none", "--bin", kit, "--work", work, "--lock", pathlib.Path(temp) / "free.lock",
                    "--yield-lock", pathlib.Path(temp) / "yield")
    if sys.platform == "win32":
        expect(code == ENV_EXIT and "--yield-lock needs tools/gate/yielding.py" in out, "the measurement lock is refused plainly: %d %s" % (code, out.strip()[-300:]))

    code, out = run(kit / "tools" / "verify" / "settings_args.py", pathlib.Path(temp) / "settings")
    expect(code == 0 and (pathlib.Path(temp) / "settings" / ".run_settings.json").is_file(), "settings_args.py runs: %d %s" % (code, out.strip()[-300:]))

if failures:
    print("harness_kit_test: %d failed" % len(failures))
    sys.exit(1)
print("harness_kit_test: pass")
