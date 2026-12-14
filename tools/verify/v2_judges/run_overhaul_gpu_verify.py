#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""The overhaul's verification on the graphics card, whole: fresh game data, cold compiles, six benchmarks, 16 scenes in three
looks on two renderers, 4,096-path references, every judge, contact sheets and one report.

    python run_overhaul_gpu_verify.py --dry-run
    python run_overhaul_gpu_verify.py --bin FOLDER --out FOLDER [--scenes shore,bee] [--looks traced] [--renderers d3d12]

--dry-run starts no game and does not take the machine's lock. It proves that a live run can be made: every program, argument,
setting, stage and test it would use is there, every judge runs, planted faults are refused, sheets and report come out right.

A live run starts the game some 200 times. It waits its turn for the machine's gate lock, holds it while the game runs and frees
it however it ends. It writes only into --out. It runs no git command that changes anything (see git()), and it never clears the
graphics driver's cache: a cold compile is made with pipelines the driver has not seen (--diagnostics rt-cold-pipelines).

A run that was stopped goes on where it was when it is started again with the same --out: a picture is taken again only
when the game, its data or the test changed.

Exit code: 0 everything held, 1 something did not, 2 the run could not be made."""
from __future__ import annotations

import argparse
import concurrent.futures
import contextlib
import datetime
import hashlib
import inspect
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
TREE = pathlib.Path(os.environ.get("NEBULA_V2_TREE") or HERE.parents[2])      # named by mutation_check.py, whose copies stand in no tree
for place in (HERE, TREE / "tools" / "gate"):
    if str(place) not in sys.path:
        sys.path.insert(0, str(place))

import numpy as np  # noqa: E402

import calibration  # noqa: E402
import contact_sheets  # noqa: E402
import imaging  # noqa: E402
import judge_lighting_pbr as lighting  # noqa: E402
import picture_error  # noqa: E402
import scenes as manifest  # noqa: E402
import verify_report as vr  # noqa: E402
from scenes import BUILT_IN, ENHANCED, LOOKS, ORIGINAL, RENDERERS, TRACED, Shots  # noqa: E402
from verdict import Finding, Report  # noqa: E402

GATE_LOCK = pathlib.Path("D:/NebulaWork/plan/gate.lock")
RUN_LOCK = pathlib.Path("D:/NebulaWork/rt-work/luma-run.lock")
WHO = "v2-verify"
DISC = "RMGE01"
WINDOW = vr.OUTPUT
EXES = {"d3d12": "Nebula.exe", "vulkan": "NebulaVk.exe"}
IN_BIN = ("Nebula.exe", "NebulaVk.exe", "nebula-import.exe", "smg_game.dll", "luma-test.dll", "nebula_test_extension.dll")

_STILL = ("GALAXY_DYNAMIC_RESOLUTION=0", "GALAXY_FRAME_GENERATION=0", "GALAXY_MAX_FPS=60")
_RAYS = ("GALAXY_RAY_TRACING=1", "GALAXY_RAY_TRACING_QUALITY=high")
SETTINGS = {
    ORIGINAL: vr.ORIGINAL_SETTINGS + _STILL,
    ENHANCED: vr.ENHANCED_SETTINGS + _STILL,
    TRACED: _RAYS + ("GALAXY_UPSCALER=dlss", "GALAXY_TEMPORAL_QUALITY=quality", "GALAXY_RAY_TRACING_DENOISER=dlss") + _STILL,
    BUILT_IN: _RAYS + ("GALAXY_UPSCALER=dlss", "GALAXY_TEMPORAL_QUALITY=quality", "GALAXY_RAY_TRACING_DENOISER=built-in") + _STILL,
    # The path tracer draws every pixel of the output: no upscaler.
    "reference": _RAYS + ("GALAXY_UPSCALER=bilinear", "GALAXY_AA=off", "GALAXY_RAY_TRACING_DENOISER=built-in") + _STILL,
}
TITLES = {ORIGINAL: "Original", ENHANCED: "Enhanced", TRACED: "Ray Traced", BUILT_IN: "Ray Traced, built-in denoiser"}
COLD_STAGES = "AstroGalaxy\t1\tstage\t3\nAstroGalaxy\t1\tprobe\t3\n"   # the pipelines are made at the start: one short stage is enough

UNFIT = 3       # luma_test.py's ENV_EXIT: the machine, not the game

GIT_READS = ("rev-parse", "status", "apply")


class CannotRun(Exception):
    """The run could not be made: nothing is said about the game."""


def git(*words) -> str:
    """Git, to look only. It never pushes, fetches, commits, checks out or touches a branch."""
    if words[0] not in GIT_READS or (words[0] == "apply" and "--check" not in words):
        raise CannotRun(f"git {words[0]}: this tool only looks")
    said = ""
    for name in ("git", "C:/devkitPro/msys2/usr/bin/git.exe"):     # a worktree made under msys2 is read by its own git
        with contextlib.suppress(OSError):
            done = subprocess.run([name, "-C", str(TREE), *words], capture_output=True, text=True, encoding="utf-8", errors="replace")
            if done.returncode == 0:
                return done.stdout.strip()
            said = done.stderr.strip().splitlines()[-1] if done.stderr.strip() else said
    raise CannotRun(f"git {words[0]} fails in {TREE}: {said}")


def load_module(path: pathlib.Path, name: str):
    import importlib.util
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    sys.modules[name] = module
    spec.loader.exec_module(module)
    return module


def settings_names() -> set:
    table = load_module(TREE / "tools" / "verify" / "settings_args.py", "settings_args")
    return {name for rows in table.FILES.values() for name, _ in rows}


# ---- what is to be run -----------------------------------------------------------------------------------------------


def _pick(asked, known: tuple, what: str) -> tuple:
    unknown = [a for a in asked or () if a not in known]
    if unknown:
        raise CannotRun(f"no such {what}: {', '.join(unknown)} (there are {', '.join(known)})")
    return tuple(k for k in known if not asked or k in asked)


class Plan:
    """The scenes, looks and renderers asked for, and from them every run of the game."""

    def __init__(self, scenes=None, looks=None, renderers=None):
        self.scenes = tuple(manifest.BY_KEY[k] for k in _pick(scenes, tuple(manifest.BY_KEY), "scene"))
        self.looks = _pick(looks, LOOKS + (BUILT_IN,), "look")
        self.renderers = _pick(renderers, RENDERERS, "renderer")
        self.sequences = tuple(q for q in manifest.SEQUENCES if q.scene in {s.key for s in self.scenes})
        self.partial = []
        for mine, whole, what in ((self.scenes, manifest.SCENES, "scenes"), (self.looks, LOOKS + (BUILT_IN,), "looks"), (self.renderers, RENDERERS, "renderers")):
            if len(mine) != len(whole):
                self.partial.append(f"{what}: only " + ", ".join(getattr(m, "key", m) for m in mine))

    @property
    def rays(self) -> bool:
        return TRACED in self.looks or BUILT_IN in self.looks

    def runs(self) -> list:
        """(name, renderer, look, test, pictures): every run, in the order it is made."""
        made = []
        for renderer in self.renderers:
            for scene in self.scenes:
                needed = {n for c in scene.checks for n in c.needs if set(c.looks) & set(self.looks)}
                looks = self.looks
                if "original" in needed and ORIGINAL not in looks:      # the same view in the game's own drawing is a reference
                    looks = (ORIGINAL,) + looks
                for look in looks:
                    made.append((scene.key, renderer, look, manifest.scene_test(scene, look, SETTINGS[look], WINDOW), [n for _, n in manifest.step_frames(scene)]))
                if self.rays:
                    made.append((scene.key, renderer, "reference", manifest.reference_test(scene, SETTINGS["reference"], WINDOW), ["reference"]))
                    if scene.curved:
                        made.append((scene.key, renderer, "source", manifest.source_test(scene, SETTINGS[TRACED], WINDOW), ["source"]))
            for sequence in self.sequences:
                for look in self.looks:
                    if look in sequence.looks:
                        made.append((sequence.key, renderer, look, manifest.sequence_test(sequence, look, SETTINGS[look]), [n for _, n in sequence.pictures]))
        return made


# ---- the game's runs -------------------------------------------------------------------------------------------------


def file_hash(path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def clean_env() -> dict:
    """This process's environment without a setting a shell left in it."""
    return {k: v for k, v in os.environ.items() if not k.upper().startswith(("GALAXY_", "LUMA_TEST_", "NEBULA_"))}


