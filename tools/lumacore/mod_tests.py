"""mod_tests.py: the mod system's tests in the gate (tests/mods). Python 3, standard library.

    mod_tests.py --renderer d3d12|vulkan|d3d11 --bin <folder> --work <folder> [--only suite[/test]] [--lock <file>]
                 [--jobs n] [--pak <file>]
    mod_tests.py --renderer vulkan --device SERIAL --bin <test-bin-ABI> --work <folder> [--device-lock <file>] ...

With --device the tests run on an Android device over adb (luma_test.py --device, luma_test_android.py: the test app
dev.nebula.galaxy.test prepared with its game data, the device's lock held by the caller or taken with --device-lock), one
at a time, and every mod is built for the device's platform (android-arm64 from test-bin-arm64-v8a) where it would be built
for this computer's: a mod whose luma.json names none is built for the device's, one that names this computer's platform for
the device's too (N-2043).

The lumalink program and LumaLink's tree are the LumaLink commit in tools/lumacore/lumalink.commit: without LUMALINK,
that commit is fetched into a checkout of its own (--lumalink-cache, default ./lumalink-pin, kept between runs so the
build is incremental; the repository is LUMALINK_REPO, default github.com/keepvaibin/lumalink) and built there, and its
tests/game (the tests of LumaKit and LumaScript) run here too, with its own lumakit/ as the kit under test.
LUMALINK names another lumalink program instead (a LumaLink tree under work), with LUMALINK_TREE its checkout; without
LUMALINK_TREE, the checkout the program was built in (<checkout>/target/...); for a program built in none, only this
tree's tests run, and a row says so (not a pass).

The tests are copied into <work>/tree (never built in the source tree), every mod there with a source/ folder is built
with `lumalink build` for the platforms its luma.json's "code" names (else this system's), and every suite.json is run
by luma_test.py on the one renderer asked. A test whose test.json lists renderers runs only on those.

The copy and its built mods are kept between runs (mod_prepare.py): a mod is built again only when something its build reads
has changed, whichever tests are asked for. --only names a suite or a test; a name that is neither ends the run before anything
starts, and a test asked for by its name that this run leaves out is a row that is no pass. --list says, as JSON lines, every test
the run would play and why, and plays nothing. --results gives the runs a folder of their own, which must not exist yet.

The documentation's example mods (docs/modding/examples) are copied and built too, LumaLink's lumakit/ beside them as
an installed game's kit, and each one's tests/ run as a suite labelled examples/<mod>/tests: every test folder there, in
name order, LumaKit installed before a mod that needs it (a player's game installs it at start; `lumalink test` takes it
from there).

One row per test: suite/name, renderer, verdict, reason. A test with an expected.json (the harness's own tests) passes
when the runner answered as expected.json says (harness_self.py), so a test that must fail passes by failing. A test
whose expected.json has "twice_same_facts" is run twice and passes when both runs left the same facts (but the keys
its "except" lists: measured times).
Exit 0 only when every row is a pass.
"""
import argparse
import concurrent.futures
import json
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import time

# Its neighbours by path: the gate runs Python isolated (-I), which leaves the script's own folder off the path.
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import harness_self  # noqa: E402
import mod_prepare  # noqa: E402

TREE = pathlib.Path(__file__).resolve().parents[2]
TESTS = TREE / "tests" / "mods"
RUNNER = TREE / "tools" / "lumacore" / "luma_test.py"
# Beside each suite.json of the copy, its list as copied: run_suite rewrites suite.json to the tests one run takes (the
# runner reads a suite by that name), so a later run of the same copy reads what the suite holds from here.
COPIED = "suite.copied.json"
# Files outside tests/mods that the tests' sources include, by their path in the tree.
INCLUDED = ["tools/test_driver/extension/luma_test_services.h"]
# The documentation's example mods: built and run as the tests are (examples/<mod>/tests, write_example_suites).
EXAMPLES = TREE / "docs" / "modding" / "examples"
HOST_PLATFORM = {"Windows": "windows-x64", "Linux": "linux-x64"}.get(platform.system(), "windows-x64")
if platform.machine().lower() in ("arm64", "aarch64"):
    HOST_PLATFORM = HOST_PLATFORM.replace("x64", "arm64")
# A device's mod platform by the ABI of build_apk.ps1's test-bin-<ABI> folder (luma_test_android.py ABIS).
DEVICE_PLATFORMS = {"arm64-v8a": "android-arm64", "x86_64": "android-x64"}


def device_platform(bin_dir):
    """The mod platform of a device run, read from its bin folder's name (test-bin-<ABI>); android-arm64 when it names none."""
    name = pathlib.Path(bin_dir).name
    for abi, code in DEVICE_PLATFORMS.items():
        if name.endswith(abi):
            return code
    return "android-arm64"


def copies(ll_tree):
    """(source folder, its place under <work>/tree): what is copied and built."""
    out = [(TESTS, "tests/mods")] + [(TREE / name, name) for name in INCLUDED] + [(EXAMPLES, "examples")]
    if ll_tree is not None:
        # LumaKit beside the tests' mods, where `lumalink build` looks first for a mod a mod needs (../<id>), and
        # where the tests name it (../../mods/lumakit); without it, the build would take this machine's installed kit.
        out += [(ll_tree / "tests" / "game", "lumalink/tests/game"), (ll_tree / "lumakit", "lumalink/tests/game/mods/lumakit"),
                (ll_tree / "lumakit", "examples/lumakit")]
    return out


def example_mods(tree: pathlib.Path):
    """The example mods of the copy (examples/<mod> with luma.json and tests/), in name order."""
    root = tree / "examples"
    return sorted(p for p in root.iterdir() if (p / "luma.json").is_file() and (p / "tests").is_dir()) if root.is_dir() else []


