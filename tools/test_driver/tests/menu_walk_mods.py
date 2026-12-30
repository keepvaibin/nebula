# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""menu_walk_mods.py: the mod UI tests' steps walked on the settings menu itself, with no game.

python -X utf8 -I tools/test_driver/tests/menu_walk_mods.py --walk <menu_walk> --extension <nebula_test_extension>
    --mod-library <a mod's library> [--importer <nebula_import>] [--tests <tests/mods>] [--work <folder>] [--only <text>]

Each test under tests/mods that opens the MODS page or answers it (by menu steps, luma_test.py read_menu_step, or keys) is
prepared by the runner's own code (its mods, its settings, its plan), run by menu_walk (menu_walk_tests.cpp: the harness in the
test extension and the host's menu, a stand-in for the game), and its fact checks are judged by the runner's own judge.
What needs the game is left to the game's run and counted here: pictures, log lines, the facts mods' code and the game
write. A test that continues one which crashed starts from the crash record that run leaves.
Exit 0 when every test walks to its end and every fact check of its own holds.
"""
import argparse
import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import threading
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]

# The facts the host's menu writes: the ones a walk can judge.
MENU_FACTS = re.compile(r"(consent|crash|common|import|modscreen)\.|modlog\.page$")
# The one entry of the mod log, for the tests that read it: the log itself is the game's.
LOG_ENTRIES = {"jl-repeat": ["jl-repeat", "jl_repeat.lumi", "12", "1000"]}


BUILDING = threading.Lock()


def with_code(luma_test, folder, work, library_of):
    """The mod's folder, or where the mod is built from source (LumaLink builds it for the game's run), a copy with a
    stand-in for its library: nothing here starts a mod's code."""
    if not (folder / "source").is_dir() or (folder / "code").is_dir():
        return folder
    copy = work / "built" / folder.name
    with BUILDING:      # walks run side by side and may want the same mod
        if not copy.exists():
            shutil.copytree(folder, copy)
            library = copy / "code" / luma_test.HOST["platform"] / ("mod" + luma_test.HOST["ending"])
            library.parent.mkdir(parents=True)
            shutil.copy2(library_of, library)  # a library of this system; never loaded
            manifest = json.loads((copy / "luma.json").read_text(encoding="utf-8"))
            manifest.setdefault("code", {})["platforms"] = [luma_test.HOST["platform"]]
            (copy / "luma.json").write_text(json.dumps(manifest, indent=2, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    return copy


def needs_the_game(raw, importer):
    """Why a test cannot be walked here ("" when it can): what it walks to comes from a mod that runs, or from an import
    that is taken, which the importer's library decides (without `importer` every import is refused)."""
    if any("call" in s for s in raw["steps"]):
        return "its steps call the game"
    if any(isinstance(s.get("expect"), dict) and str(s["expect"].get("fact", "")).startswith("mod.") for s in raw["steps"]):
        return "a step waits for what a running mod's code says"
    if any("at" in s["mouse"] for s in raw["steps"] if isinstance(s.get("mouse"), dict)):
        return "it points at a place in the game's window, and there is none here"
    if raw.get("link"):
        return "its question comes from the link a start of the game is given"
    if any(s.get("wait", {}).get("row") == "S.CODE_TIME" for s in raw["steps"] if isinstance(s.get("wait"), dict)):
        return "the row it waits for is the time a running mod's code takes"
    if not importer and any(m.get("install") == "import" for m in raw.get("mods", []) if isinstance(m, dict)) and \
            any(s["wait"].get("screen") == "consent" for s in raw["steps"] if isinstance(s.get("wait"), dict)):
        return "its question follows an import that is taken, and no --importer is given"
    return ""


def walk(luma_test, test, args, work, done):
    """The run folder of `test`, walked (once: `done`), after the one it continues."""
    if test["folder"] in done:
        return done[test["folder"]]
    run = work / test["folder"].parent.name / test["folder"].name
    previous = None
    if test["continue_from"]:
        before = luma_test.read_test(test["folder"].parent / test["continue_from"])
        previous = walk(luma_test, before, args, work, done)[0]
    for sub in ("saves", "settings", "appdata", "pictures", "bin"):
        (run / sub).mkdir(parents=True)
    if previous is not None:
        for sub in ("saves", "settings"):
            shutil.rmtree(run / sub)
            shutil.copytree(previous / sub, run / sub)
    settings = run / "settings"
    for m in test["mods"]:
        m["path"] = with_code(luma_test, m["path"].resolve(), work, args.mod_library)
    mods, extra = luma_test.place_mods(test, settings, previous, {})
    luma_test.write_run_settings(test, settings)
    if test["ends"] == "crash":
        # No game to crash: what its crash reporter leaves (galaxy/mod_crash.h), naming the mod the test is about: an id of
        # the characters the record takes (mods.cpp id_char), a modpack's member as pack+mod.
        named = next(m.group(1) for c in test["expect"] for m in [re.match(r"mod\.([a-z0-9._+-]+)\.(?:entered|started)$", c.get("key", ""))] if m)
        phase = "play" if test["has_stage"] else "start"
        (settings / "mods" / ".crash").write_bytes(("nebula crash 1\nphase %s\ncode 1\nmod %s\n" % (phase, named)).encode())
        done[test["folder"]] = (run, 0, mods)
        return done[test["folder"]]
    plan = luma_test.plan_text(test, run.as_posix()).replace("\nbare 0\n", "\nbare 1\n")
    plan = "".join(line for line in plan.splitlines(True) if not line.startswith("setup "))
    (run / "plan.txt").write_text(plan, encoding="utf-8", newline="\n")
    env = dict(os.environ, LUMA_HARNESS_PLAN=str(run / "plan.txt"), NEBULA_WORK=str(run), NEBULA_SETTINGS=str(settings),
               NEBULA_SAVES=str(run / "saves"), NEBULA_APPDATA=str(run / "appdata"), LOCALAPPDATA=str(run / "appdata"),
               GALAXY_RENDER_CONFIG_PATH=str(settings / "config.ini"),
               GALAXY_RUNTIME_SETTINGS_PATH=str(settings / "runtime_settings.ini"), GALAXY_CRASH_DUMP_DIR=str(run))
    if sys.platform == "linux":
        env["XDG_DATA_HOME"] = str(run / "appdata")
    elif sys.platform == "darwin":
        env["HOME"] = str(run / "appdata")
    command = [str(args.program), "--settings", str(settings), "--saves", str(run / "saves"), "--crash-dumps", str(run),
               "--extension", str(args.extension), "--words", str(TREE / "localization" / "NebulaText.tsv"),
               "--column", test["language"] or "UsEnglish"] + extra
    for mod_id, _ in mods:
        command += ["--log-entry"] + LOG_ENTRIES[mod_id] if mod_id in LOG_ENTRIES else []
    with open(run / "run.log", "wb") as log:
        code = subprocess.run(command, env=env, stdout=log, stderr=subprocess.STDOUT, cwd=run, timeout=90).returncode
    done[test["folder"]] = (run, code, mods)
    return done[test["folder"]]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--walk", required=True, type=pathlib.Path)
    p.add_argument("--extension", required=True, type=pathlib.Path)
    p.add_argument("--mod-library", required=True, type=pathlib.Path)
    p.add_argument("--importer", type=pathlib.Path)
    p.add_argument("--tests", type=pathlib.Path, default=TREE / "tests" / "mods")
    p.add_argument("--work", type=pathlib.Path)
    p.add_argument("--only", default="")
    args = p.parse_args()
    sys.path.insert(0, str(TREE / "tools" / "lumacore"))
    import luma_test

    work = args.work.resolve() if args.work else pathlib.Path(tempfile.mkdtemp(prefix="menu-walk-"))
    if work.exists():
        shutil.rmtree(work)
    (work / "program").mkdir(parents=True)
    args.program = pathlib.Path(shutil.copy2(args.walk, work / "program" / args.walk.name))
    args.extension = args.extension.resolve()
    if args.importer:
        shutil.copy2(args.importer, work / "program" / args.importer.name)  # the game loads it from beside itself
    failed, walked, judged, left, game = [], 0, 0, 0, 0
    chains = {}     # by the test a chain begins with: its members continue from one another, so they walk one after another
    for file in sorted(args.tests.glob("*/*/test.json")):
        raw = json.loads(file.read_text(encoding="utf-8"))
        if not isinstance(raw.get("steps"), list) or not any(luma_test.is_menu_step(s) or s.get("settings") == "mods" for s in raw["steps"]):
            continue
        name = file.parent.relative_to(args.tests).as_posix()
        if args.only not in name:
            continue
        needs = needs_the_game(raw, args.importer)
        if needs:
            print("game %s: %s" % (name, needs), flush=True)
            game += 1
            continue
        test = luma_test.read_test(file.parent)
        first = test
        while first["continue_from"]:
            first = luma_test.read_test(first["folder"].parent / first["continue_from"])
        chains.setdefault(first["folder"], []).append((name, test))

    def walk_chain(chain):
        done, out = {}, []
        for name, test in chain:
            run, code, mods = walk(luma_test, test, args, work, done)
            out.append((name, test, code) + tuple(luma_test.evaluate(test, "d3d12", run, {"code": code, "seconds": 1.0, "mods": mods})[2:4]))
        return out

    with concurrent.futures.ThreadPoolExecutor(min(8, os.cpu_count() or 1)) as pool:
        results = sorted((r for chain in pool.map(walk_chain, chains.values()) for r in chain), key=lambda r: r[0])
    for name, test, code, checks, facts in results:
        walked += 1
        problems = ["the walk ended with %s" % code] if code != 0 else []
        stop = [f["value"].get("reason") for f in facts if f["key"] == "harness.stop"]
        problems += stop
        if not stop and not any(f["key"] == "harness.end" for f in facts):
            problems.append("it did not reach its end step")
        own = [c for c in checks if c["check"].startswith("fact ")]
        for c in own:
            key = c["check"].split(" ", 2)[1]
            if not MENU_FACTS.match(key) or (key.startswith("import.") and not args.importer):
                left += 1
                continue
            judged += 1
            if c["result"] != "pass":
                problems.append("%s: %s" % (c["check"], json.dumps(c["actual"], ensure_ascii=False)[:600]))
        left += len(test["expect"]) - len(own)
        print("%s %s" % ("FAIL" if problems else "ok  ", name), flush=True)
        for problem in problems:
            print("     " + problem, flush=True)
        if problems:
            failed.append(name)
    print("menu walk: %d tests, %d failed; %d checks judged, %d left to the game's run, and %d tests whole" % (
        walked, len(failed), judged, left, game))
    if walked == 0:
        print("menu walk: no test has menu steps")
    elif not failed and not args.work:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if failed or walked == 0 else 0


if __name__ == "__main__":
    sys.exit(main())