def cook_command(importer, image, folder) -> list:
    return [str(importer), "import", str(image), "--output", str(folder)]


def benchmark_command(exe, pak, result, work, diagnostics: str) -> list:
    command = [str(exe), "--pak", str(pak), "--benchmark", "1", "--benchmark-out", str(result), "--settings", str(pathlib.Path(work) / "settings"),
               "--crash-dumps", str(work), "--no-focus", "1"]
    return command + (["--diagnostics", diagnostics] if diagnostics else [])


def test_command(test, bin_folder, renderer: str, work, pak, warm) -> list:
    return [sys.executable, "-B", "-X", "utf8", "-I", str(TREE / "tools" / "lumacore" / "luma_test.py"), "run", str(test), "--bin", str(bin_folder),
            "--renderer", renderer, "--work", str(work), "--pak", str(pak), "--who", WHO, "--warm", str(warm), "--lock", str(RUN_LOCK)]


class Live:
    """A live run's folders and programs."""

    def __init__(self, args, say):
        self.say = say
        self.out, self.bin = pathlib.Path(args.out).resolve(), pathlib.Path(args.bin).resolve()
        self.image, self.vendor = pathlib.Path(args.disc_image), pathlib.Path(args.vendor)
        self.pak = self.out / "data" / "game.pak"
        self.warm = self.out / "warm"
        self.build = ""

    def stamp(self) -> None:
        """What every picture depends on besides its test: the programs and the game data."""
        h = hashlib.sha256()
        for name in IN_BIN:
            h.update(file_hash(self.bin / name).encode())
        h.update((self.pak.parent / "made-by.txt").read_bytes())
        h.update(str(self.pak.stat().st_size).encode())
        self.build = h.hexdigest()

    def cook(self) -> vr.Row:
        """Fresh game data with this build's importer, from the disc's image. Data this very importer made here is kept."""
        data = load_module(TREE / "tools" / "gate" / "gamedata.py", "gamedata")
        importer = self.bin / "nebula-import.exe"
        library = self.bin / "nebula_import.dll"
        key = file_hash(importer) + (file_hash(library) if library.is_file() else "")
        mark = self.out / "data" / "made-by.txt"
        started = time.monotonic()
        if not (self.pak.is_file() and mark.is_file() and mark.read_text(encoding="utf-8").strip() == key):
            part = self.out / "data.part"
            shutil.rmtree(part, ignore_errors=True)
            with open(self.out / "cook.log", "wb") as log:
                done = subprocess.run(cook_command(importer, self.image, part), stdout=log, stderr=subprocess.STDOUT, env=clean_env())
            if done.returncode != 0 or not (part / "game.pak").is_file():
                made = "left a game.pak" if (part / "game.pak").is_file() else "made no game.pak"
                raise CannotRun(f"the importer ended with {done.returncode} and {made}: {self.out / 'cook.log'}")
            (part / "made-by.txt").write_text(key + "\n", encoding="utf-8")
            shutil.rmtree(self.out / "data", ignore_errors=True)
            os.replace(part, self.out / "data")
        store, disc = data.read_header(self.pak)
        wanted = int(data.tree_store_version(TREE))
        return vr.Row("game data", store == wanted and disc == DISC, f"store {store} of {disc}, {self.pak.stat().st_size / 1e9:.1f} GB, {time.monotonic() - started:.0f} s",
                      f"store {wanted} of {DISC}")

    def prepare(self) -> None:
        """The folder every run's own data folder starts from: the upscaler's libraries and nothing else."""
        shutil.rmtree(self.warm, ignore_errors=True)
        shutil.copytree(self.vendor, self.warm / "Nebula" / "vendor")

    def with_stages(self, name: str, stages: str) -> pathlib.Path:
        """The game's data again without a copy, in a folder with a stage list of its own for the benchmark."""
        folder = self.out / name
        shutil.rmtree(folder, ignore_errors=True)
        shutil.copytree(self.pak.parent, folder, copy_function=os.link)
        (folder / "benchmark.tsv").unlink(missing_ok=True)      # a link: writing through it would change the data's own
        (folder / "benchmark.tsv").write_text(stages, encoding="utf-8", newline="\n")
        return folder / "game.pak"

    def benchmark(self, name: str, renderer: str, settings, pak: pathlib.Path, diagnostics: str = "", minutes: float = 20.0) -> dict:
        """The game's own benchmark in a hidden window, with folders of its own."""
        work = self.out / "benchmarks" / f"{name}-{renderer}"
        result, done = work / "benchmark.json", work / "done.txt"
        key = hashlib.sha256(json.dumps([self.build, list(settings), diagnostics, pak.parent.name]).encode()).hexdigest()
        if done.is_file() and done.read_text(encoding="utf-8").strip() == key and result.is_file():
            return json.loads(result.read_text(encoding="utf-8"))
        shutil.rmtree(work, ignore_errors=True)
        (work / "settings").mkdir(parents=True)
        shutil.copytree(self.warm, work / "appdata")
        subprocess.run([sys.executable, "-I", str(TREE / "tools" / "verify" / "settings_args.py"), str(work / "settings"), *settings], check=True, env=clean_env())
        hidden = {}
        if sys.platform == "win32":
            startup = subprocess.STARTUPINFO()
            startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
            startup.wShowWindow = subprocess.SW_HIDE
            hidden["startupinfo"] = startup
        with open(work / "run.log", "wb") as log:
            game = subprocess.Popen(benchmark_command(self.bin / EXES[renderer], pak, result, work, diagnostics), stdout=log, stderr=subprocess.STDOUT,
                                    env=dict(clean_env(), LOCALAPPDATA=str(work / "appdata")), **hidden)
            try:
                code = game.wait(timeout=minutes * 60.0)
            except subprocess.TimeoutExpired:
                game.kill()
                game.wait()
                return {"status": "failed", "failure": f"it ran for more than {minutes:g} minutes: {work / 'run.log'}"}
            except BaseException:
                game.kill()
                game.wait()
                raise
        if not result.is_file():
            return {"status": "failed", "failure": f"it ended with {code} and wrote no result: {work / 'run.log'}"}
        done.write_text(key + "\n", encoding="utf-8")
        return json.loads(result.read_text(encoding="utf-8"))

    def take(self, run) -> str:
        """One run of a test: "" when all its pictures are there, "second" when that took a second try, else why not."""
        name, renderer, look, test, pictures = run
        target = self.out / "shots" / renderer / name / look
        key = hashlib.sha256((self.build + json.dumps(test, sort_keys=True)).encode()).hexdigest()
        done = target / "done.txt"
        if done.is_file() and done.read_text(encoding="utf-8").strip() == key and all((target / f"{p}.png").is_file() for p in pictures):
            return ""
        folder = self.out / "tests" / test["name"]
        folder.mkdir(parents=True, exist_ok=True)
        (folder / "test.json").write_text(json.dumps(test, indent=1) + "\n", encoding="utf-8", newline="\n")
        shutil.rmtree(target, ignore_errors=True)       # an older game's pictures must not stand in for this one's
        why = ""
        for attempt in (1, 2):      # once more after a failure, and the report says so
            work = self.out / "runs" / f"{test['name']}-{renderer}"
            shutil.rmtree(work, ignore_errors=True)
            with open(self.out / "runs.log", "ab") as log:
                code = subprocess.run(test_command(folder, self.bin, renderer, work, self.pak, self.warm), stdout=log, stderr=subprocess.STDOUT, env=clean_env()).returncode
            # The test runner may play a test again itself: the play it threw away then stands beside this one as <renderer>-first.
            played = work / "runs" / folder.name / test["name"] / renderer
            lacks = [p for p in pictures if not (played / "pictures" / f"{p}.png").is_file()]
            if code == 0 and not lacks and (played / "run.log").is_file():
                alone = attempt == 1 and not played.with_name(f"{renderer}-first").exists()
                target.mkdir(parents=True)
                for p in pictures:
                    os.replace(played / "pictures" / f"{p}.png", target / f"{p}.png")
                shutil.copy2(played / "run.log", target / "run.log")
                done.write_text(key + "\n", encoding="utf-8")
                shutil.rmtree(work, ignore_errors=True)
                return "" if alone else "second"
            if code == UNFIT:
                raise CannotRun(f"the test runner says the machine is not fit: {self.out / 'runs.log'}")
            why = f"exit {code}, {len(lacks)} of {len(pictures)} pictures missing: {work}"
            self.say(f"  {test['name']} on {renderer}, try {attempt}: {why}")
        return why