def write_example_suites(tree: pathlib.Path):
    """Each example's tests/ in the copy made a suite: suite.json lists every folder holding a test.json, in name order
    (luma_test.py runs a test after the one it continues from, chains), and each test of a mod that needs LumaKit (its
    luma.json's "needs") installs the kit first, as a player's game installs it at start, unless it names a kit itself.
    A mod that does not need it gets no kit: the host loads a kit only for a mod that needs it, and the runner checks
    that every mod a test lists loaded."""
    kit = tree / "examples" / "lumakit"
    for mod in example_mods(tree):
        suite = mod / "tests"
        names = sorted(p.parent.name for p in suite.glob("*/test.json"))
        (suite / "suite.json").write_text(json.dumps({"harness": 1, "tests": names}, indent=2) + "\n", encoding="utf-8")
        if not (kit / "luma.json").is_file() or not needs_kit(mod):
            continue
        for name in names:
            path = suite / name / "test.json"
            test = json.loads(path.read_text(encoding="utf-8"))
            listed = test.get("mods", [])
            if any(manifest_id(m) == "lumakit" for m in test_mods(suite / name, test) if (m / "luma.json").is_file()):
                continue
            test["mods"] = [os.path.relpath(kit, suite / name).replace(os.sep, "/")] + listed
            path.write_text(json.dumps(test, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")


def needs_kit(mod: pathlib.Path):
    """Whether the mod's luma.json names LumaKit among its needs."""
    try:
        needs = json.loads((mod / "luma.json").read_text(encoding="utf-8")).get("needs") or []
    except (OSError, ValueError):
        return False
    return any(isinstance(n, dict) and n.get("id") == "lumakit" for n in needs)


def example_origins(tree: pathlib.Path, run_root: pathlib.Path):
    """(label prefix, the copy's folder holding the suite, the runs' folder) of each example mod."""
    return [("examples/%s/" % mod.name, mod, run_root / "examples" / mod.name) for mod in example_mods(tree)]


def mod_folders(root: pathlib.Path):
    """Every mod folder (luma.json beside source/) under the copy; tests/mods/src holds shared sources, no mods."""
    shared = root / "tests" / "mods" / "src"
    return sorted(p.parent for p in root.rglob("source") if p.is_dir() and (p.parent / "luma.json").is_file()
                  and shared not in p.parents)


def manifest_of(mod: pathlib.Path):
    try:
        m = json.loads((mod / "luma.json").read_text(encoding="utf-8"))
    except ValueError:
        return {}
    return m if isinstance(m, dict) else {}


def manifest_id(mod: pathlib.Path):
    return manifest_of(mod).get("id", mod.name)


def needed_ids(mod: pathlib.Path):
    return [n.get("id") for n in manifest_of(mod).get("needs", []) if isinstance(n, dict)]


def cargo_environment():
    """The environment LumaLink is built in, the same from every shell. liblzma-sys asks to be built again when PKG_CONFIG_PATH changes, and
    Git Bash sets it in a login shell only: each change of shell built LumaLink again (3 min) and, its program being new, every
    mod with it (12-16). A Windows build finds no library that way."""
    return {k: v for k, v in os.environ.items() if os.name != "nt" or "PKG_CONFIG" not in k.upper()}


def platforms_of(mod: pathlib.Path, target=HOST_PLATFORM):
    """The platforms a mod is built for: its luma.json's, else `target` (the platform the game runs on). For another target
    than this computer (a device), a list that names this computer's platform gains the target's: every platform it
    names is built, since the game refuses a mod whose luma.json names a platform its library is missing for (L501)."""
    try:
        manifest = json.loads((mod / "luma.json").read_text(encoding="utf-8"))
    except ValueError:
        return [target]
    code = manifest.get("code") if isinstance(manifest, dict) else None
    platforms = code.get("platforms") if isinstance(code, dict) else None
    if not (isinstance(platforms, list) and platforms):
        return [target]
    listed = list(platforms)
    if target != HOST_PLATFORM and HOST_PLATFORM in listed and target not in listed:
        listed.append(target)
    return listed


def build_one(lumalink, mod, names, sdk, log_folder, target=HOST_PLATFORM):
    cmd = [str(lumalink), "build", str(mod), "--names", str(names), "--sdk", str(sdk)]
    for p in platforms_of(mod, target):
        cmd += ["--platform", p]
    r = subprocess.run(cmd, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if r.returncode != 0:
        log = log_folder / (mod.relative_to(log_folder.parent / "tree").as_posix().replace("/", "_") + ".log")
        log.write_text(" ".join(cmd) + "\n" + r.stdout + r.stderr, encoding="utf-8")
        last = [line for line in (r.stdout + r.stderr).splitlines() if line.strip()]
        return mod, (last[-1] if last else "exit %d" % r.returncode)
    return mod, None


def names_folder(args):
    """The folder with the game's self-description: the bin folder's luma/, or the bin folder."""
    names = pathlib.Path(args.bin) / "luma"
    if not (names / "luma_types.json").exists() and (pathlib.Path(args.bin) / "luma_types.json").exists():
        names = pathlib.Path(args.bin)
    return names


def bring_copy(args, lumalink, work, ll_tree):
    """The tests' copy in <work>/tree made equal to the sources (mod_prepare.Prepared), the builds that are still current in place."""
    target = getattr(args, "target", HOST_PLATFORM)
    ready = mod_prepare.Prepared(work, copies(ll_tree), lumalink, TREE / "native" / "include", names_folder(args),
                                 lambda mod: platforms_of_source(ready, mod, target), how=(pathlib.Path(__file__).resolve(),),
                                 check_all=getattr(args, "check_all", False))
    bring_tree(ready)
    return ready


def bring_tree(ready):
    ready.bring(own=(COPIED,))
    write_example_suites(ready.tree)
    for listed in ready.tree.rglob("suite.json"):
        shutil.copy2(listed, listed.with_name(COPIED))


def make_sure(ready, only):
    """Every file the tests of `only` depend on read, whatever its size and time say; the copy brought again when one was not what it seemed."""
    def names():
        found = set()
        for prefix, copy, _ in origins_of(ready.tree, ready.tree, ready.tree):
            for listed in copy.glob("*/" + COPIED):
                label = prefix + listed.parent.name
                if label in only or any(o.startswith(label + "/") for o in only):
                    inputs = SuiteInputs(ready, listed.parent)
                    for name in inputs.listed:
                        if label in only or "%s/%s" % (label, name) in only:
                            found |= inputs.in_copy(name)
        return found
    while ready.sure(names()):
        bring_tree(ready)


def platforms_of_source(ready, mod, target):
    """platforms_of, from the mod's luma.json in the sources: a build writes the platforms it made into the copy's."""
    return platforms_of(pathlib.Path(ready.sources.files[mod + "/luma.json"]).parent, target)


def prepare(args, lumalink, work, ll_tree):
    """The tests' copy in <work>/tree, every mod the run needs built in it; {mod folder: why its build failed}."""
    began = time.monotonic()
    ready = bring_copy(args, lumalink, work, ll_tree)
    tree = ready.tree
    logs = work / "build-logs"
    if logs.exists():
        shutil.rmtree(logs)
    logs.mkdir(parents=True)
    sdk, names = TREE / "native" / "include", names_folder(args)
    mods = sorted(tree / m for m in ready.sources.mods)
    if getattr(args, "changed", None):
        choose_changed(args, ready, ll_tree)
    if args.only:
        make_sure(ready, set(args.only))
        mods = sorted(tree / m for m in ready.sources.mods)
        wanted = selected_mods(tree, args.only, mods)
        mods = [m for m in mods if m in wanted]
    failed = {}
    place = {m: m.relative_to(tree).as_posix() for m in mods}
    # In waves: a mod is built once every mod beside it that it needs is (its interface, code/<id>.lumi, is read
    # by the build). A mod needing one that failed fails without a build.
    beside = {(m.parent, manifest_id(m)): m for m in mods}
    needs = {m: [beside[(m.parent, n)] for n in needed_ids(m) if (m.parent, n) in beside] for m in mods}
    left = [m for m in mods if not ready.take(place[m])]
    brought = time.monotonic() - began
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        while left:
            for m in left:
                gone = [n for n in needs[m] if n in failed]
                if gone:
                    failed[m] = "needs %s, whose build failed" % gone[0].name
            left = [m for m in left if m not in failed]
            wave = [m for m in left if not any(n in left for n in needs[m])]
            if not wave:
                # Needs in a circle (a loader test of exactly that): built as they are, each without the others.
                wave = left
            for mod, why in pool.map(lambda m: build_one(lumalink, m, names, sdk, logs, getattr(args, "target", HOST_PLATFORM)), wave):
                if why is not None:
                    failed[mod] = why
                else:
                    ready.done(place[mod])
            left = [m for m in left if m not in wave]
    ready.finish()
    n = ready.counts
    print("mod_tests: %d mods ready, %d failed (logs in %s)" % (len(mods) - len(failed), len(failed), logs), flush=True)
    print("mod_tests: prepared in %.2f s (the copy %.2f s): %d mods built, %d still there, %d from the store; %d files written, %d removed, "
          "%d read for their hash" % (time.monotonic() - began, brought, n["built"], n["kept"], n["reused"], n["written"], n["removed"],
                                      len(ready.hashes.read)), flush=True)
    return tree, failed


def origins_of(tree, run_root, ll_tree):
    """(label prefix, the copy's suites, the runs' folder) of every origin of the copy."""
    out = [("", tree / "tests" / "mods", run_root)]
    if ll_tree is not None:
        out.append(("lumalink/", tree / "lumalink" / "tests" / "game", run_root / "lumalink"))
    return out + example_origins(tree, run_root)


def unknown_names(only, origins):
    """The names of --only that are neither a suite nor a test of one: a run that dropped one would pass without it."""
    known = set()
    for prefix, copy, _ in origins:
        for suite_json in copy.glob("*/suite.json"):
            label = prefix + suite_json.parent.name
            listed = suite_json.parent / COPIED
            known.add(label)
            known.update("%s/%s" % (label, n) for n in json.loads((listed if listed.exists() else suite_json).read_text(encoding="utf-8"))["tests"])
    return [name for name in only if name not in known]


def selected_mods(tree, only, mods):
    """The mods the selected tests start (with the tests they continue from) and every mod beside them they need,
    directly or through others: what a run of some tests builds."""
    near, beside = {}, {}
    for m in mods:
        near.setdefault(m.parent, []).append(m)

    def found(parent, wanted_id):
        if parent not in beside:
            beside[parent] = {manifest_id(m): m for m in near.get(parent, ())}
        return beside[parent].get(wanted_id)
    todo = []
    examples = [(prefix, copy) for prefix, copy, _ in example_origins(tree, tree)]
    for prefix, copy in [("", tree / "tests" / "mods"), ("lumalink/", tree / "lumalink" / "tests" / "game")] + examples:
        for suite_json in sorted(copy.glob("*/suite.json")):
            label = prefix + suite_json.parent.name
            listed = json.loads((suite_json.parent / COPIED).read_text(encoding="utf-8"))["tests"]
            names = [n for n in listed if label in only or "%s/%s" % (label, n) in only]
            if not names:
                continue
            tests = {n: json.loads((suite_json.parent / n / "test.json").read_text(encoding="utf-8")) for n in listed
                     if (suite_json.parent / n / "test.json").is_file()}
            seen = set()
            while names:
                name = names.pop()
                folder = suite_json.parent / name
                if name in seen or not (folder / "test.json").is_file():
                    continue
                seen.add(name)
                test = json.loads((folder / "test.json").read_text(encoding="utf-8"))
                todo += test_mods(folder, test)
                if name in tests and follows(tests, name) is not None:
                    names.append(follows(tests, name))
    wanted = set()
    while todo:
        mod = todo.pop()
        if mod in wanted or not (mod / "luma.json").is_file():
            continue
        wanted.add(mod)
        todo += [m for m in (found(mod.parent, n) for n in needed_ids(mod)) if m is not None]
    return wanted


def test_mods(folder: pathlib.Path, test: dict):
    out = []
    for m in test.get("mods", []):
        path = m.get("path") if isinstance(m, dict) else m
        if isinstance(path, str):
            out.append((folder / path).resolve())
    return out


# A device's runs in a row that never drew a frame (verdict timeout, frames -1) before its run stops: past them the device
# no longer starts the game (12-07: a system question left over the game screen by a test that opened the microphone,
# then 96 tests of 3 minutes each, 5 hours with the gate's lock held), and every later test would wait out its limit too.
DARK_RUNS = 3


def dark_run(result):
    """A device's run that never drew a frame: the game screen never came up."""
    return result is not None and result.get("verdict") == "timeout" and result.get("frames") == -1


def run_unit(args, unit, work):
    """One runner on some tests of one suite (luma_test.py run <the copy's suite.json> --test ...), with its own lock
    and log: the runner's exit code and log. Units run side by side; each test has its own run folder. On a device,
    once DARK_RUNS runs in a row drew no frame, the rest are not started: their log says why (judge's no-result rows)."""
    log = work / "logs" / ("%s%s-%s-%d%s.log" % (unit["origin"], unit["suite"].name, args.renderer, unit["index"], unit["tag"]))
    lock = work / "locks" / log.with_suffix(".lock").name
    log.parent.mkdir(parents=True, exist_ok=True)
    lock.parent.mkdir(parents=True, exist_ok=True)
    device = getattr(args, "device", None)
    if device and getattr(args, "dark_stop", ""):
        log.write_text("mod_tests: not started: %s\n" % args.dark_stop, encoding="utf-8")
        return 2, log
    cmd = [sys.executable, str(RUNNER), "run", str(unit["suite"] / "suite.json"), "--bin", args.bin,
           "--work", str(unit["run_root"]), "--renderer", args.renderer, "--who", "mod_tests", "--commit", args.commit,
           "--lock", str(lock)]
    # The name this file's rows give a test is the origin's prefix, the suite and the test. A second play goes by another check's name: it
    # comes first, and has the test's whole limit, not one from its usual time.
    env = dict(os.environ, LUMA_TEST_ORIGIN=unit.get("prefix", ""))
    if unit["tag"] == "-again":
        env["LUMA_TEST_CHECK"] = env.get("LUMA_TEST_CHECK", "") + " again"
    for name in unit["tests"]:
        cmd += ["--test", name]
    if getattr(args, "device", None):
        cmd += ["--device", args.device] + (["--device-lock", args.device_lock] if args.device_lock else [])
        if getattr(args, "warm", False):
            cmd += ["--warm", str(work / ("warm-" + args.device))]
    elif args.pak:
        cmd += ["--pak", args.pak]
    while args.wait_while and pathlib.Path(args.wait_while).exists():
        time.sleep(30)
    with open(log, "w", encoding="utf-8") as out:
        r = subprocess.run(cmd, stdout=out, stderr=subprocess.STDOUT, env=env)
    if device:  # one unit at a time on a device (--parallel 1): the count is the device's runs in their order
        for name in unit["tests"]:
            result, _ = read_result(unit["run_root"], unit["suite"], name, args.renderer)
            args.dark_count = getattr(args, "dark_count", 0) + 1 if dark_run(result) else 0
            if args.dark_count >= DARK_RUNS and not getattr(args, "dark_stop", ""):
                args.dark_stop = ("%d runs in a row on %s drew no frame (the last %s/%s): the device no longer starts the game"
                                  % (DARK_RUNS, device, unit["suite"].name, name))
                print("mod_tests: %s; the rest are not started" % args.dark_stop, flush=True)
    return r.returncode, log


def failed_of(args, unit, log):
    """[(label/test, "verdict: reason", verdict)] of the unit's tests that failed: the game's or the change's fault, not the tool's or the
    machine's."""
    import luma_test
    rows = judge(args, unit.get("judged", []), unit["run_root"], {unit["suite"]: log})
    return [("%s/%s" % (label, name), "%s: %s" % (verdict, reason), verdict) for label, name, verdict, reason in rows
            if luma_test.kind_of(verdict) == "fail" or verdict in TIMED]


def play_unit(args, unit, work):
    """One unit, and with --play-again a unit with a failed test a second time at once (its first folders kept in runs-first/): a test
    that then passes is a flake, said in a line of its own; one that fails again is told to the gate, which knows how main does and may
    end the run. A verdict a busy machine can cause (TIMED) is played again and never told."""
    code, log = run_unit(args, unit, work)
    if not getattr(args, "play_again", False) or code == 0 or unit["tag"] or not unit.get("judged"):
        return code, log
    first = failed_of(args, unit, log)
    if not first:
        return code, log
    for name in unit["tests"]:
        kept = unit["run_root"] / "runs-first" / unit["suite"].name / name
        shutil.rmtree(kept, ignore_errors=True)
        kept.parent.mkdir(parents=True, exist_ok=True)
        try:
            shutil.move(str(unit["run_root"] / "runs" / unit["suite"].name / name), str(kept))
        except OSError as error:
            print("mod_tests: %s was not played again: its first run could not be moved: %s" % (name, error), flush=True)
            return code, log
    code, log = run_unit(args, dict(unit, tag="-again"), work)
    second = {test: (said, verdict) for test, said, verdict in failed_of(args, unit, log)}
    for test, said, _ in first:
        if test not in second:
            print("mod_tests: flake %s %s" % (test, " ".join(said.split())), flush=True)
        elif second[test][1] not in TIMED:
            tell_gate(test, second[test][0])
    return code, log


TIMED = ("timeout", "not-reached", "too-slow", "hung")      # tools/gate/starts.py's


def tell_gate(test, message):
    """Tells the gate that a test failed twice, over the line the runners ask for their places on (tools/gate/places.py). Returns once the
    gate knows whether the run goes on (it then ends this program). Nothing without a gate."""
    import luma_test
    where = os.environ.get(luma_test.PLACES)
    if not where:
        return
    try:
        link, key = luma_test.places_line(where)
        with link, link.makefile("rwb") as f:
            f.write(json.dumps({"key": key, "failed": {"check": os.environ.get("LUMA_TEST_CHECK", ""), "test": test,
                                                       "message": message[:2000]}}).encode() + b"\n")
            f.flush()
            f.readline()
    except OSError as error:
        print("mod_tests: the gate was not told of %s: %s" % (test, error), flush=True)


def known_times(args, work):
    """({label/test: its usual seconds}, {those that failed the last time}): from the gate's history (--history, under this run's check:
    tools/gate/starts.py History), else from this work folder's last run (times.json)."""
    def read(path):
        try:
            data = json.loads(pathlib.Path(path).read_text(encoding="utf-8"))
            return data if isinstance(data, dict) else {}
        except (OSError, ValueError):
            return {}
    times = {t: s for t, s in read(work / "times.json").items() if isinstance(s, (int, float))}
    rows = read(args.history).get(os.environ.get("LUMA_TEST_CHECK", ""), {}) if getattr(args, "history", None) else {}
    rows = {t: row for t, row in rows.items() if isinstance(row, dict)} if isinstance(rows, dict) else {}
    times.update({t: sorted(row["seconds"])[len(row["seconds"]) // 2] for t, row in rows.items() if row.get("seconds")})
    return times, {t for t, row in rows.items() if row.get("failed") is True}


def run_units(args, units, work):
    """Every unit, `args.parallel` at a time: those with a test that failed the last time first, then the longest (known_times; a test
    never timed counts 10 s). Returns {id(unit): log}."""
    if not units:
        return {}
    times, failed = known_times(args, work)

    def order(unit):
        tests = ["%s%s/%s" % (unit.get("prefix", ""), unit["suite"].name, t) for t in unit["tests"]]
        return (0 if any(t in failed for t in tests) else 1, -sum(times.get(t, 10.0) for t in tests))
    logs = {}
    with concurrent.futures.ThreadPoolExecutor(max(1, args.parallel)) as pool:
        running = {pool.submit(play_unit, args, u, work): u for u in sorted(units, key=order)}
        for done in concurrent.futures.as_completed(running):
            running[done]["code"], logs[id(running[done])] = done.result()
    for unit in units:
        if unit["tag"]:
            continue
        for name in unit["tests"]:
            result, _ = read_result(unit["run_root"], unit["suite"], name, args.renderer)
            if result is not None and isinstance(result.get("seconds"), (int, float)):
                test = "%s%s/%s" % (unit.get("prefix", ""), unit["suite"].name, name)
                times[test] = result["seconds"]
                print("mod_tests: seconds %s %.1f" % (test, result["seconds"]), flush=True)
    (work / "times.json").write_text(json.dumps(times, indent=1, sort_keys=True), encoding="utf-8")
    return logs


def read_result(run_root, suite, name, renderer):
    """A test's result.json and its folder, or (None, None). The runner files a run under the test's own "name" (an
    example's test may name itself apart from its folder: docs/modding/get-started/quickstart.md's jump-counter in
    tests/jump); the folder's name is tried first."""
    names = [name]
    try:
        declared = json.loads((suite / name / "test.json").read_text(encoding="utf-8")).get("name")
    except (OSError, ValueError):
        declared = None
    if isinstance(declared, str) and declared and declared != name:
        names.append(declared)
    for run in names:
        for leaf in (renderer, "-"):
            path = run_root / "runs" / suite.name / run / leaf / "result.json"
            if path.exists():
                return json.loads(path.read_text(encoding="utf-8")), path.parent
    return None, None


def facts_lines(folder, ignored=()):
    """The run's facts, line for line, without the keys `ignored` names (measured times, which no two runs share)."""
    path = folder / "facts.jsonl"
    if not path.exists():
        return None
    return [line for line in path.read_text(encoding="utf-8").splitlines() if json.loads(line).get("key") not in ignored]


def follows(tests, folder):
    """The folder of the test `folder`'s test continues from, or None. continue_from names a test by the name its test.json
    gives (luma_test.py keeps a passed test's folder under that name); a suite lists folders, and an example's folder is not
    its test's name (tests/run holds ghost-run), so the name is looked up among the suite's tests, a folder name being
    taken as it is when no test gives that name."""
    before = tests[folder].get("continue_from")
    if not isinstance(before, str):
        return None
    for other, test in tests.items():
        if test.get("name", other) == before:
            return other
    return before


def chains(names, tests):
    """The suite's tests (in its order) as the units that each run in one runner: a test continuing from another
    (continue_from) runs after it in the same runner, which keeps a passed test's folder for the next; every other
    test is a unit of its own."""
    group = {name: name for name in names}

    def root(name):
        while group[name] != name:
            name = group[name]
        return name

    for name in names:
        before = follows(tests, name)
        if before in group:
            group[root(name)] = root(before)
    units = {}
    for name in names:
        units.setdefault(root(name), []).append(name)
    return list(units.values())


def pc_start_only(test: dict):
    """Why a test is not for an Android device ("" when it is): it proves a start only a computer's game makes (a mod installed
    by the import start argument, game files hidden from the start, a safe start asked by argument: the Android app imports
    with its own screen, its game files are its own and its game screen takes no start arguments, so luma_test_android.py
    run_on_device refuses all three), or its "systems" leave Android out. The computers' runs of the same test prove it."""
    for m in test.get("mods", []):
        if isinstance(m, dict) and m.get("install") == "import":
            return "a mod installed by the import start argument"
    if test.get("hide_game_files"):
        return "game files hidden from the start"
    if test.get("safe_start") == "asked":
        return "a safe start asked by argument"
    if isinstance(test.get("systems"), list) and "android" not in test["systems"]:
        return "it runs on %s" % ", ".join(test["systems"])
    return ""


def device_disc(serial):
    """The disc of the game the test app on the device `serial` carries (its game.pak's header, luma_test_android.py
    prepare installs it), or None when it has none or does not answer."""
    import luma_test
    import luma_test_android
    return luma_test.pak_disc_of(luma_test_android.Device(serial).pak_header())


def device_left_out(tests: dict, name: str, disc=None):
    """Why the suite's test `name` is not run on an Android device ("" when it is): its own pc_start_only, or a disc it
    needs that is not `disc`, the device's game (the test app carries one game: the computers prove a test of another disc
    with that disc's pak; 12-08: safestart/6606 and 6607 came back not-run, env, on the tablet, so the check was never
    judged), else either of a test it continues from (continue_from, followed back): a test that starts where a test left
    out here ended has nothing to start from (12-08: consent/6401c-import-loads failed its setup on the tablet after
    6401-import was left out)."""
    seen = set()
    while isinstance(name, str) and name in tests and name not in seen:
        seen.add(name)
        why = pc_start_only(tests[name])
        needs = tests[name].get("disc")
        if not why and disc and isinstance(needs, str) and needs != disc:
            why = "needs disc %s: the device's game is %s" % (needs, disc)
        if why:
            return why if not seen - {name} else "it continues from %s, left out: %s" % (name, why)
        name = follows(tests, name)
    return ""


def sanitizer_finds(test: dict, bin_folder):
    """Why a test is left out of a sanitizer build's run ("" when it is not): a sanitizer the bin folder's sanitize.txt names
    (build_windows.ps1 -Sanitize) is one of the test's "sanitizers_find", which stop its planted fault first, as they should,
    so the path the test proves is never reached there. The plain build's runs prove it."""
    named = test.get("sanitizers_find") or []
    marker = pathlib.Path(bin_folder) / "sanitize.txt" if bin_folder else None
    if not named or marker is None or not marker.is_file():
        return ""
    built = {s.strip() for s in marker.read_text(encoding="utf-8").split(",") if s.strip()}
    found = sorted(built & set(named))
    return "the sanitizer build's %s stops its planted fault first" % ", ".join(found) if found else ""


def emptied(folder, names):
    """Removes the run folders `names` of `folder`; returns what of them is still there (a file another program holds open)."""
    left = []
    for name in sorted(n for n in names if isinstance(n, str) and n):
        path = folder / name
        for wait in (0.2, 0.5, 1.0, None):
            shutil.rmtree(path, ignore_errors=True)
            if not path.exists() or wait is None:
                break
            time.sleep(wait)
        if path.exists():
            left.append(next((p for p in path.rglob("*") if p.is_file()), path))
    return left


def died_after(args, units):
    """{(suite, test): why} for the tests of a runner whose exit code does not agree with the results it left: 0 is every test passed and
    1 is one that did not (luma_test.py). With every result a pass and another code the runner ended badly after writing them, so what it
    does after a result (the next test, its locks, the device) is not known to have been done."""
    found = {}
    for unit in units:
        code = unit.get("code")
        results = [read_result(unit["run_root"], unit["suite"], name, args.renderer)[0] for name in unit["tests"]]
        if code is None or None in results:
            continue        # not started by run_units, or judged as no-result already
        if (code == 0) != all(result.get("verdict") == "pass" for result in results):
            for name in unit["tests"]:
                found.setdefault((unit["suite"], name), "the runner ended with %d, which does not agree with its results (%s)" % (
                    code, ", ".join(str(result.get("verdict")) for result in results)))
    return found


def plan_origin(args, prefix, copy, run_root, build_failed):
    """What one origin's suites run: (rows already known, units, the tests to judge). A test the selection takes
    brings the tests it continues from. Each test's run folder is emptied first."""
    rows, units, judged = [], [], []
    disc = device_disc(args.device) if getattr(args, "device", None) else None
    for suite_json in sorted(copy.glob("*/suite.json")):
        suite = suite_json.parent
        label = prefix + suite.name
        listed = json.loads((suite / COPIED).read_text(encoding="utf-8"))["tests"]
        tests = {name: json.loads((suite / name / "test.json").read_text(encoding="utf-8")) for name in listed}
        chosen = [name for name in listed if not args.only or label in args.only or "%s/%s" % (label, name) in args.only]
        wanted = set()
        for name in chosen:
            while isinstance(name, str) and name in tests and name not in wanted:
                wanted.add(name)
                name = follows(tests, name)
        to_run, once, twice = [], {}, []
        for name in listed:
            if name not in wanted:
                continue
            folder = suite / name
            test = tests[name]
            asked = "%s/%s" % (label, name) in getattr(args, "by_name", ())
            if test.get("renderers") and args.renderer not in test["renderers"]:
                if asked:
                    rows.append((label, name, "not-run", "asked for by name, but it runs on %s, not %s" % (", ".join(test["renderers"]), args.renderer)))
                continue
            if sanitizer_finds(test, getattr(args, "bin", None)):
                print("mod_tests: %s/%s left out of this build: %s" % (label, name, sanitizer_finds(test, args.bin)), flush=True)
                if asked:
                    rows.append((label, name, "not-run", "asked for by name, but left out of this build: %s" % sanitizer_finds(test, args.bin)))
                continue
            if getattr(args, "device", None) and device_left_out(tests, name, disc):
                print("mod_tests: %s/%s left out on a device: %s" % (label, name, device_left_out(tests, name, disc)), flush=True)
                if asked:
                    rows.append((label, name, "not-run", "asked for by name, but left out on a device: %s" % device_left_out(tests, name, disc)))
                continue
            broken = [m for m in test_mods(folder, test) if m in build_failed]
            if broken:
                rows.append((label, name, "build-failed", "%s: %s" % (broken[0].name, build_failed[broken[0]])))
                continue
            expected = json.loads((folder / "expected.json").read_text(encoding="utf-8")) if (folder / "expected.json").exists() else None
            to_run.append(name)
            once[name] = expected
            if expected and expected.get("twice_same_facts"):
                twice.append(name)
        if not to_run:
            continue
        second = run_root / "second"
        for index, chain in enumerate(chains(to_run, tests)):
            kept = [left for name in chain for root in ((run_root, second) if any(n in twice for n in chain) else (run_root,))
                    for left in emptied(root / "runs" / suite.name, {name, tests[name].get("name", name)})]
            if kept:
                # An earlier run's result would be read as this run's.
                rows += [(label, name, "not-run", "an earlier run's folder could not be removed: %s" % kept[0]) for name in chain]
                to_run = [name for name in to_run if name not in chain]
                continue
            # What is judged of it after its first play (--play-again); a test played twice side by side is judged once both have ended.
            own = [(label, suite, name, once[name], False) for name in chain if name not in twice]
            units.append({"origin": prefix.replace("/", "-"), "prefix": prefix, "suite": suite, "tests": chain, "run_root": run_root,
                          "index": index, "tag": "", "judged": own if not any(name in twice for name in chain) else []})
            if any(name in twice for name in chain):
                units.append({"origin": prefix.replace("/", "-"), "prefix": prefix, "suite": suite, "tests": chain, "run_root": second,
                              "index": index, "tag": "-second"})
        judged += [(label, suite, name, once[name], name in twice) for name in to_run]
    return rows, units, judged


def judge(args, judged, run_root, logs_by_suite, died=None):
    """The rows of the tests run: the runner's verdict, or for a harness test its expected.json's (harness_self). A test in `died`
    (died_after) is never a pass."""
    rows = []
    second = run_root / "second"
    for label, suite, name, expected, twice in judged:
        result, folder = read_result(run_root, suite, name, args.renderer)
        if result is None:
            why = ("not started: %s" % args.dark_stop) if getattr(args, "dark_stop", "") else (
                "the runner left no result.json (log: %s)" % logs_by_suite.get(suite, "?"))
            rows.append((label, name, "no-result", why))
            continue
        ended = (died or {}).get((suite, name))
        if ended and (expected is not None or result["verdict"] == "pass"):
            rows.append((label, name, "no-result", ended))
            continue
        if expected is None:
            rows.append((label, name, result["verdict"], result.get("reason", "")))
            continue
        problems = harness_self.judge(expected, result, folder, suite / name)
        if twice:
            twin = expected["twice_same_facts"]
            ignored = set(twin.get("except", [])) if isinstance(twin, dict) else set()
            again, folder2 = read_result(second, suite, name, args.renderer)
            if again is not None:
                problems += ["the second run: %s" % p for p in harness_self.judge(expected, again, folder2, suite / name)]
            if again is None or facts_lines(folder2) is None:
                problems.append("the second run left no facts")
            elif facts_lines(folder, ignored) != facts_lines(folder2, ignored):
                first, other = facts_lines(folder, ignored), facts_lines(folder2, ignored)
                at = next((i for i, (a, b) in enumerate(zip(first, other)) if a != b), min(len(first), len(other)))
                problems.append("the two runs' facts differ at line %d: %r / %r" % (at + 1, first[at:at + 1], other[at:at + 1]))
        if problems:
            rows.append((label, name, "fail", "the runner answered %s (%s); %s" %
                         (result["verdict"], result.get("reason", ""), "; ".join(problems))))
        else:
            rows.append((label, name, "pass", "the runner answered %s, as expected.json says" % result["verdict"]))
    return rows


def run_origin(args, prefix, copy, run_root, work, build_failed):
    """The rows of every suite under `copy` (the copy of this tree's tests/mods, or of LumaLink's tests/game): each
    suite's tests as the copy lists them (COPIED: its suite.json as copied), run on args.renderer, judged. The
    checkouts are not read again: a test added there while a run goes on is in the next run's copy. main() plans
    every origin first and runs all their units in one pool; this is the same for one origin."""
    rows, units, judged = plan_origin(args, prefix, copy, run_root, build_failed)
    logs = run_units(args, units, work)
    by_suite = {u["suite"]: logs.get(id(u)) for u in units}
    return rows + judge(args, judged, run_root, by_suite, died_after(args, units))


QUICK = TESTS / "quick.json"
# The label prefixes of the origins other than this tree's tests/mods.
ORIGINS = ("lumalink/",)


def quick_set(copies):
    """--set quick: tests/mods/quick.json's tests, which take one or more of every suite of the copies given
    ((label prefix, the copy's suites) pairs). Returns (selection, problems): a suite with none, or a name that is not
    a test, is a problem, so the set cannot fall behind the suites."""
    listed = json.loads(QUICK.read_text(encoding="utf-8"))["tests"]
    problems = []
    known = {}
    for prefix, copy in copies:
        for suite_json in sorted(copy.glob("*/suite.json")):
            known[prefix + suite_json.parent.name] = json.loads(suite_json.read_text(encoding="utf-8"))["tests"]
    given = {prefix for prefix, _ in copies}
    for entry in listed:
        label, _, name = entry.rpartition("/")
        if any(entry.startswith(prefix) and prefix not in given for prefix in ORIGINS):
            continue  # LumaLink's suites, judged when its tests/game is given
        if label not in known:
            problems.append("%s: no such suite" % entry)
        elif label in known and name not in known[label]:
            problems.append("%s: no such test in %s" % (entry, label))
    for label in sorted(known):
        if not any(entry.rpartition("/")[0] == label for entry in listed):
            problems.append("%s: no test of it in the quick set" % label)
    return listed, problems


LUMALINK_PIN = TREE / "tools" / "lumacore" / "lumalink.commit"


def built_in(program):
    """The LumaLink checkout a program was built in (<checkout>/target/<profile>/lumalink), whose tests/game it is
    tested with when LUMALINK_TREE is not given; None for a program built elsewhere."""
    for up in program.parents[:4]:
        if (up / "Cargo.toml").is_file() and (up / "tests" / "game").is_dir() and program.is_relative_to(up / "target"):
            return up
    return None


# The tree's paths the pinned LumaLink builds from (its nebula/): the CMake root (lumalink-core's build script reads
# the release from its project line), the SDK's luma.h (lumalink-core's own-target test reads LUMA_API from it),
# Nebula's workspace files, the two crates, the text table luma-validate's build script reads, and what nebula-import
# compiles in (include!, include_bytes and include_str: the placeholder, the shader headers and program table, the
# surface, sky and display sources it checks its tables against, the store version and its minor). A build that reads any other tree path fails (check_nebula_inputs; a file missing
# from the copy fails the compile, which names it).
NEBULA_INPUTS = ("CMakeLists.txt", "Cargo.toml", "Cargo.lock", "crates/nebula-import", "crates/luma-validate",
                 "localization/NebulaText.tsv", "native/include/luma.h",
                 "data/placeholder", "runtime/include/galaxy/store_version.inc",
                 "runtime/include/galaxy/store_minor.inc", "runtime/src/render/materials",
                 "runtime/src/render/programs/table.tsv", "runtime/src/render/pbr", "runtime/include/galaxy/render/pbr",
                 "runtime/shaders/pbr", "runtime/shaders/rt/shade_dfg.hlsli")


def sync_by_content(tree, folder, paths=NEBULA_INPUTS):
    """Makes `folder` hold `paths` of `tree` (files or folders, recursively), writing a file only when its bytes differ
    and removing what the tree no longer has, so a file's time changes only with its content (cargo's freshness).
    Returns the number of files written or removed."""
    import shutil
    changed = 0
    wanted = set()
    for rel in paths:
        source = tree / rel
        items = [source] if source.is_file() else sorted(f for f in source.rglob("*") if f.is_file()) if source.is_dir() else []
        for f in items:
            if "target" in f.relative_to(tree).parts:
                continue
            r = f.relative_to(tree)
            wanted.add(r)
            dest = folder / r
            data = f.read_bytes()
            if dest.is_file() and dest.read_bytes() == data:
                continue
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
            changed += 1
    if folder.is_dir():
        for f in sorted(folder.rglob("*")):
            r = f.relative_to(folder)
            if f.is_file() and r not in wanted and "target" not in r.parts:
                f.unlink()
                changed += 1
    for d in sorted((d for d in folder.rglob("*") if d.is_dir()), reverse=True) if folder.is_dir() else []:
        if "target" not in d.relative_to(folder).parts and not any(d.iterdir()):
            shutil.rmtree(d, ignore_errors=True)
    return changed


def check_nebula_inputs(cache, paths=NEBULA_INPUTS):
    """The tree paths the last build read (dep-info and build scripts' rerun-if-changed), each inside `paths`: None, or
    the first one outside them (the copy would then go stale where the tree changes)."""
    import os.path
    import re
    target = cache / "target" / "release"
    nebula = os.path.normcase(os.path.abspath(cache / "nebula"))
    read = set()
    for f in list(target.glob("deps/*.d")) + list(target.glob("build/*/output")):
        text = f.read_text(encoding="utf-8", errors="replace")
        if f.suffix == ".d":
            for line in text.splitlines():
                head, _, rest = line.partition(": ")
                read.update(re.split(r"(?<!\\) ", rest.strip()) if rest else [])
        else:
            read.update(l.split("=", 1)[1] for l in text.splitlines() if l.startswith("cargo:rerun-if-changed="))
    allowed = [os.path.normcase(os.path.abspath(cache / "nebula" / r)) for r in paths]
    for r in sorted(read):
        if not r:
            continue
        a = os.path.normcase(os.path.abspath(r if os.path.isabs(r) else cache / r))
        if a.startswith(nebula + os.sep) and not any(a == x or a.startswith(x + os.sep) for x in allowed):
            return a
    return None


LUMALINK_STAMP = "mod-tests-stamp.json"


def lumalink_state(cache, pin):
    """What LumaLink's build depends on, told by each file's size and time: its checkout, this tree's files it builds from, the program made,
    and the Rust that made it. None when a file was written within the last seconds (it could be written again unseen)."""
    home = pathlib.Path.home()
    cargo, rustup = pathlib.Path(os.environ.get("CARGO_HOME") or home / ".cargo"), pathlib.Path(os.environ.get("RUSTUP_HOME") or home / ".rustup")
    files = [shutil.which("cargo") or "no cargo", cargo / "config", cargo / "config.toml", rustup / "settings.toml",
             cache / "target" / "release" / ("lumalink.exe" if os.name == "nt" else "lumalink"), pathlib.Path(__file__).resolve(),
             *sorted(rustup.glob("toolchains/*/lib/rustlib/multirust-channel-manifest.toml"))]
    for entry in sorted(os.scandir(cache), key=lambda e: e.name) if cache.is_dir() else []:
        if entry.name not in (".git", "target", LUMALINK_STAMP):
            files += [p for rel, p in sorted(mod_prepare.listing(entry.path).items()) if "target" not in rel.split("/")]
    for rel in NEBULA_INPUTS:
        files += [p for name, p in sorted(mod_prepare.listing(TREE / rel).items()) if "target" not in name.split("/")] if (TREE / rel).exists() else [rel]
    parts, newest = [pin, os.environ.get("PATH", "")], 0
    parts += ["%s=%s" % (k, v) for k, v in sorted(cargo_environment().items()) if k.upper().startswith(("CARGO", "RUST", "CC", "CXX", "CFLAGS", "CL", "LIB"))]
    for path in files:
        try:
            seen = os.stat(path)
        except OSError:
            parts.append("%s: none" % path)
            continue
        newest = max(newest, seen.st_mtime_ns)
        parts.append("%s %d %d" % (path, seen.st_size, seen.st_mtime_ns))
    return mod_prepare.digest_of(*parts) if time.time_ns() - newest > mod_prepare.RACY_NS else None


def lumalink_timed_tests(checkout):
    """The names of LumaLink's own tests that hold a wall-clock time to a limit (`took` from an `Instant`): beside ninety others on every
    core one in ten runs failed with nothing wrong (8.5 times the time for four times the work; alone 3.8 to 4.3; 12-18)."""
    names = set()
    for source in sorted((checkout / "crates").glob("**/*.rs")):
        if "target" in source.parts:
            continue
        for part in re.split(r"(?m)^\s*#\[test\]\s*$", source.read_text(encoding="utf-8"))[1:]:
            name = re.match(r"(?:\s*#\[[^\n]*\n)*\s*(?:pub )?fn (\w+)", part)
            if name and re.search(r"assert!\((?:took|t)(?:\[\d\])? < ", part):
                names.add(name[1])
    return sorted(names)


def lumalink_test_commands(checkout, *cargo):
    """LumaLink's whole test run as two commands: every test but the timed ones, side by side; then the timed ones, one at a time. libtest's
    --skip and its filters match alike (a part of the name), so what the first leaves out is what the second runs."""
    timed = lumalink_timed_tests(checkout)
    if not timed:
        raise SystemExit("mod_tests: no timed test found in %s: its tests are written another way now" % checkout)
    base = ["cargo", "test", "--release", "--locked", "--no-fail-fast", *cargo, "--workspace", "--", "--include-ignored", "--skip", "vscode"]
    return [base + [a for name in timed for a in ("--skip", name)], base + ["--test-threads=1", *timed]]


def pinned_lumalink(cache, trust=False):
    """The lumalink program built from the pinned LumaLink commit in `cache` (fetched there when it is not), and the
    checkout: (program, checkout). The checkout is reset to the pin each time; its target/ stays for the next build. With `trust`, a
    checkout whose files, sources and tools have the sizes and times of the last good build is taken as it is (1 s of git and cargo)."""
    pin = LUMALINK_PIN.read_text(encoding="utf-8").strip()
    if len(pin) != 40 or any(c not in "0123456789abcdef" for c in pin):
        raise SystemExit("%s holds no full commit: %r" % (LUMALINK_PIN, pin))
    exe = cache / "target" / "release" / ("lumalink.exe" if os.name == "nt" else "lumalink")
    stamp = cache / "target" / LUMALINK_STAMP
    if trust and exe.is_file():
        state = lumalink_state(cache, pin)
        if state is not None and mod_prepare.read_json(stamp, dict).get("state") == state:
            return exe, cache
    stamp.unlink(missing_ok=True)       # before the first change: a build that does not end leaves none
    repo = os.environ.get("LUMALINK_REPO", "https://github.com/keepvaibin/lumalink.git")

    def git(*a, check=True):
        r = subprocess.run(["git", "-C", str(cache), *a], capture_output=True, text=True)
        if check and r.returncode != 0:
            raise SystemExit("git %s in %s: %s" % (" ".join(a), cache, (r.stderr or r.stdout).strip()[-400:]))
        return r

    if not (cache / ".git").is_dir():
        cache.mkdir(parents=True, exist_ok=True)
        git("init", "-q")
        git("remote", "add", "origin", repo)
    if git("cat-file", "-e", pin + "^{commit}", check=False).returncode != 0:
        print("mod_tests: fetching LumaLink %s from %s" % (pin[:9], repo), flush=True)
        git("fetch", "-q", "--depth", "1", "origin", pin)
    # nebula/: LumaLink builds Nebula's validator and cooker from it (its README, "Building"); here it holds this
    # tree's copy of the paths it builds from (NEBULA_INPUTS), written only where the bytes differ, so the pinned
    # LumaLink checks mods as the tree under test does and cargo, which goes by file times, rebuilds only when they
    # change (a link to the tree rebuilt all five crates at each gate: git rewrites the text table's time; N-1070).
    # The clean keeps nebula/ and target/.
    link = cache / "nebula"
    if link.is_symlink() or (hasattr(link, "is_junction") and link.is_junction()):
        os.rmdir(link) if os.name == "nt" else link.unlink()
    git("checkout", "-q", "--force", "--detach", pin)
    git("clean", "-q", "-d", "-f", "-x", "-e", "target/", "-e", "nebula/")
    written = sync_by_content(TREE, link)
    print("mod_tests: nebula/ of the pinned LumaLink: %d files written or removed" % written, flush=True)
    # The whole workspace with its tests, as the gate's lumalink check (cargo test --workspace) builds it: one feature
    # set, so neither build undoes the other's (-p lumalink alone resolved other features, and each of the two
    # rebuilt nebula-import, lumalink-core and lumalink at every gate; N-1070).
    print("mod_tests: building LumaLink %s (cargo build --release --workspace --all-targets)" % pin[:9], flush=True)
    r = subprocess.run(["cargo", "build", "--release", "--locked", "--workspace", "--all-targets"], cwd=str(cache),
                       env=cargo_environment(), capture_output=True, text=True)
    if r.returncode != 0 or not exe.is_file():
        text = (r.stderr or r.stdout).strip()
        missing = "couldn't read `nebula" in text
        raise SystemExit("building the pinned LumaLink failed%s: %s" % (
            " (it reads a tree path its nebula/ copy does not hold: add it to mod_tests.NEBULA_INPUTS)" if missing else "",
            text[-800:]))
    outside = check_nebula_inputs(cache)
    if outside is not None:
        raise SystemExit("the pinned LumaLink's build read %s, a tree path its nebula/ copy does not hold: add it to "
                         "mod_tests.NEBULA_INPUTS" % outside)
    state = lumalink_state(cache, pin)
    if state is not None:
        mod_prepare.write_whole(stamp, json.dumps({"state": state}))
    return exe, cache


def main():
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = argparse.ArgumentParser(description="The mod system's tests, one renderer at a time.")
    parser.add_argument("--renderer", required=True, choices=("d3d12", "vulkan", "d3d11"))
    parser.add_argument("--bin", required=True)
    parser.add_argument("--work", required=True)
    parser.add_argument("--only", action="append", default=[], help="a suite, or suite/test (repeat for several)")
    parser.add_argument("--warm", action="store_true", help="on a device: the runs start with the pipeline library an earlier one left "
                        "in --work, as a player's second start does (each test is 16 s shorter on the tablet); a test of the first start never "
                        "does. The gate's own runs are cold")
    parser.add_argument("--build-for", metavar="PLATFORM", help="with --build-only: the mods built for another computer (linux-x64), whose "
                        "own luma_test.py then plays the tests of <work>/tree: that computer needs no LumaLink")
    parser.add_argument("--lock", help="held for the whole run; refused while it exists (default: <work>/run.lock)")
    parser.add_argument("--pak", help="the game.pak (default: the bin folder's pak.path)")
    parser.add_argument("--jobs", type=int, default=max(1, (os.cpu_count() or 2) // 2), help="mods built at once")
    parser.add_argument("--parallel", type=int, default=max(1, min(4, (os.cpu_count() or 4) // 4)),
                        help="tests run at once, each game in its own folder (plan 04, section 7)")
    parser.add_argument("--set", choices=("quick",),
                        help="quick: tests/mods/quick.json, one or more tests of every suite (the quick gate's)")
    parser.add_argument("--history", help="the gate's record of each test's time and last result: those that failed go first")
    parser.add_argument("--play-again", action="store_true",
                        help="a test that fails is played again at once; one that fails twice is told to the gate (LUMA_TEST_PLACES)")
    parser.add_argument("--build-only", action="store_true", help="copy and build the test mods, run nothing")
    parser.add_argument("--changed", action="append", default=[], metavar="PATH",
                        help="a changed file of the repository (repeat): play every test that depends on one, and the quick set too when one is the mod "
                             "engine's or the runner's (ENGINE). A file that concerns no mod is passed over. An error when a file of tests/mods "
                             "reaches no test, or when nothing is left to play. With --list: say the choice and play nothing")
    parser.add_argument("--list", action="store_true",
                        help="say the tests this run would play, one JSON line each (its place in its chain, what it is played for, its mods and "
                             "the files it depends on); builds and runs nothing")
    parser.add_argument("--check-all", action="store_true",
                        help="read every file again instead of trusting its size and time (a run without --only always does)")
    parser.add_argument("--results", help="the runs' folder, new for each attempt (default: <work>/<renderer>, written over by each run)")
    parser.add_argument("--wait-while", default=os.environ.get("LUMA_TEST_WAIT_WHILE"),
                        help="a path (or LUMA_TEST_WAIT_WHILE): no suite starts while it exists (another's measuring lock)")
    parser.add_argument("--lumalink-cache", default=os.environ.get("LUMALINK_CACHE", "lumalink-pin"),
                        help="the pinned LumaLink's checkout and build when LUMALINK is not given (or LUMALINK_CACHE)")
    parser.add_argument("--commit", help="the commit the results are recorded under (default: the tree's HEAD)")
    parser.add_argument("--device", help="an Android device's adb serial: the tests run there, one at a time, with --bin "
                                         "build_apk.ps1's test-bin-<ABI> (the test app prepared on it)")
    parser.add_argument("--device-lock", help="the device's lock, taken by each runner (none: the caller holds it)")
    args = parser.parse_args()
    if args.build_for and not args.build_only:
        raise SystemExit("mod_tests: --build-for goes with --build-only: this computer cannot play %s" % args.build_for)
    if args.changed and (args.only or args.set):
        raise SystemExit("mod_tests: --changed chooses the tests itself: give no --only and no --set beside it")
    args.target = args.build_for or HOST_PLATFORM
    # A run of everything, of the quick set or for a change proves a whole tree: nothing is taken on a file's size and time.
    args.check_all = args.check_all or not args.only
    args.by_name = set(args.only)
    if args.results and pathlib.Path(args.results).exists():
        raise SystemExit("--results %s is there already: each attempt has a folder of its own" % args.results)
    if args.device:
        if args.renderer != "vulkan":
            raise SystemExit("a device runs Vulkan only: --renderer vulkan")
        args.target, args.parallel = device_platform(args.bin), 1
    lumalink = os.environ.get("LUMALINK")
    if not lumalink:
        lumalink, ll_checkout = pinned_lumalink(pathlib.Path(args.lumalink_cache).resolve(), trust=not args.check_all)
        os.environ["LUMALINK_TREE"] = str(ll_checkout)
    if not pathlib.Path(lumalink).is_file():
        raise SystemExit("LUMALINK names no file: %s" % lumalink)
    lumalink = pathlib.Path(lumalink).resolve()
    work = pathlib.Path(args.work).resolve()
    work.mkdir(parents=True, exist_ok=True)
    args.bin = str(pathlib.Path(args.bin).resolve())
    args.lock = args.lock or str(work / "run.lock")
    if not args.commit:
        r = subprocess.run(["git", "-C", str(TREE), "rev-parse", "--short=9", "HEAD"], capture_output=True, text=True)
        args.commit = r.stdout.strip() or "unknown"
    if not args.pak and (pathlib.Path(args.bin) / "pak.path").exists():
        args.pak = (pathlib.Path(args.bin) / "pak.path").read_text(encoding="utf-8").strip()
    if args.pak:
        os.environ["LUMA_PAK"] = args.pak
    os.environ["LUMALINK"] = str(lumalink)

    ll_tree = os.environ.get("LUMALINK_TREE")
    ll_tree = pathlib.Path(ll_tree).resolve() if ll_tree else built_in(lumalink)
    if ll_tree is not None and not (ll_tree / "tests" / "game").is_dir():
        raise SystemExit("LUMALINK_TREE has no tests/game: %s" % ll_tree)
    lock = pathlib.Path(args.lock)
    if lock.exists():
        raise SystemExit("run lock held: %s: %s" % (lock, lock.read_text(encoding="utf-8", errors="replace").strip()))
    lock.parent.mkdir(parents=True, exist_ok=True)
    lock.write_text("mod_tests %s %s\n" % (args.renderer, time.strftime("%Y-%m-%d %H:%M:%S")), encoding="utf-8")
    try:
        return run_all(args, lumalink, work, ll_tree)
    finally:
        lock.unlink()


def named_in(value):
    """Every text in a test.json, whatever key holds it."""
    if isinstance(value, dict):
        return [t for v in value.values() for t in named_in(v)]
    if isinstance(value, list):
        return [t for v in value for t in named_in(v)]
    return [value] if isinstance(value, str) else []


class SuiteInputs:
    """The files each test of one suite of the copy depends on."""

    def __init__(self, ready, suite):
        self.ready, self.suite, self.known = ready, suite, {}
        self.listed = {n: json.loads((suite / n / "test.json").read_text(encoding="utf-8"))
                       for n in json.loads((suite / COPIED).read_text(encoding="utf-8"))["tests"]}

    def mods(self, name):
        """The mods the test starts that are built here, by their place in the copy."""
        found = [m.relative_to(self.ready.tree).as_posix() for m in test_mods(self.suite / name, self.listed[name]) if m.is_relative_to(self.ready.tree)]
        return [m for m in found if m in self.ready.sources.of_mod]

    def of(self, name):
        """The test's files by their path in this checkout (sources_path)."""
        return {self.ready.sources_path(p) for p in self.in_copy(name)} - {""}

    def in_copy(self, name, path=()):
        """The same by their place in the copy."""
        if name in self.known:
            return self.known[name]
        ready, tree = self.ready, self.ready.tree
        here = self.suite.relative_to(tree).as_posix()
        # Its own folder, the list it is in, and every file or folder of the copy its test.json names: a mod with nothing to build
        # (textures, layouts, sounds) is no less an input than one with code.
        inputs = {here + "/suite.json"} & set(ready.sources.files)
        folder, test = self.suite / name, self.listed[name]
        for place in {folder} | {folder / text for text in named_in(test) if "\n" not in text and len(text) < 260}:
            at = os.path.normpath(place).replace("\\", "/")
            if not at.startswith(tree.as_posix() + "/tests/mods/") and "/tests/" not in place.as_posix():
                continue
            at = at[len(tree.as_posix()) + 1:]
            if at in ready.sources.files:
                inputs.add(at)
            elif at in ready.sources.folders and at.count("/") > here.count("/"):
                inputs |= {p for p in ready.sources.files if p.startswith(at + "/")}
        for mod in self.mods(name):
            inputs |= ready.inputs_of(mod)
        # It starts from what the test before it left, so that test's files are its own too.
        before = follows(self.listed, name)
        if before in self.listed and before not in path:
            inputs |= self.in_copy(before, (*path, name))
        self.known[name] = inputs
        return inputs


# What every mod stands on: the mod engine, the SDK, the runner and what it prepares the mods with. A change of one of these plays the
# quick set, one or more tests of every suite (--changed). Repository paths; * stays in a name, ** is any folders.
# harness_mod_changed_test.py refuses a file that includes a mod header and is neither here nor in its own list of mere users.
ENGINE = (
    "native/include/**", "native/host/luma_guard*", "native/host/luma_system*", "native/petari/src/Game/System/Luma*", "native/petari/include/Game/**Luma*",
    "native/petari/include/Game/System/generated/lumacore*",
    "runtime/include/galaxy/luma*", "runtime/include/galaxy/mod*", "runtime/include/galaxy/**/mod_*",
    "runtime/src/luma*", "runtime/src/mod*", "runtime/src/**/mod_*", "runtime/src/game_module.cpp", "runtime/include/galaxy/host_extension.h",
    "platform/**/luma_system*", "platform/**/mod_import*", "crates/luma-validate/**",
    "tools/lumacore/mod_tests.py", "tools/lumacore/mod_prepare.py", "tools/lumacore/luma_test.py", "tools/lumacore/luma_test_android.py",
    "tools/lumacore/gen_types.py", "tools/lumacore/instrument.py", "tools/lumacore/needs.json", "tools/lumacore/guarantees.json",
    "tools/lumacore/lumalink.commit", "tools/test_driver/extension/**", "tools/test_driver/luma_test/**", "tests/mods/quick.json",
)


def is_engine(path, patterns=ENGINE):
    return any(re.fullmatch("".join(".*" if part == "**" else "[^/]*" if part == "*" else re.escape(part) for part in re.split(r"(\*\*|\*)", pattern)), path)
               for pattern in patterns)


def by_changes(changed, tests, exists, suites):
    """What --changed plays: (the tests by their inputs, whether the quick set too, the tests' own files that reach no test).
    `tests`: {test: its files}; `exists(path)`: whether the checkout still has it; `suites`: {suite: its tests} of tests/mods."""
    reached, quick, lost = set(), False, []
    for path in changed:
        hit = {name for name, files in tests.items() if path in files}
        quick = quick or is_engine(path)
        if not hit and path.startswith("tests/mods/") and not is_engine(path):
            parts = path.split("/")
            # A file that is gone, and one of a suite itself (its list of pending tests), belong to the tests the suite still has.
            if not exists(path) or len(parts) == 4 and parts[2] in suites:
                hit = {"%s/%s" % (parts[2], n) for n in suites.get(parts[2], ())}
                quick = quick or not hit
            else:
                lost.append(path)
        reached |= hit
    return reached, quick, lost


def choose_changed(args, ready, ll_tree):
    """Sets args.only to what the changed files ask for. SystemExit when a test's own file reaches no test, or when nothing is left to play."""
    changed = sorted({os.path.relpath(p, TREE) if os.path.isabs(p) else os.path.normpath(p) for p in args.changed})
    changed = [p.replace("\\", "/") for p in changed]
    tests, suites, here = {}, {}, set()
    for prefix, copy, _ in origins_of(ready.tree, ready.tree, ll_tree):
        for listed in sorted(copy.glob("*/" + COPIED)):
            label, inputs = prefix + listed.parent.name, SuiteInputs(ready, listed.parent)
            suites[label] = list(inputs.listed)
            for name, test in inputs.listed.items():
                tests["%s/%s" % (label, name)] = inputs.of(name)
                if args.renderer in (test.get("renderers") or [args.renderer]):
                    here.add("%s/%s" % (label, name))
    reached, quick, lost = by_changes(changed, tests, lambda p: (TREE / p).exists(), suites)
    if lost:
        raise SystemExit("mod_tests: changed: no test uses %s" % ", ".join(lost))
    if not reached and not quick:
        raise SystemExit("mod_tests: changed: nothing to play: none of the %d files concerns a mod" % len(changed))
    # A test that this renderer does not play proves nothing here: the quick set then stands for it.
    played = reached & here
    chosen = set(played)
    if quick or not played:
        listed, problems = quick_set([("", TESTS)] + ([("lumalink/", ll_tree / "tests" / "game")] if ll_tree is not None else []))
        if problems:
            raise SystemExit("mod_tests: the quick set does not match the suites: %s" % "; ".join(problems))
        chosen |= {e for e in listed if ll_tree is not None or not e.startswith("lumalink/")}
    args.only = sorted(chosen)
    print("mod_tests: changed: %d tests (%d by input, %d quick)" % (len(chosen), len(played), len(chosen - played)), flush=True)


def list_tests(args, ready, origins):
    """--list: one JSON line for each test the run would play, in the order of its chain, or would leave out though it was asked for."""
    tree = ready.tree
    for prefix, copy, run_root in origins:
        rows, units, _ = plan_origin(args, prefix, copy, run_root, {})
        for label, name, verdict, why in rows:
            print(json.dumps({"id": "%s/%s" % (label, name), "verdict": verdict, "reason": why}))
        for unit in units:
            if unit["tag"]:
                continue
            label = prefix + unit["suite"].name
            inputs = SuiteInputs(ready, unit["suite"])
            for place, name in enumerate(unit["tests"]):
                test, before = inputs.listed[name], follows(inputs.listed, name)
                chosen = not args.only or label in args.only or "%s/%s" % (label, name) in args.only
                print(json.dumps({"id": "%s/%s" % (label, name), "why": "asked" if chosen else "prerequisite", "chain": place,
                                  "needs": ["%s/%s" % (label, before)] if before else [], "renderers": test.get("renderers", []),
                                  "proves": test.get("proves", []), "mods": inputs.mods(name), "inputs": sorted(inputs.of(name))}))
    ready.finish()
    return 0


def run_all(args, lumalink, work, ll_tree):
    if args.set == "quick":
        sources = [("", TESTS)] + ([("lumalink/", ll_tree / "tests" / "game")] if ll_tree is not None else [])
        selection, problems = quick_set(sources)
        if problems:
            for problem in problems:
                print("quick-set %s" % problem)
            print("mod_tests: %s: the quick set does not match the suites" % args.renderer)
            return 1
        args.only = list(args.only) + [e for e in selection if ll_tree is not None or not e.startswith("lumalink/")]
    run_root = pathlib.Path(args.results).resolve() if args.results else work / args.renderer
    if args.only:
        # Before anything is built or started. The checkouts name every suite but the examples', which the copy makes.
        sources = [("", TESTS, None)] + ([("lumalink/", ll_tree / "tests" / "game", None)] if ll_tree is not None else [])
        elsewhere = ("examples/",) + (("lumalink/",) if ll_tree is None else ())
        unknown = unknown_names([o for o in args.only if not o.startswith(elsewhere)], sources)
        if unknown:
            print("mod_tests: no such suite or test: %s" % ", ".join(unknown))
            return 1
    if args.list:
        # A folder no run has: the plan empties the folders of the tests it would play, and a list must leave every result.
        ready = bring_copy(args, lumalink, work, ll_tree)
        if args.changed:
            choose_changed(args, ready, ll_tree)
        return list_tests(args, ready, origins_of(work / "tree", work / "list-plays-nothing", ll_tree))
    tree, build_failed = prepare(args, lumalink, work, ll_tree)
    unknown = unknown_names([o for o in args.only if ll_tree is not None or not o.startswith("lumalink/")], origins_of(tree, run_root, ll_tree))
    if unknown:
        print("mod_tests: no such suite or test: %s" % ", ".join(unknown))
        return 1
    if args.build_only:
        for mod, why in sorted(build_failed.items()):
            print("build-failed %s: %s" % (mod.relative_to(tree).as_posix(), why))
        return 0 if not build_failed else 1
    rows = []
    if ll_tree is None and (not args.only or any(o.startswith("lumalink/") for o in args.only)):
        rows.append(("lumalink", "-", "not-run", "no LUMALINK_TREE, and LUMALINK was built in no LumaLink checkout: LumaLink's tests/game did not run"))
    planned = [(origin_root,) + plan_origin(args, prefix, copy, origin_root, build_failed)
               for prefix, copy, origin_root in origins_of(tree, run_root, ll_tree)]
    units = [u for _, _, origin_units, _ in planned for u in origin_units]
    logs = run_units(args, units, work)
    by_suite = {u["suite"]: logs.get(id(u)) for u in units}
    died = died_after(args, units)
    for run_root, known, _, judged in planned:
        rows += known + judge(args, judged, run_root, by_suite, died)
    for suite, name, verdict, reason in rows:
        print("%-40s %-7s %-14s %s" % ("%s/%s" % (suite, name), args.renderer, verdict, reason))
    passed = sum(1 for r in rows if r[2] == "pass")
    print("mod_tests: %s: %d of %d pass%s" % (args.renderer, passed, len(rows), " (started warm: no proof of a cold start)" if args.warm else ""))
    return 0 if rows and passed == len(rows) else 1


if __name__ == "__main__":
    sys.exit(main())