# ---- the machine's lock ----------------------------------------------------------------------------------------------


@contextlib.contextmanager
def gate_lock(path, minutes: float, say=print):
    """The machine's one lock for game runs, as the gate's own tools take it: after whoever waits already, under a line
    that names this process, freed however the run ends."""
    import gate
    import lockholder
    holder = f"{WHO} {lockholder.named()}"
    why = gate.take_gate_lock(str(path), holder, minutes, "", WHO)
    if why is not None:
        raise CannotRun(f"the gate lock was not free within {minutes:g} minutes: {why}")
    try:
        say(f"gate lock taken: {holder}")
        yield holder
    finally:
        gate.free_gate_lock(str(path), holder, "", WHO, "done")
        say("gate lock freed")


# ---- judging ---------------------------------------------------------------------------------------------------------


def furnace() -> Report:
    """What each substance sends back with nothing in it that absorbs, from the table the game's own test and the importer's
    both make (pbr_tests.cpp): a room of one even light must come back whole."""
    report = Report("white furnace")
    path = next((TREE / "runtime").rglob("surface_furnace_golden.txt"), None)
    returned = []
    for line in path.read_text(encoding="utf-8").splitlines() if path else ():
        words = line.split("#")[0].split()
        if len(words) == 7 and words[1] == "1":
            returned.append([float(v) for v in words[4:]])
    if not returned:
        return report.add(Finding("lighting.furnace_most", float("nan"), lighting.FURNACE_MOST, "of the light", detail="no table of substances without absorption in the tree"))
    found = lighting.white_furnace(np.array(returned))
    return report.add(*(found if isinstance(found, list) else [found]))


def _figures(picture, reference) -> dict:
    figures = picture_error.compare(picture, reference)
    figures.pop("map")
    return figures


def judge_cell(job) -> tuple:
    """One scene or sequence in one look, in a process of its own. `job` holds names and paths only."""
    kind, key, renderer, look, folder, others = job
    folder = pathlib.Path(folder)
    log = folder / "run.log"
    if kind == "sequence":
        sequence = manifest.BY_SEQUENCE[key]
        try:
            findings = manifest.judge_sequence(sequence, [imaging.load(folder / f"{n}.png") for _, n in sequence.pictures])
        except OSError as error:
            findings = [manifest.not_judged(n, error) for n in sequence.names]
        return key, renderer, look, Report(f"{key}, {look}, {renderer}", findings), None
    scene = manifest.BY_KEY[key]
    shots = Shots(lambda n: folder / f"{n}.png", log.read_text(encoding="utf-8", errors="replace") if log.is_file() else "", **others)
    report = Report(f"{scene.title}, {look}, {renderer}", manifest.judge_scene(scene, look, shots))
    figures = None
    if others["reference"] and pathlib.Path(others["reference"]).is_file() and (folder / "held.png").is_file():
        figures = _figures(shots.held, shots.reference)
    return key, renderer, look, report, figures


def issue_report(clock: str) -> Report:
    """What the judges say of one of the owner's pictures, named by its clock: the `before` side of a pair."""
    report = Report(clock)
    for case in calibration.ISSUE_CASES:
        if clock in case.issues:
            with contextlib.suppress(OSError):      # without the picture nothing is judged, and the sheet says so
                report.add(*case.findings())
    return report


def sheet_job(job) -> str:
    kind, path, title, about, files, reports = job
    pictures = [imaging.load(f) if f and pathlib.Path(f).is_file() else None for f in files]
    pathlib.Path(path).parent.mkdir(parents=True, exist_ok=True)
    if kind == "looks":
        contact_sheets.looks_sheet(path, title, *pictures, reports=reports, about=about)
    else:
        contact_sheets.before_after_sheet(path, title, *pictures, report_before=reports[0], report_after=reports[1], about=about,
                                          before_name="Before (nebulaissues)", after_name="After (overhaul)")
    return str(path)


def between(job) -> tuple:
    key, look, a, b = job
    return key, look, _figures(imaging.load(a), imaging.load(b))


def cell_job(shots: pathlib.Path, scene, renderer: str, look: str) -> tuple:
    top = shots / renderer / scene.key
    return ("scene", scene.key, renderer, look, str(top / look), {"original": str(top / ORIGINAL / "held.png"), "reference": str(top / "reference" / "reference.png"),
                                                                  "source": str(top / "source" / "source.png")})


def judge_all(shots: pathlib.Path, sheets: pathlib.Path, plan: Plan, summary: vr.Summary, workers: int) -> None:
    """Every judge on every picture under `shots`/<renderer>/<scene>/<look>, the comparisons and the contact sheets."""
    held = lambda renderer, key, look: shots / renderer / key / look / "held.png"  # noqa: E731
    jobs = [cell_job(shots, scene, renderer, look) for renderer in plan.renderers for scene in plan.scenes for look in plan.looks]
    jobs += [("sequence", q.key, renderer, look, str(shots / renderer / q.key / look), {}) for renderer in plan.renderers for q in plan.sequences
             for look in plan.looks if look in q.looks]
    with concurrent.futures.ProcessPoolExecutor(workers) as pool:
        by = {}
        for key, renderer, look, report, figures in pool.map(judge_cell, jobs):
            by[key, renderer, look] = report
            summary.reports.append((key, renderer, look, report))
            if figures is not None:
                summary.measures.append((key, renderer, look, figures))
            elif key in manifest.BY_KEY and plan.rays:
                summary.missing.append(f"{key}, {look}, {renderer}: a comparison with the reference")
        if len(plan.renderers) == 2:
            pairs = [(s.key, look, *(str(held(r, s.key, look)) for r in plan.renderers)) for s in plan.scenes for look in plan.looks]
            there = [p for p in pairs if pathlib.Path(p[2]).is_file() and pathlib.Path(p[3]).is_file()]
            summary.missing += [f"{p[0]}, {p[1]}: a held picture of each renderer" for p in pairs if p not in there]
            summary.between += list(pool.map(between, there))
        clocks = sorted({clock for scene in plan.scenes for clock in scene.issues})
        work, told = [], dict(zip(clocks, pool.map(issue_report, clocks)))
        for renderer in plan.renderers:
            for scene in plan.scenes:
                files = [str(held(renderer, scene.key, look)) for look in LOOKS] + [str(shots / renderer / scene.key / "reference" / "reference.png")]
                reports = {look: by[scene.key, renderer, look] for look in LOOKS if (scene.key, renderer, look) in by}
                work.append(("looks", str(sheets / f"{scene.number:02}-{scene.key}-{renderer}-looks.png"), scene.title, f"{renderer}, one held frame", files, reports))
                for clock in scene.issues:
                    work.append(("pair", str(sheets / f"{scene.number:02}-{scene.key}-{renderer}-{clock}.png"), f"{scene.title}: {clock}",
                                 f"{renderer}; the same place, not the same camera", (str(calibration.issue_path(clock)), files[2]),
                                 (told[clock], by.get((scene.key, renderer, TRACED)))))
        for path in pool.map(sheet_job, work):
            summary.sheets.append(pathlib.Path(path).relative_to(sheets.parent).as_posix())


def cold_known() -> bool:
    """Whether this tree's game can compile its pipelines as if for the first time."""
    return '"rt-cold-pipelines"' in (TREE / "runtime" / "include" / "galaxy" / "launch_args.h").read_text(encoding="utf-8")


# ---- the live run ----------------------------------------------------------------------------------------------------


def _words(text) -> list:
    return [w.strip() for w in (text or "").split(",") if w.strip()]


def live(args) -> int:
    if not args.bin or not args.out:
        raise CannotRun("a live run needs --bin and --out")
    plan = Plan(_words(args.scenes), _words(args.looks), _words(args.renderers))
    out = pathlib.Path(args.out).resolve()
    out.mkdir(parents=True, exist_ok=True)

    def say(text: str) -> None:
        line = f"{datetime.datetime.now():%H:%M:%S} {text}"
        print(line, flush=True)
        with open(out / "progress.txt", "a", encoding="utf-8") as f:
            f.write(line + "\n")

    bad = [c for c in preflight(args, plan, PREFLIGHT) if not c[1]]
    if bad:
        raise CannotRun("; ".join(f"{n}: {d}" for n, _, d in bad))
    if not cold_known():
        raise CannotRun("this tree's game has no --diagnostics rt-cold-pipelines: cold compiles cannot be measured without clearing the driver's cache")
    run = Live(args, say)
    summary = vr.Summary(partial=list(plan.partial))
    began = datetime.datetime.now()
    summary.head = {"Started": f"{began:%Y-%m-%d %H:%M}", "Commit": git("rev-parse", "HEAD"), "Programs": str(run.bin), "Renderers": ", ".join(plan.renderers),
                    "Looks": ", ".join(TITLES[look] for look in plan.looks), "Scenes": len(plan.scenes), "Output": "3840 x 2160"}
    runs = plan.runs()
    say(f"{len(runs)} runs of {len(plan.scenes)} scenes and {len(plan.sequences)} sequences, {len(vr.CONFIGS) * len(plan.renderers)} benchmarks")
    with gate_lock(GATE_LOCK, args.wait, say):
        say("cooking the game's data")
        summary.rows.append(run.cook())
        run.stamp()
        run.prepare()
        cold = run.with_stages("data-cold", COLD_STAGES)
        for renderer in plan.renderers:
            say(f"cold compile, {renderer}")
            summary.rows += vr.judge_cold(renderer, run.benchmark("cold", renderer, SETTINGS[TRACED], cold, "rt-cold-pipelines"))
        for renderer in plan.renderers:
            for config in vr.CONFIGS:
                say(f"benchmark, {config.title}, {renderer}")
                result = run.benchmark(config.key, renderer, config.settings, run.pak)
                summary.benchmarks[renderer, config.key] = result
                summary.rows += vr.judge_benchmark(renderer, config, result)
        again = []
        for i, one in enumerate(runs):
            why = run.take(one)
            if why == "second":
                again.append(f"{one[3]['name']} on {one[1]}")
            elif why:
                summary.missing.append(f"{one[3]['name']} on {one[1]}: {why}")
            if i % 10 == 9 or i + 1 == len(runs):
                say(f"{i + 1} of {len(runs)} runs")
        if again:
            summary.rows.append(vr.Row("runs that needed a second try", True, str(len(again)), "", "; ".join(again[:8])))
    say("judging")
    summary.reports.append(("white furnace", "both", "all", furnace()))
    judge_all(out / "shots", out / "sheets", plan, summary, args.jobs)
    summary.head["Took"] = f"{(datetime.datetime.now() - began).total_seconds() / 60.0:.0f} minutes"
    text, data = vr.write(summary, out)
    say(f"{summary.verdict}: {text}, {data.name}")
    return 0 if summary.ok else 1


# ---- the dry run -----------------------------------------------------------------------------------------------------


def _cold_patch(given) -> pathlib.Path | None:
    """The patch that brings rt-cold-pipelines: in the folder given, else in the overhaul's outbox above this tree."""
    folders = [pathlib.Path(given)] if given else [f for above in HERE.parents for f in sorted((above / "orchestrator" / "outbox").glob("*/patches"))]
    for folder in folders:
        for patch in sorted(folder.glob("*.patch")):
            if '"rt-cold-pipelines"' in patch.read_text(encoding="utf-8", errors="replace"):
                return patch.resolve()
    return None


def made_bench(config, fault: str = "") -> dict:
    """A benchmark's file as the game writes it, with every figure inside its limit. Faults: "slow", "hidden" (time no row
    explains), "unfinished", "small" (not drawn at 4K), "bucket" (a pass told no time)."""
    stages = []
    for stage, most in (("AstroGalaxy", config.dry_ms), ("HeavenlyBeachGalaxy", config.water_ms), ("BattleShipGalaxy", config.dry_ms)):
        ms = most * (1.3 if fault == "slow" and stage == "HeavenlyBeachGalaxy" else 0.8)
        whole = fault != "bucket"
        stages.append({"stage": stage, "settings_held": True, "output": [1920, 1080] if fault == "small" else [3840, 2160], "average_fps": 1000.0 / ms,
                       "low_1_fps": 700.0 / ms, "low_01_fps": 500.0 / ms, "frame_ms": {"average": ms, "p50": ms, "p95": 1.1 * ms, "p99": 1.3 * ms, "worst": 2.0 * ms},
                       "measures": {"missed_pictures": 0, "whole": whole, "faults": [] if whole else ["unified path: no time told"],
                                    "frame_breakdown": {"cpu_submit_ms": 0.1, "gpu_active_ms": 0.7 * ms, "present_wait_ms": 0.1 * ms, "swapchain_acquire_ms": 0.0,
                                                        "pacing_sleep_ms": 0.0, "explained": fault != "hidden"},
                                    "gpu_buckets_ms": {"visibility": 0.2 * ms, "unified_path": 0.3 * ms if whole else None}, "memory": {"dedicated_peak_mb": 4000.0}}})
    return {"status": "failed" if fault == "unfinished" else "complete", "failure": "the device was lost" if fault == "unfinished" else "", "runs": [{"scenes": stages}]}


def made_cold(fault: str = "") -> dict:
    """The cold compile's part of it. Faults: "pipeline" (one over 250 ms), "total" (the set over 2 s), "cached", "lies" (over
    its limit and said to pass)."""
    longest, total = (310.0 if fault in ("pipeline", "lies") else 180.0), (2600.0 if fault == "total" else 1400.0)
    return {"cold_compile": {"measured": True, "pipelines": 40, "cached": 12 if fault == "cached" else 0, "left_out": 0, "tracer_pipelines": 28, "max_pipeline_ms": longest,
                             "max_pipeline": "path", "total_cold_compile_ms": total, "pass": fault == "lies" or (longest <= 250.0 and total <= 2000.0)}}


def made_shots(folder: pathlib.Path, plan: Plan, fault: str = "", size=(384, 216)) -> None:
    """Pictures of no game, small, for every run of the plan: one smooth scene that moves as its run says. They go through
    every judge and sheet. Faults: "cut" (the old shot stays in the new one's first pictures), "log" (no cut is told),
    "sun" (it turns with the camera), "missing" (the held picture is not there)."""
    width, height = size
    y, x = np.mgrid[0:height, 0:width].astype(np.float64)
    rng = np.random.default_rng(5)
    waves = [(*rng.uniform(0.01, 0.09, 2), rng.uniform(0, 6.28), rng.uniform(0.02, 0.08)) for _ in range(24)]

    def view(dx: float, dy: float, tint=(1.0, 0.9, 0.8)) -> np.ndarray:
        light = 0.35 + sum(a * np.sin(fx * (x + dx) + fy * (y + dy) + p) for fx, fy, p, a in waves)
        return imaging.encode(np.clip(light, 0.01, 0.9)[..., None] * np.array(tint)).astype(np.float32)
    here, there = view(0, 0), view(3000, 900, (0.4, 0.7, 1.0))
    mixed = imaging.encode(0.5 * imaging.linear(here) + 0.5 * imaging.linear(there)).astype(np.float32)
    pictures = {"held": here, "reference": here, "source": view(0, 0, (0.2, 1.0, 0.3)), "away": there, "fresh": here}
    pictures |= {f"s{i}": here for i in range(manifest.STILLS)} | {f"m{i}": view(0.6 * (i + 1), 0) for i in range(manifest.MOVES)}
    pictures |= {f"back{i}": mixed if fault == "cut" else here for i in range(3)}
    lines = ["[rt] camera cut at game frame 12", "extension: harness: frame 0 is game frame 1000",
             "[rt] the traced sun: the stage's row (toward -0.583 0.545 -0.603 in the world, 33.0 degrees over the ground)"]
    if fault != "log":
        lines += [f"[rt] camera cut at game frame {1000 + f + 1}" for f in (manifest.POSE, manifest.AWAY, manifest.BACK)]
    if fault == "sun":
        lines += ["[rt] the traced sun: the stage's row (toward 0.583 0.545 -0.603 in the world, 33.0 degrees over the ground)"]
    for name, renderer, look, _, names in plan.runs():
        target = folder / renderer / name / look
        target.mkdir(parents=True, exist_ok=True)
        (target / "run.log").write_text("\n".join(lines) + "\n", encoding="utf-8")
        for i, n in enumerate(names):
            if not (fault == "missing" and n == "held" and look == TRACED):
                imaging.save(target / f"{n}.png", pictures[n] if n in pictures else view(0, -2.0 * i))


def check_programs(args, plan) -> str:
    """Every program and argument a live run uses is in this tree."""
    runner = TREE / "tools" / "lumacore" / "luma_test.py"
    told = subprocess.run([sys.executable, "-B", "-X", "utf8", "-I", str(runner), "run", "--help"], capture_output=True, text=True, encoding="utf-8", env=clean_env())
    if told.returncode != 0:
        raise CannotRun(f"luma_test.py run --help ends with {told.returncode}")
    lacks = [w for w in test_command("t", "b", "vulkan", "w", "p", "d") if w.startswith("--") and w not in told.stdout]
    if lacks:
        raise CannotRun(f"luma_test.py run has no {', '.join(lacks)}")
    known = (TREE / "docs" / "using-nebula" / "command-line-arguments.md").read_text(encoding="utf-8") + (TREE / "runtime/include/galaxy/launch_args.h").read_text(encoding="utf-8")
    words = [w for w in benchmark_command("e", "p", "r", "w", "rt-paths") if w.startswith("--")]
    lacks = [w for w in words if not re.search(re.escape(w) + r"(?![\w-])", known)]
    if lacks:
        raise CannotRun(f"the game has no {', '.join(lacks)}")
    main_rs = (TREE / "crates" / "nebula-import" / "src" / "main.rs").read_text(encoding="utf-8")
    if not re.search(r'command == "import" && option == "--output"', main_rs):
        raise CannotRun("nebula-import has no `import IMAGE --output FOLDER`")
    return f"luma_test.py run, nebula-import import, {len(words)} of the game's arguments"


def check_diagnostics(args, plan) -> str:
    """The game's debug views, and the cold compile in the tree or in the patch that brings it."""
    text = (TREE / "runtime" / "include" / "galaxy" / "launch_args.h").read_text(encoding="utf-8")
    for word in ("rt-paths", "rt-view-source"):
        if f'"{word}"' not in text:
            raise CannotRun(f"--diagnostics {word} is not known to the game")
    if cold_known():
        return "rt-paths, rt-view-source and rt-cold-pipelines"
    patch = _cold_patch(args.patches)
    if patch is None:
        raise CannotRun("--diagnostics rt-cold-pipelines is neither in the game nor in a patch (--patches)")
    git("apply", "--check", patch.as_posix())
    return f"rt-paths and rt-view-source; rt-cold-pipelines comes with {patch.name}, which applies"


def check_settings(args, plan) -> str:
    """Every setting is one the settings tool writes, with a value the game reads."""
    names = settings_names()
    text = (TREE / "runtime" / "src" / "render" / "render_config.cpp").read_text(encoding="utf-8")
    words = {w for s in SETTINGS.values() for w in s} | {w for c in vr.CONFIGS for w in c.settings}
    for word in sorted(words):
        name, _, value = word.partition("=")
        if name not in names:
            raise CannotRun(f"{name} is not a setting of this tree (tools/verify/settings_args.py)")
        if not value.isdigit() and f'"{value}"' not in text:
            raise CannotRun(f"{word}: the game reads no such value")
    return f"{len(words)} settings with their values"


def _texts(*folders, kinds=(".h", ".cpp", ".inc", ".tsv", ".json", ".txt")):
    for folder in folders:
        for path in folder.rglob("*"):
            if path.suffix in kinds and path.is_file():
                yield path, path.read_text(encoding="utf-8", errors="replace")


def game_classes(bin_folder) -> set:
    """The game's classes: from the programs' own description when there are programs, else from the generated reference."""
    for path in (pathlib.Path(bin_folder) / "luma_types.json", pathlib.Path(bin_folder) / "luma" / "luma_types.json") if bin_folder else ():
        if path.is_file():
            data = json.loads(path.read_text(encoding="utf-8"))
            return {row["name"] for row in data.get("types", []) + data.get("aliases", []) if row.get("name")}
    text = (TREE / "docs" / "modding" / "reference" / "classes.md").read_text(encoding="utf-8")
    return set(re.findall(r"^\| (\w+) \|", text, re.M))


def check_manifest(args, plan) -> str:
    """The 16 scenes in every look on every renderer, each test read by the test runner's own parser."""
    scenes = manifest.SCENES
    if [s.number for s in scenes] != list(range(1, 17)) or len(manifest.BY_KEY) != 16:
        raise CannotRun("the manifest does not hold scenes 1 to 16, each once")
    seen = {i for s in scenes for i in s.issues}
    owners = {c for case in calibration.ISSUE_CASES for c in case.issues}
    if seen != owners:
        raise CannotRun(f"the owner's pictures and the scenes do not agree: {sorted(seen ^ owners)}")
    runs = Plan().runs()
    cells = {(n, r, look) for n, r, look, _, _ in runs}
    lacks = [(s.key, r, look) for s in scenes for r in RENDERERS for look in LOOKS + (BUILT_IN, "reference") if (s.key, r, look) not in cells]
    if lacks:
        raise CannotRun(f"no run for {lacks[0]}")
    classes = game_classes(args.bin)
    stages = {s.stage for s in scenes} | {q.stage for q in manifest.SEQUENCES}
    for path, text in _texts(TREE / "runtime", TREE / "native", TREE / "data"):
        stages -= {s for s in stages if s in text}
        if not stages:
            break
    if stages:
        raise CannotRun(f"no stage in this tree is named {', '.join(sorted(stages))}")
    runner = load_module(TREE / "tools" / "lumacore" / "luma_test.py", "luma_test")
    with tempfile.TemporaryDirectory(prefix="v2-tests-") as temp:
        types, folder = pathlib.Path(temp) / "types.json", pathlib.Path(temp) / "test"
        types.write_text(json.dumps({"types": [{"name": c} for c in sorted(classes)]}), encoding="utf-8")
        folder.mkdir()
        tests = {t["name"]: t for _, _, _, t, _ in runs}
        for test in tests.values():
            (folder / "test.json").write_text(json.dumps(test), encoding="utf-8")
            runner.read_test(folder, types)
    return f"16 scenes x {len(LOOKS)} looks x {len(RENDERERS)} renderers, references, {len(manifest.SEQUENCES)} sequences: {len(runs)} runs, {len(tests)} tests read"


def check_bindings(args, plan) -> str:
    """Every limit the judges have is used by a scene, a sequence or the furnace."""
    used = {n for s in manifest.SCENES for c in s.checks for n in c.names} | {n for q in manifest.SEQUENCES for n in q.names} | {f.check for f in furnace().findings}
    if used != set(calibration.LIMITS):
        raise CannotRun(f"checks and scenes do not agree: {sorted(used ^ set(calibration.LIMITS))}")
    bare = [(s.key, look) for s in manifest.SCENES for look in (ENHANCED, TRACED, BUILT_IN) if not any(look in c.looks for c in s.checks)]
    if bare:
        raise CannotRun(f"nothing judges {bare[0]}")
    return f"{len(used)} checks on {len(manifest.SCENES)} scenes"


def check_furnace(args, plan) -> str:
    report = furnace()
    if not report.ok:
        raise CannotRun("; ".join(f.line() for f in report.findings))
    return "; ".join(f.line() for f in report.findings)


def check_lock(args, plan) -> str:
    """The lock's own tools, on a lock of this check's: taken, refused to a second, freed, and freed after a failure too.
    The machine's lock is not touched."""
    import gate
    for function, words in ((gate.take_gate_lock, ("path", "holder", "wait_minutes", "board", "who")), (gate.free_gate_lock, ("path", "holder", "board", "who", "summary"))):
        if tuple(inspect.signature(function).parameters)[:len(words)] != words:
            raise CannotRun(f"gate.{function.__name__} takes other arguments than this tool gives")

    def quiet(text: str) -> None:
        pass
    with tempfile.TemporaryDirectory(prefix="v2-lock-") as temp, open(os.devnull, "w") as nowhere, contextlib.redirect_stdout(nowhere):
        lock = pathlib.Path(temp) / "gate.lock"
        with gate_lock(lock, 0.0, quiet) as holder:
            if not lock.exists() or f"pid {os.getpid()}" not in holder:
                raise CannotRun("the lock was not taken under this process's name")
            if gate.take_gate_lock(str(lock), "another", 0.0, "", WHO) is None:
                raise CannotRun("a second holder was let in")
        if lock.exists():
            raise CannotRun("the lock was not freed")
        with contextlib.suppress(ZeroDivisionError), gate_lock(lock, 0.0, quiet):
            raise ZeroDivisionError
        if lock.exists():
            raise CannotRun("the lock was not freed after a failure")
    return "taken, refused to a second, freed, freed after a failure: on a lock of its own"


def check_machine(args, plan) -> str:
    """What a live run needs from this machine, besides the game's programs."""
    lacks = [f"{what}: {path}" for what, path in (("no disc image", args.disc_image), ("no upscaler libraries", args.vendor), ("no folder for the lock", GATE_LOCK.parent),
                                                 ("no folder for the run lock", RUN_LOCK.parent),
                                                 ("none of the owner's pictures", calibration.ISSUES)) if not pathlib.Path(path).exists()]
    if args.bin:
        lacks += [f"not in {args.bin}: {n}" for n in IN_BIN if not (pathlib.Path(args.bin) / n).is_file()]
    if lacks:
        raise CannotRun("; ".join(lacks))
    place = pathlib.Path(args.out).resolve() if args.out else GATE_LOCK.parent
    while not place.exists():
        place = place.parent
    free = shutil.disk_usage(place).free / 1e9
    if free < 80.0:
        raise CannotRun(f"{place} has {free:.0f} GB free; a whole run needs 80")
    return f"disc image, upscaler libraries, lock folders, {free:.0f} GB free"


def check_hands_off(args, plan) -> str:
    """This tool changes no branch and no remote."""
    for words in (("push",), ("fetch",), ("checkout", "x"), ("commit",), ("update-ref",), ("apply", "x.patch")):
        try:
            git(*words)
        except CannotRun as refused:
            if "only looks" in str(refused):
                continue
        raise CannotRun(f"git {words[0]} was let through")
    return f"git only looks; at {git('rev-parse', 'HEAD')[:10]}"


def check_speed(args, plan) -> str:
    """The benchmarks' limits: a file inside them passes, each planted fault is refused."""
    faults = 0
    for config in vr.CONFIGS:
        if not all(r.ok for r in vr.judge_benchmark("d3d12", config, made_bench(config))):
            raise CannotRun(f"{config.key}: a benchmark inside its limits is refused")
        for fault in ("slow", "hidden", "unfinished", "small", "bucket"):
            faults += 1
            if all(r.ok for r in vr.judge_benchmark("d3d12", config, made_bench(config, fault))):
                raise CannotRun(f"{config.key}: a benchmark with the fault '{fault}' passes")
    if not all(r.ok for r in vr.judge_cold("d3d12", made_cold())):
        raise CannotRun("a cold compile inside its limits is refused")
    for fault in ("pipeline", "total", "cached", "lies"):
        faults += 1
        if all(r.ok for r in vr.judge_cold("d3d12", made_cold(fault))):
            raise CannotRun(f"a cold compile with the fault '{fault}' passes")
    return f"{len(vr.CONFIGS)} configurations and the cold compile hold; {faults} planted faults refused"


def check_pipeline(args, plan) -> str:
    """Made pictures of every run through every judge, both kinds of contact sheet and the report; then the same with a
    fault planted in the pictures, the log and the folder, which must be told."""
    with tempfile.TemporaryDirectory(prefix="v2-verify-") as temp:
        top = pathlib.Path(temp)
        one = Plan(("castle",))
        made_shots(top / "shots", one)
        summary = vr.Summary(head={"Made": "by the dry run"}, rows=[vr.Row("made", True)])
        judge_all(top / "shots", top / "sheets", one, summary, args.jobs)
        text, data = vr.write(summary, top)
        told = json.loads(data.read_text(encoding="utf-8"))
        sheets = [top / s for s in told["contact_sheets"]]
        expected = len(RENDERERS) * (1 + len(manifest.BY_KEY["castle"].issues))
        if len(sheets) != expected or any(imaging.load(s).shape[:2] != (2160, 3840) for s in sheets):
            raise CannotRun(f"{len(sheets)} contact sheets of {expected}, or not at 3840 x 2160")
        if summary.missing or len(told["scenes"]) != len(RENDERERS) * 4 or "## Every check" not in text.read_text(encoding="utf-8"):
            raise CannotRun("the report is not whole")

        # Every binding of all 16 scenes and every sequence, on one look of one renderer.
        all_, checks = Plan(None, (TRACED,), ("d3d12",)), 0
        made_shots(top / "all", all_)
        jobs = [cell_job(top / "all", s, "d3d12", TRACED) for s in all_.scenes]
        jobs += [("sequence", q.key, "d3d12", TRACED, str(top / "all/d3d12" / q.key / TRACED), {}) for q in all_.sequences]
        with concurrent.futures.ProcessPoolExecutor(args.jobs) as pool:
            for key, _, _, report, _ in pool.map(judge_cell, jobs):
                names = {n for c in manifest.BY_KEY[key].checks if TRACED in c.looks for n in c.names} if key in manifest.BY_KEY else set(manifest.BY_SEQUENCE[key].names)
                broken = [f for f in report.findings if "not judged" in f.detail]
                if broken or {f.check for f in report.findings} != names:
                    raise CannotRun(f"{key}: {broken[0].line() if broken else sorted(names ^ {f.check for f in report.findings})}")
                checks += len(report.findings)

        clean = {f.check for f in judge_cell(cell_job(top / "shots", manifest.BY_KEY["castle"], "d3d12", TRACED))[3].failures}
        for fault, check in (("cut", "motion.after_cut"), ("log", "motion.shot_id"), ("sun", "lighting.sun_fixed"), ("missing", "geometry.facets")):
            made_shots(top / fault, Plan(("castle",), (TRACED,), ("d3d12",)), fault)
            report = judge_cell(cell_job(top / fault, manifest.BY_KEY["castle"], "d3d12", TRACED))[3]
            if check in clean or check not in {f.check for f in report.failures}:
                raise CannotRun(f"{check} does not tell the planted fault '{fault}' from none")
            planted = vr.Summary(rows=[vr.Row("made", True)], reports=[("castle", "d3d12", TRACED, report)])
            if planted.ok or "**FAIL**" not in vr.markdown(planted):
                raise CannotRun(f"the report passes with the planted fault '{fault}'")
    return f"{checks} checks run on made pictures of every scene, {expected} sheets at 3840 x 2160, the report in both forms; 4 planted faults told"


def check_calibration(args, plan) -> str:
    """The judges against the owner's pictures, the evidence and the made scenes: what their word is worth."""
    wrong, missing = [], []
    for name, (findings, lacks) in calibration.judge_all(workers=args.jobs).items():
        if lacks:
            missing.append(str(lacks))
        elif {f.check for f in findings if not f.ok} != set(calibration.CASES[name].fails):
            wrong.append(name)
    if missing:
        raise CannotRun(f"{len(missing)} cases have no picture to judge, the first {missing[0]}")
    if wrong:
        raise CannotRun(f"{len(wrong)} of {len(calibration.CASES)} cases are judged wrongly, the first {wrong[0]}")
    return f"{len(calibration.CASES)} of {len(calibration.CASES)} cases right, the owner's 21 pictures among them"


PREFLIGHT = (("programs and arguments", check_programs), ("diagnostics", check_diagnostics), ("settings", check_settings), ("manifest", check_manifest),
             ("judge bindings", check_bindings), ("white furnace", check_furnace), ("lock", check_lock), ("this machine", check_machine), ("hands off", check_hands_off))
REHEARSAL = (("speed limits", check_speed), ("pictures to report", check_pipeline), ("calibration", check_calibration))


def preflight(args, plan, checks, say=lambda row: None) -> list:
    rows = []
    for name, check in checks:
        try:
            row = (name, True, check(args, plan))
        except Exception as error:  # noqa: BLE001 - whatever stops a check stops the live run too
            row = (name, False, str(error) if isinstance(error, CannotRun) else f"{type(error).__name__}: {error}")
        rows.append(row)
        say(row)
    return rows


def dry_run(args) -> int:
    plan = Plan(_words(args.scenes), _words(args.looks), _words(args.renderers))
    began = time.monotonic()
    rows = preflight(args, plan, PREFLIGHT + REHEARSAL, lambda r: print(f"{'PASS' if r[1] else 'FAIL'}  {r[0]:24} {r[2]}", flush=True))
    held = sum(r[1] for r in rows)
    print(f"{held} of {len(rows)} held in {time.monotonic() - began:.0f} s; no game was started, the machine's lock was not taken")
    if args.out:
        out = pathlib.Path(args.out)
        out.mkdir(parents=True, exist_ok=True)
        (out / "dry-run.json").write_text(json.dumps([{"check": n, "ok": o, "detail": d} for n, o, d in rows], indent=1) + "\n", encoding="utf-8", newline="\n")
    return 0 if held == len(rows) else 1


def arguments(argv=None):
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--dry-run", action="store_true", help="prove that a live run can be made, without the game")
    parser.add_argument("--bin", help="the built programs: Nebula.exe, NebulaVk.exe, nebula-import.exe and what stands beside them")
    parser.add_argument("--out", help="where everything goes")
    parser.add_argument("--scenes", help="only these, by key, with commas between")
    parser.add_argument("--looks", help=f"only these of {', '.join(LOOKS + (BUILT_IN,))}")
    parser.add_argument("--renderers", help=f"only these of {', '.join(RENDERERS)}")
    parser.add_argument("--disc-image", default="D:/NebulaWork/testimg/SMG-rebuilt.iso")
    parser.add_argument("--vendor", default=str(pathlib.Path(os.environ.get("LOCALAPPDATA", "")) / "Nebula" / "vendor"),
                        help="the upscaler's libraries as the game keeps them (default: the installed game's)")
    parser.add_argument("--patches", help="where the patch with rt-cold-pipelines is, while the tree has it not")
    parser.add_argument("--wait", type=float, default=240.0, help="minutes to wait for the gate lock")
    parser.add_argument("--jobs", type=int, default=max(1, min(12, (os.cpu_count() or 4) - 4)), help="judges at once")
    return parser.parse_args(argv)


def main(argv=None) -> int:
    args = arguments(argv)
    try:
        return dry_run(args) if args.dry_run else live(args)
    except CannotRun as error:
        print(f"the run could not be made: {error}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
