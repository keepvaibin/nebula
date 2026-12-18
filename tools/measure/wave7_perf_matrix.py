#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""wave7_perf_matrix.py: the game's own benchmark (--benchmark 1) over one matrix of settings on both Windows renderers,
read back into one table, and two such tables side by side (before and after a wave of work).

    python -X utf8 -I tools/measure/wave7_perf_matrix.py run --bin DIR --pak GAME.PAK --out DIR --label NAME
                                                          [--renderers d3d12,vulkan] [--configs KEY,KEY] [--minutes 25]
                                                          [--vendor DIR] [--stages FILE | --stage NAME,NAME]
                                                          [--seconds 10] [--adapter TEXT] [--keep]
    python -X utf8 -I tools/measure/wave7_perf_matrix.py table --out DIR             (the table again from DIR's results)
    python -X utf8 -I tools/measure/wave7_perf_matrix.py compare --before DIR --after DIR --out FILE.md
    python -X utf8 -I tools/measure/wave7_perf_matrix.py self-test

One scene, one setting, one renderer is the question most changes ask. It takes the start and that scene alone:

    ... run --configs 4k-native-ultra --renderers d3d12 --stage "Beach Bowl" --bin DIR --pak GAME.PAK --out DIR --label NAME

The exit code is 0 only when every cell asked for was measured and nothing about it is flagged; `compare` ends with 1 when
a stage became slower by more than --slower-percent, when one is missing on a side, or when what it compares is flagged.
Each cell keeps what it was measured with (identity.json: programs, pak, stages, settings); --keep takes a finished cell
only when all of that is the same, and the table holds only the cells asked for.

`run` takes no lock of its own: start it under the orchestrator's lock for the card,

    python -I D:/NebulaWork/v2-overhaul/orchestrator/orchestrator.py run-with-lock --agent 10 --resources gpu -- python ...

and it refuses to start a game unless D:/NebulaWork/plan/gate.lock is there and names this agent (WAVE7_LOCK_AGENT,
default 10), so a run beside another holder's work cannot happen by mistake.

The matrix (CONFIGS): at 3840 x 2160, traced at the four presets with no upscaler and no frame generation (the owner's
north star is 4.167 ms, 240 pictures a second, there), DLSS Quality and Performance with Ray Reconstruction, traced
natively at 2560 x 1440 and 1920 x 1080, and Enhanced with ray tracing off. The stages (STAGES, a benchmark.tsv beside a
hard-linked copy of the pak's folder): the Comet Observatory, Good Egg, Beach Bowl, Buoy Base and Battlerock.

Each stage of each result is flagged where (FLAGS):
    limiter      the benchmark names something other than the card as what held the frame
    untimed      the card's time between the tracer's timed passes (gpu_buckets_ms.untimed) is over 0.000 ms, or was not
                 measured at all
    cpu-hidden   the render thread's frame has time no span explains (frame_breakdown.unexplained_ms over 0.000 ms)
    output       the picture was not the size asked for (a window the desktop clipped)
    incomplete   the run did not finish, or the stage has no frames
    device       the run's log says the card was lost (DEVICE REMOVED), whatever the result says

A result's figures are only ever read from the game's own benchmark.json: nothing is estimated. Exit codes: 0 done,
1 a run failed or a flag was raised (the table is still written), 2 the matrix could not be run (no lock, no bin, no pak).
"""
from __future__ import annotations

import argparse
import dataclasses
import datetime
import hashlib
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
TREE = HERE.parents[1]
GATE_LOCK = pathlib.Path("D:/NebulaWork/plan/gate.lock")
NORTH_STAR_MS = 1000.0 / 240.0
EXES = {"d3d12": "Nebula.exe", "vulkan": "NebulaVk.exe"}
RENDERERS = tuple(EXES)
# What a run's own folder needs from a bin folder besides the programs (D3D12 is the Agility runtime, when the build has it).
BESIDE = ("smg_game.dll", "smg_game_plain.dll", "nebula_import.dll", "D3D12")
ZERO_MS = 0.0005        # under this a figure reads 0.000 ms

# Good Egg, Beach Bowl, Buoy Base, Battlerock and the Observatory (benchmark.cpp kBuiltInStages' rows and names); the probe
# the format needs, as short as it may be.
STAGES = ("AstroGalaxy\t1\tstage\t10\n"
          "EggStarGalaxy\t1\tstage\t10\n"
          "HeavenlyBeachGalaxy\t1\tstage\t10\n"
          "OceanFloaterLandGalaxy\t1\tstage\t10\n"
          "BattleShipGalaxy\t1\tstage\t10\n"
          "BattleShipGalaxy\t1\tprobe\t1\n")
STAGE_TITLES = {"AstroGalaxy": "Observatory", "EggStarGalaxy": "Good Egg", "HeavenlyBeachGalaxy": "Beach Bowl",
                "OceanFloaterLandGalaxy": "Buoy Base", "BattleShipGalaxy": "Battlerock"}

_ALWAYS = ("GALAXY_VSYNC_INTERVAL=0", "GALAXY_FRAME_GENERATION=0", "GALAXY_DYNAMIC_RESOLUTION=0", "GALAXY_MAX_FPS=0")
# 3840 x 2160 fits only borderless on this desktop (a 4K window loses its title bar's lines: 3840 x 2130); the others are
# windows smaller than the desktop.
_4K = ("GALAXY_WINDOW_WIDTH=3840", "GALAXY_WINDOW_HEIGHT=2160", "GALAXY_DISPLAY_MODE=1")
_1440 = ("GALAXY_WINDOW_WIDTH=2560", "GALAXY_WINDOW_HEIGHT=1440", "GALAXY_DISPLAY_MODE=0")
_1080 = ("GALAXY_WINDOW_WIDTH=1920", "GALAXY_WINDOW_HEIGHT=1080", "GALAXY_DISPLAY_MODE=0")
_NATIVE = ("GALAXY_UPSCALER=off", "GALAXY_RAY_TRACING_DENOISER=built-in")


def _traced(preset: str) -> tuple:
    # The fifth preset (render_config.h RtPreset 4) has only rt_preset's name: 2.0.0's ray_tracing_quality never names it.
    if preset == "path_traced":
        return ("GALAXY_RAY_TRACING=1", "GALAXY_RT_PRESET=path_traced")
    return ("GALAXY_RAY_TRACING=1", f"GALAXY_RAY_TRACING_QUALITY={preset}")


class CannotRun(Exception):
    pass


@dataclasses.dataclass(frozen=True)
class Config:
    key: str
    title: str
    settings: tuple
    size: tuple             # the output asked for


CONFIGS = (
    Config("4k-native-low", "4K native, Low", _4K + _traced("low") + _NATIVE, (3840, 2160)),
    Config("4k-native-medium", "4K native, Medium", _4K + _traced("medium") + _NATIVE, (3840, 2160)),
    Config("4k-native-high", "4K native, High", _4K + _traced("high") + _NATIVE, (3840, 2160)),
    Config("4k-native-ultra", "4K native, Ultra", _4K + _traced("ultra") + _NATIVE, (3840, 2160)),
    # Path traced where the renderer path traces; elsewhere the game runs Ultra and says so, and the cell is flagged (mode).
    Config("4k-native-path-traced", "4K native, Path traced", _4K + _traced("path_traced") + _NATIVE, (3840, 2160)),
    Config("4k-dlss-quality", "4K DLSS Quality, RR, High", _4K + _traced("high") + ("GALAXY_UPSCALER=dlss", "GALAXY_TEMPORAL_QUALITY=quality",
                                                                                    "GALAXY_RAY_TRACING_DENOISER=dlss"), (3840, 2160)),
    Config("4k-dlss-performance", "4K DLSS Performance, RR, High", _4K + _traced("high") + ("GALAXY_UPSCALER=dlss", "GALAXY_TEMPORAL_QUALITY=performance",
                                                                                            "GALAXY_RAY_TRACING_DENOISER=dlss"), (3840, 2160)),
    Config("1440p-native-high", "1440p native, High", _1440 + _traced("high") + _NATIVE, (2560, 1440)),
    Config("1080p-native-high", "1080p native, High", _1080 + _traced("high") + _NATIVE, (1920, 1080)),
    Config("4k-enhanced-rt-off", "4K Enhanced, ray tracing off", _4K + ("GALAXY_RAY_TRACING=0", "GALAXY_ENHANCED_LIGHTING=1", "GALAXY_AMBIENT_OCCLUSION=1",
                                                                       "GALAXY_AA=smaa", "GALAXY_UPSCALER=off"), (3840, 2160)),
)
BY_KEY = {c.key: c for c in CONFIGS}
UPSCALERS = {"off": 0, "dlss": 3}           # settings.upscaler in benchmark.json
DRAWN = {"quality": 4.0 / 9.0, "performance": 0.25}  # the part of the output's pixels drawn, by the upscaler's quality
SOFTWARE_VENDOR = 0x1414                    # Microsoft Basic Render Driver
ADAPTER = "GeForce RTX"


def setting_of(config: Config, name: str, default: str = "") -> str:
    return next((v.split("=", 1)[1] for v in _ALWAYS + config.settings if v.split("=", 1)[0] == name), default)


def preset_asked(config: Config) -> str:
    """The ray tracing preset a cell asks for by name ('' where it names none)."""
    return setting_of(config, "GALAXY_RT_PRESET") or setting_of(config, "GALAXY_RAY_TRACING_QUALITY")


# ---- what the log says ran, in each measured window -------------------------------------------------------------------
# benchmark.cpp progress_line starts each item of the run: "[benchmark] 3/13 EggStarGalaxy your settings". Only the items
# labelled "your settings" are measured windows; the start, the probes (calibration) and "again" (thermal) are not. A state
# the log says once (the preset, the denoiser, the mode, the tracer's plan) holds from its line until the next: a window's
# states are the last said before it begins and each said inside it.
PROGRESS = re.compile(r"^\[benchmark\] (\d+)/(\d+) (\S+) (.+)$")
MEASURED_LABEL = "your settings"
STATES = {
    "preset": re.compile(r"^\[rt\] parts: preset (\w+)"),
    "denoiser": re.compile(r"^\[rt\] denoiser: (.*)$"),
    # render_config.cpp log_rt_mode
    "mode": re.compile(r"^\[rt\] mode: asked (\S+), runs (\S+) \(integrator ([\w-]+)\)(?:: (.*))?$"),
    # The tracer's plan (core/rt_glue.cpp, Agent 2's): one JSON object of what the mode asked maps to, said on each change:
    # {"mode", "integrator", "part_word", "internal": [w, h], "output": [w, h], "reconstruction", "samples": {...},
    #  "frame_generation"}.
    "plan": re.compile(r"^\[rt\] plan: (\{.*\})\s*$"),
}


def _state_value(name: str, match: re.Match):
    if name == "mode":
        asked, runs, integrator, why = match.groups()
        return {"asked": asked, "runs": runs, "integrator": integrator, "fallback": why or ""}
    if name == "plan":
        try:
            value = json.loads(match.group(1))
            return value if isinstance(value, dict) else {"unreadable": match.group(1)}
        except ValueError:
            return {"unreadable": match.group(1)}
    return match.group(1).strip()


def measured_windows(log: str) -> list:
    """[{stage, states: {name: [values in effect]}}] for each measured item, in the run's order."""
    windows, said, current = [], {name: None for name in STATES}, None
    for line in log.splitlines():
        progress = PROGRESS.match(line)
        if progress:
            current = None
            if progress.group(4).strip() == MEASURED_LABEL:
                current = {"stage": progress.group(3), "states": {n: ([said[n]] if said[n] is not None else []) for n in STATES}}
                windows.append(current)
            continue
        for name, pattern in STATES.items():
            m = pattern.match(line)
            if m:
                said[name] = _state_value(name, m)
                if current is not None:
                    current["states"][name].append(said[name])
    return windows


def window_flags(states: dict, config: Config) -> list:
    """What in one measured window is not what the cell asked for."""
    flags = []
    preset, denoiser = preset_asked(config), setting_of(config, "GALAXY_RAY_TRACING_DENOISER")
    if preset:
        found = sorted(set(states["preset"]))
        parts = ("ultra", "path_traced") if preset == "path_traced" else (preset,)   # path traced keeps the parts at Ultra's
        if not found or any(f.lower() not in parts for f in found):
            flags.append(f"preset: the log says {'; '.join(found) or 'nothing'} in the window, asked for {preset}")
        for mode in states["mode"]:
            if mode["asked"] != preset:
                flags.append(f"mode: asked {mode['asked']} in the window, the cell asked for {preset}")
            elif mode["runs"] != preset:
                flags.append(f"mode: runs {mode['runs']} (integrator {mode['integrator']}), asked for {preset}"
                             + (f": {mode['fallback']}" if mode["fallback"] else ""))
    if denoiser:
        found = sorted(set(states["denoiser"]))
        if not found or any(("own filters" in f) != (denoiser == "built-in") for f in found):
            flags.append(f"denoiser: the log says {'; '.join(found) or 'nothing'} in the window, asked for {denoiser}")
    for plan in states["plan"]:
        if "unreadable" in plan:
            flags.append(f"plan: unreadable: {plan['unreadable'][:80]}")
            continue
        if str(plan.get("frame_generation", "off")).lower() not in ("off", "0", "none"):
            flags.append(f"plan: frame generation {plan.get('frame_generation')} ran, asked for none")
        rec = str(plan.get("reconstruction", "")).lower()
        if denoiser == "built-in" and rec and ("rr" in rec or "reconstruction" in rec):
            flags.append(f"plan: reconstruction {plan.get('reconstruction')}, asked for the built-in filters")
    return flags


def attribution(states: dict) -> dict:
    """What ran in one window, for the table: the last of each state said by its end."""
    last = {name: (values[-1] if values else None) for name, values in states.items()}
    return {"preset": last["preset"], "denoiser": last["denoiser"], "mode": last["mode"], "plan": last["plan"]}


def stage_names(stages: str) -> list:
    """The stages a benchmark.tsv asks for, in its order, without its probes."""
    rows = [line.split("\t") for line in stages.splitlines() if line.strip() and not line.startswith("#")]
    return [r[0] for r in rows if len(r) > 2 and r[2] == "stage"]


def chosen_stages(names: str, seconds: int) -> str:
    """A benchmark.tsv of some of STAGES' stages, named by their titles or their own names, with the probe the format needs."""
    known = {title.lower(): stage for stage, title in STAGE_TITLES.items()} | {stage.lower(): stage for stage in STAGE_TITLES}
    asked = [n.strip() for n in names.split(",") if n.strip()]
    unknown = [n for n in asked if n.lower() not in known]
    if unknown or not asked:
        raise CannotRun(f"no such stage: {', '.join(unknown) or 'none named'} (there are {', '.join(STAGE_TITLES.values())})")
    found = [known[n.lower()] for n in asked]
    return "".join(f"{stage}\t1\tstage\t{seconds}\n" for stage in found) + f"{found[-1]}\t1\tprobe\t1\n"


# ---- reading a result ------------------------------------------------------------------------------------------------

def _num(value):
    return float(value) if isinstance(value, (int, float)) and not isinstance(value, bool) else None


def scene_row(scene: dict) -> dict:
    """One stage of a benchmark.json, the figures the table shows. A figure the game did not write is None."""
    measures = scene.get("measures") or {}
    buckets = measures.get("gpu_buckets_ms") or None
    breakdown = measures.get("frame_breakdown") or {}
    frame = scene.get("frame_ms") or {}
    cpu = scene.get("cpu_ms") or {}
    tracer = scene.get("tracer_passes") or {}
    passes = scene.get("gpu_passes") or {}
    return {
        "stage": scene.get("stage", "?"),
        "frames": scene.get("frames"),
        "fps": _num(scene.get("average_fps")),
        "frame_ms": _num(frame.get("average")),
        "frame_p50_ms": _num(frame.get("p50")),
        "frame_p99_ms": _num(frame.get("p99")),
        "pipelines_built": _num((scene.get("work") or {}).get("pipelines_built")),
        "gpu_ms": _num((scene.get("gpu_ms") or {}).get("average")),
        "limiter": scene.get("limiter"),
        "render_cpu_ms": _num((cpu.get("render") or {}).get("average")),
        "game_cpu_ms": _num((cpu.get("game") or {}).get("average")),
        "untimed_gpu_ms": _num(buckets.get("untimed")) if isinstance(buckets, dict) else None,
        "unexplained_cpu_ms": _num(breakdown.get("unexplained_ms")),
        "buckets_ms": {k: _num(v) for k, v in buckets.items()} if isinstance(buckets, dict) else None,
        "tracer_passes_ms": {k: _num((v or {}).get("average")) for k, v in tracer.items()},
        "gpu_passes_ms": {k: _num((v or {}).get("average")) for k, v in passes.items()},
        "output": list(scene.get("output") or []),
        "pixels": _num(scene.get("pixels")),
        "faults": list(measures.get("faults") or []),
        "settings_held": scene.get("settings_held"),
        "output_moved": scene.get("output_moved"),
    }


def flags_of(row: dict, config: Config, traced: bool) -> list:
    """What is wrong with one stage's figures, by the rules of the module's docstring."""
    flags = []
    if not row.get("frames"):
        flags.append("incomplete: no frames")
    if row.get("limiter") != "gpu":
        flags.append(f"limiter: {row.get('limiter')}")
    untimed = row.get("untimed_gpu_ms")
    if traced:
        if untimed is None:
            flags.append("untimed: not measured")
        elif untimed > ZERO_MS:
            flags.append(f"untimed: {untimed:.3f} ms")
    hidden = row.get("unexplained_cpu_ms")
    if hidden is not None and hidden > ZERO_MS:
        flags.append(f"cpu-hidden: {hidden:.3f} ms")
    if list(row.get("output") or []) != list(config.size):
        flags.append(f"output: {'x'.join(str(v) for v in row.get('output') or []) or 'none'} not {config.size[0]}x{config.size[1]}")
    if row.get("frames") and not row.get("frame_ms"):
        flags.append("incomplete: no frame time")
    if row.get("settings_held") is not True:
        flags.append(f"settings: the game says they were not held (settings_held {row.get('settings_held')})")
    if row.get("output_moved") is not False:
        flags.append(f"output: the window changed while the stage was measured (output_moved {row.get('output_moved')})")
    upscaler, share = setting_of(config, "GALAXY_UPSCALER", "off"), 1.0
    if upscaler != "off":
        share = DRAWN[setting_of(config, "GALAXY_TEMPORAL_QUALITY", "quality")]
    pixels, whole = row.get("pixels"), config.size[0] * config.size[1]
    if pixels is None or abs(pixels / whole - share) > 0.01:
        flags.append(f"pixels: {'not stated' if pixels is None else f'{pixels / whole:.3f} of the output'}, the setting draws {share:.3f}")
    if traced and not any(v for v in (row.get("tracer_passes_ms") or {}).values()):
        flags.append("untraced: the tracer ran no timed pass")
    # What the game itself says is not whole about the window (measures.faults: e.g. "the tracer timed 632 of 980
    # frames", frames shown untraced that lift the average), even where it still calls the run complete.
    for fault in row.get("faults") or []:
        flags.append(f"game fault: {fault}")
    built = row.get("pipelines_built")
    if built:
        flags.append(f"pipelines built in the window: {built:g}")
    # The card cannot do more work a frame than the frame lasts: an average card time over the frame time means frames
    # that carried no card work of their own were counted (the median frame is then the honest figure).
    gpu, frame = row.get("gpu_ms"), row.get("frame_ms")
    if gpu is not None and frame is not None and gpu > frame * 1.05:
        flags.append(f"card time {gpu:.3f} ms over the frame's {frame:.3f} ms (median frame {row.get('frame_p50_ms') or 0:.3f} ms)")
    return flags


def cell_flags(data: dict, log: str, config: Config, stages: str, adapter: str) -> list:
    """What in a whole result is not what the cell asked for."""
    flags, settings, device = [], data.get("settings") or {}, data.get("device") or {}
    wanted = {"upscaler": UPSCALERS[setting_of(config, "GALAXY_UPSCALER", "off")], "frame_generation": 0, "vsync_interval": 0, "max_fps": 0,
              "display_mode": int(setting_of(config, "GALAXY_DISPLAY_MODE"))}
    for name, value in wanted.items():
        if settings.get(name) != value:
            flags.append(f"settings: {name} is {settings.get(name)}, asked for {value}")
    if device.get("vendor_id") == SOFTWARE_VENDOR or adapter.lower() not in str(device.get("gpu")).lower():
        flags.append(f"adapter: {device.get('gpu')}, not one named {adapter!r}")
    runs = data.get("runs") or []
    yours = next((r for r in runs if r.get("part") == "yours"), runs[0] if runs else {})
    measured, asked = [s.get("stage") for s in yours.get("scenes") or []], stage_names(stages)
    if measured != asked:
        flags.append(f"incomplete: the stages measured are {measured}, asked for {asked}")
    # benchmark.json does not name the tracer's preset, its denoiser or its mode. The log does, in each measured window
    # (read_cell judges each stage by its own window; the start and the probes before it are not what was measured).
    if log.strip() and (preset_asked(config) or setting_of(config, "GALAXY_RAY_TRACING_DENOISER")):
        windows = measured_windows(log)
        if not windows:
            flags.append("log: no measured window is marked ([benchmark] N/M STAGE your settings): what ran is not shown")
        elif [w["stage"] for w in windows] != measured:
            flags.append(f"log: the measured windows are {[w['stage'] for w in windows]}, the result's stages {measured}")
    return flags


def read_cell(work: pathlib.Path, config: Config, renderer: str, stages: str | None = None, adapter: str = ADAPTER) -> dict:
    """One run's folder into its cell of the matrix."""
    result, log = work / "benchmark.json", work / "run.log"
    cell = {"config": config.key, "renderer": renderer, "status": "missing", "failure": "", "rows": [], "flags": []}
    text = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
    lost = len(re.findall(r"DEVICE.REMOVED|DXGI_ERROR_DEVICE_REMOVED|VK_ERROR_DEVICE_LOST", text))
    identity = work / "identity.json"
    if identity.is_file():
        cell["identity"] = json.loads(identity.read_text(encoding="utf-8"))
        stages = stages or cell["identity"].get("stages")
    meta = work / "meta.json"
    if meta.is_file():
        cell.update({k: v for k, v in json.loads(meta.read_text(encoding="utf-8")).items() if k in ("exit", "seconds", "machine_busy_percent", "command")})
    if cell.get("exit") != 0:
        cell["flags"].append(f"exit: the game ended with {cell.get('exit', 'no record of how')}")
    if not result.is_file():
        cell["failure"] = f"no benchmark.json (exit {cell.get('exit')})"
        cell["flags"].append("incomplete: no result")
    else:
        data = json.loads(result.read_text(encoding="utf-8"))
        cell["status"], cell["failure"] = data.get("status"), data.get("failure", "")
        cell["device"] = (data.get("device") or {}).get("gpu")
        cell["backend"] = data.get("backend")
        runs = data.get("runs") or []
        yours = next((r for r in runs if r.get("part") == "yours"), runs[0] if runs else {})
        traced = "GALAXY_RAY_TRACING=1" in config.settings
        windows = measured_windows(text)
        for at, scene in enumerate(yours.get("scenes") or []):
            row = scene_row(scene)
            row["flags"] = flags_of(row, config, traced)
            # what ran in this stage's own window (its preset, denoiser, mode and the tracer's plan)
            window = windows[at] if at < len(windows) and windows[at]["stage"] == row["stage"] else None
            if window is not None:
                row["ran"] = attribution(window["states"])
                if traced and text.strip():
                    row["flags"] += window_flags(window["states"], config)
            row["north_star_gap_ms"] = None if row["frame_ms"] is None else row["frame_ms"] - NORTH_STAR_MS
            cell["rows"].append(row)
        if cell["status"] != "complete":
            cell["flags"].append(f"incomplete: status {cell['status']} {cell['failure']}".strip())
        if not cell["rows"]:
            cell["flags"].append("incomplete: no stage measured")
        if data.get("backend") and data.get("backend") != renderer:
            cell["flags"].append(f"backend: the result says {data.get('backend')}")
        cell["flags"] += cell_flags(data, text, config, stages or STAGES, adapter)
    if lost:
        cell["flags"].append(f"device: {lost} lines of a lost card in run.log")
    return cell


# ---- running ---------------------------------------------------------------------------------------------------------

def lock_is_ours() -> str:
    """'' when the card's lock is held by this agent, else why not."""
    agent = os.environ.get("WAVE7_LOCK_AGENT", "10")
    if not GATE_LOCK.exists():
        return f"{GATE_LOCK} is not held: run this under orchestrator.py run-with-lock --resources gpu"
    texts = []
    for part in ([GATE_LOCK] if GATE_LOCK.is_file() else sorted(p for p in GATE_LOCK.iterdir() if p.is_file())):
        texts.append(part.read_text(encoding="utf-8", errors="replace"))
    said = "\n".join(texts)
    if not re.search(rf'("agent"\s*:\s*{agent}\b)|(\ba{agent}\b)|(agent[- ]?{agent}\b)|(rwl-a{agent}-)', said):
        return f"{GATE_LOCK} is held by someone else: {said[:200]!r}"
    return ""


def assemble(bin_folder: pathlib.Path, target: pathlib.Path) -> str:
    """The run's own copy of the programs (hard links where it can), and a hash of what they are."""
    h = hashlib.sha256()
    target.mkdir(parents=True, exist_ok=True)
    for name in tuple(EXES.values()) + BESIDE:
        source = bin_folder / name
        if not source.exists():
            # The benchmark applies no mod: the host loads smg_game_plain.dll alone.
            if name in ("NebulaVk.exe", "D3D12", "nebula_import.dll", "smg_game.dll"):
                continue
            raise CannotRun(f"{source} is missing")
        if source.is_dir():
            shutil.rmtree(target / name, ignore_errors=True)
            shutil.copytree(source, target / name)
            continue
        h.update(name.encode() + hashlib.sha256(source.read_bytes()).digest())
        (target / name).unlink(missing_ok=True)
        try:
            os.link(source, target / name)
        except OSError:
            shutil.copy2(source, target / name)
    return h.hexdigest()


def whole_hash(path: pathlib.Path) -> str:
    h = hashlib.sha256()
    with open(path, "rb") as f:
        while part := f.read(16 << 20):
            h.update(part)
    return h.hexdigest()


def stage_folder(pak: pathlib.Path, out: pathlib.Path, stages: str) -> pathlib.Path:
    """The pak's folder again by hard links, with the matrix's own benchmark.tsv beside it."""
    folder = out / "data"
    # The same file by a hard link, or else a copy of the same bytes: a pak cooked again can have the old one's size.
    here = folder / "game.pak"
    if not here.is_file() or not (here.samefile(pak) or (here.stat().st_size == pak.stat().st_size and whole_hash(here) == whole_hash(pak))):
        shutil.rmtree(folder, ignore_errors=True)
        folder.mkdir(parents=True)
        for item in pak.parent.iterdir():
            if item.is_file() and item.name != "benchmark.tsv":
                try:
                    os.link(item, folder / item.name)
                except OSError:
                    shutil.copy2(item, folder / item.name)
    (folder / "benchmark.tsv").unlink(missing_ok=True)
    (folder / "benchmark.tsv").write_text(stages, encoding="utf-8", newline="\n")
    return folder / "game.pak"


sys.path.append(str(TREE / "tools" / "fleet"))
import background  # noqa: E402  (silent and unseen while the background mode is on)


def machine_times() -> tuple | None:
    """(idle, busy) of the whole machine in 100 ns units (GetSystemTimes), None off Windows."""
    if os.name != "nt":
        return None
    import ctypes
    idle, kernel, user = (ctypes.c_ulonglong() for _ in range(3))
    if not ctypes.windll.kernel32.GetSystemTimes(ctypes.byref(idle), ctypes.byref(kernel), ctypes.byref(user)):
        return None
    return idle.value, kernel.value + user.value - idle.value


def run_cell(bins: pathlib.Path, pak: pathlib.Path, out: pathlib.Path, config: Config, renderer: str, vendor: pathlib.Path,
             minutes: float, say=None, identity: dict | None = None, adapter: str = ADAPTER) -> dict:
    say = say or (lambda line: print(line, flush=True))
    work = out / "cells" / f"{config.key}-{renderer}"
    shutil.rmtree(work, ignore_errors=True)
    (work / "settings").mkdir(parents=True)
    if identity:
        (work / "identity.json").write_text(json.dumps(identity, indent=1), encoding="utf-8")
    appdata = work / "appdata"
    if vendor.is_dir():
        shutil.copytree(vendor, appdata / "Nebula" / "vendor")
    else:
        appdata.mkdir()
    subprocess.run([sys.executable, "-I", str(TREE / "tools" / "verify" / "settings_args.py"), str(work / "settings"), *_ALWAYS, *config.settings],
                   check=True)
    command = [str(bins / EXES[renderer]), "--pak", str(pak), "--benchmark", "1", "--benchmark-out", str(work / "benchmark.json"),
               "--settings", str(work / "settings"), "--crash-dumps", str(work), "--no-focus", "1"]
    env = {k: v for k, v in os.environ.items() if not k.startswith(("GALAXY_", "NEBULA_", "GIT_"))}
    env["LOCALAPPDATA"] = str(appdata)
    started, before = time.monotonic(), machine_times()
    with open(work / "run.log", "wb") as log:
        game = background.game(command, stdout=log, stderr=subprocess.STDOUT, env=env, cwd=str(bins))
        try:
            code = game.wait(timeout=minutes * 60.0)
        except subprocess.TimeoutExpired:
            game.kill()
            game.wait()
            code = "timeout"
    seconds = time.monotonic() - started
    after = machine_times()
    # The whole machine's processors busy over the run, the game's own share included: other work beside the game shows as
    # a figure well over what the game alone takes, and its render-thread times are read against it.
    busy = None if not (before and after) else round(100.0 * (after[1] - before[1]) / max(1, (after[0] - before[0]) + (after[1] - before[1])), 1)
    (work / "meta.json").write_text(json.dumps({"exit": code, "seconds": round(seconds, 1), "machine_busy_percent": busy, "command": command},
                                               indent=1), encoding="utf-8")
    cell = read_cell(work, config, renderer, adapter=adapter)
    say(f"{config.key:22} {renderer:7} exit {code} {seconds:6.0f} s  machine busy {busy}%  {cell['status']}  {len(cell['rows'])} stages  "
        f"{'; '.join(sorted(set(f.split(':')[0] for r in cell['rows'] for f in r['flags']) | set(f.split(':')[0] for f in cell['flags']))) or 'no flags'}")
    return cell


def identity_of(about: dict, config: Config) -> dict:
    """What a cell's figures are the figures of."""
    return {k: about.get(k) for k in ("bin_hash", "pak_sha256", "stages")} | {"settings": list(_ALWAYS + config.settings)}


def collect(out: pathlib.Path, label: str, extra: dict | None = None) -> dict:
    """The cells the last run asked for (about.json `asked`); without one, every cell there is."""
    about = json.loads((out / "about.json").read_text(encoding="utf-8")) if (out / "about.json").is_file() else {}
    asked = about.get("asked")
    cells = []
    for config in CONFIGS:
        for renderer in RENDERERS:
            name = f"{config.key}-{renderer}"
            work = out / "cells" / name
            if asked is not None and name not in asked:
                continue
            if work.is_dir():
                cell = read_cell(work, config, renderer, about.get("stages"), about.get("adapter", ADAPTER))
                if asked is not None and cell.get("identity") != identity_of(about, config):
                    cell["flags"].append("identity: measured with other programs, data, stages or settings than this run names")
                cells.append(cell)
            elif asked is not None:
                cells.append({"config": config.key, "renderer": renderer, "status": "missing", "failure": "", "rows": [],
                              "flags": ["incomplete: asked for and not run"]})
    matrix = {"tool": "wave7_perf_matrix", "label": label, "made_utc": datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ"),
              "north_star_ms": round(NORTH_STAR_MS, 3), "cells": cells}
    if about:
        matrix["about"] = about
    if extra:
        matrix.update(extra)
    return matrix


# ---- tables ----------------------------------------------------------------------------------------------------------

def _f(value, digits=3) -> str:
    return "—" if value is None else f"{value:.{digits}f}"


def table_md(matrix: dict) -> str:
    lines = [f"# Performance matrix: {matrix['label']}", "",
             f"Made {matrix['made_utc']}. North star: {matrix['north_star_ms']} ms (240 fps). Every figure is the game's own "
             "benchmark.json (average over the stage's window). `untimed` = GPU time between the tracer's timed passes; "
             "`cpu hidden` = render-thread time no span explains. `machine busy`: every processor of the machine over the run, "
             "the game's own share included (other agents' builds share this machine).", ""]
    about = matrix.get("about") or {}
    for key in ("commit", "bin_hash", "pak", "pak_sha256", "machine"):
        if key in about:
            lines.append(f"- {key}: `{about[key]}`")
    lines += ["", "| config | renderer | stage | fps | frame ms | p99 ms | gpu ms | vs 4.167 | limiter | render cpu ms | untimed gpu ms | cpu hidden ms | output | machine busy | flags |",
              "|---|---|---|---:|---:|---:|---:|---:|---|---:|---:|---:|---|---:|---|"]
    for cell in matrix["cells"]:
        if not cell["rows"]:
            lines.append(f"| {cell['config']} | {cell['renderer']} | — | | | | | | | | | | | | {'; '.join(cell['flags'])} |")
        for row in cell["rows"]:
            gap = row.get("north_star_gap_ms")
            lines.append(f"| {cell['config']} | {cell['renderer']} | {STAGE_TITLES.get(row['stage'], row['stage'])} | {_f(row['fps'], 1)} | "
                         f"{_f(row['frame_ms'])} | {_f(row['frame_p99_ms'])} | {_f(row['gpu_ms'])} | {'—' if gap is None else f'{gap:+.3f}'} | "
                         f"{row['limiter']} | {_f(row['render_cpu_ms'])} | {_f(row['untimed_gpu_ms'])} | {_f(row['unexplained_cpu_ms'])} | "
                         f"{'x'.join(str(v) for v in row['output'])} | {_f(cell.get('machine_busy_percent'), 0)}% | "
                         f"{'; '.join(row['flags'] + cell['flags']) or '—'} |")
    order = ("async_simulation", "visibility", "top_level", "surface", "world_cache", "direct_light", "paths", "water", "volume",
             "finish", "denoise", "post", "untimed", "async", "frame")
    lines += ["", "## Card time by bucket (ms, average; the game's gpu_buckets_ms)", "",
              "| config | renderer | stage | " + " | ".join(order) + " |", "|---|---|---|" + "---:|" * len(order)]
    for cell in matrix["cells"]:
        for row in cell["rows"]:
            b = row.get("buckets_ms")
            if b:
                lines.append(f"| {cell['config']} | {cell['renderer']} | {STAGE_TITLES.get(row['stage'], row['stage'])} | "
                             + " | ".join(_f(b.get(k)) for k in order) + " |")
    lines += ["", "## What ran, by stage (the log in each measured window)", "",
              "| config | renderer | stage | preset | mode asked | mode run | integrator | fallback | denoiser | plan |", "|---|---|---|---|---|---|---|---|---|---|"]
    for cell in matrix["cells"]:
        for row in cell["rows"]:
            ran = row.get("ran") or {}
            mode = ran.get("mode") or {}
            plan = ran.get("plan")
            lines.append(f"| {cell['config']} | {cell['renderer']} | {STAGE_TITLES.get(row['stage'], row['stage'])} | {ran.get('preset') or '—'} | "
                         f"{mode.get('asked', '—')} | {mode.get('runs', '—')} | {mode.get('integrator', '—')} | {mode.get('fallback') or '—'} | "
                         f"{ran.get('denoiser') or '—'} | {json.dumps(plan, sort_keys=True) if plan else 'not stated'} |")
    lines += ["", "## Tracer passes (ms, average)", ""]
    for cell in matrix["cells"]:
        for row in cell["rows"]:
            passes = row.get("tracer_passes_ms") or {}
            if passes:
                top = sorted(passes.items(), key=lambda kv: -(kv[1] or 0.0))
                lines.append(f"- {cell['config']} {cell['renderer']} {STAGE_TITLES.get(row['stage'], row['stage'])}: "
                             + ", ".join(f"{k} {_f(v)}" for k, v in top))
    return "\n".join(lines) + "\n"


def compare(before: dict, after: dict, slower_percent: float = 3.0) -> tuple:
    """Each (config, renderer, stage) of either, the frame and card time before and after, and the faults: a stage slower by more than
    `slower_percent`, one measured on one side only, a flagged figure, or nothing compared at all."""
    index = {(c["config"], c["renderer"], r["stage"]): r for c in before["cells"] for r in c["rows"]}
    rows = []
    for cell in after["cells"]:
        for r in cell["rows"]:
            b = index.get((cell["config"], cell["renderer"], r["stage"]))
            delta = None if (b is None or b.get("frame_ms") is None or r.get("frame_ms") is None) else r["frame_ms"] - b["frame_ms"]
            rows.append({"config": cell["config"], "renderer": cell["renderer"], "stage": r["stage"],
                         "before_ms": None if b is None else b.get("frame_ms"), "after_ms": r.get("frame_ms"), "delta_ms": delta,
                         "before_gpu_ms": None if b is None else b.get("gpu_ms"), "after_gpu_ms": r.get("gpu_ms"),
                         "after_limiter": r.get("limiter"), "after_flags": r.get("flags", []) + cell.get("flags", [])})
    faults = []
    there = {(x["config"], x["renderer"], x["stage"]) for x in rows}
    for x in rows:
        name = f"{x['config']} {x['renderer']} {STAGE_TITLES.get(x['stage'], x['stage'])}"
        if x["delta_ms"] is None:
            faults.append(f"{name}: not measured before")
        elif x["delta_ms"] > x["before_ms"] * slower_percent / 100.0:
            faults.append(f"{name}: slower by {x['delta_ms']:.3f} ms ({100.0 * x['delta_ms'] / x['before_ms']:.1f}%)")
        if x["after_flags"]:
            faults.append(f"{name}: flagged after")
    for c in before["cells"]:
        faults += [f"{c['config']} {c['renderer']} {STAGE_TITLES.get(r['stage'], r['stage'])}: flagged before" for r in c["rows"]
                   if r.get("flags") or c.get("flags")]
    faults += [f"{' '.join(k)}: not measured after" for k in index if k not in there]
    faults += [f"{c['config']} {c['renderer']}: no stage measured" for m in (before, after) for c in m["cells"] if not c["rows"]]
    if not any(x["delta_ms"] is not None for x in rows):
        faults.append("nothing was compared")
    lines = [f"# {before['label']} against {after['label']}", "",
             "| config | renderer | stage | before ms | after ms | delta ms | before gpu | after gpu | after vs 4.167 | after limiter | after flags |",
             "|---|---|---|---:|---:|---:|---:|---:|---:|---|---|"]
    for x in rows:
        gap = None if x["after_ms"] is None else x["after_ms"] - NORTH_STAR_MS
        delta = "—" if x["delta_ms"] is None else f"{x['delta_ms']:+.3f}"
        lines.append(f"| {x['config']} | {x['renderer']} | {STAGE_TITLES.get(x['stage'], x['stage'])} | {_f(x['before_ms'])} | {_f(x['after_ms'])} | "
                     f"{delta} | "
                     f"{_f(x['before_gpu_ms'])} | {_f(x['after_gpu_ms'])} | {'—' if gap is None else f'{gap:+.3f}'} | {x['after_limiter']} | "
                     f"{'; '.join(x['after_flags']) or '—'} |")
    lines += ["", "## Faults", ""] + ([f"- {f}" for f in faults] or ["None."])
    return "\n".join(lines) + "\n", {"before": before["label"], "after": after["label"], "rows": rows, "faults": faults}


# ---- self-test -------------------------------------------------------------------------------------------------------

def made_result(config: Config, renderer: str, fault: str = "") -> dict:
    """A benchmark.json as the game writes it (schema 4), every stage clean unless `fault` plants one."""
    scenes = []
    for line in STAGES.splitlines():
        stage, _, kind, _ = line.split("\t")
        if kind != "stage":
            continue
        buckets = {k: 0.1 for k in ("async_simulation", "visibility", "top_level", "surface", "world_cache", "direct_light", "paths", "water",
                                    "volume", "finish", "denoise", "post")}
        buckets.update(untimed=0.0, frame=1.2, async_=0.0)
        scene = {"stage": stage, "scenario": 1, "output": list(config.size), "pixels": float(config.size[0] * config.size[1]), "frames": 2000,
                 "settings_held": True, "output_moved": False, "average_fps": 200.0, "frame_ms": {"average": 5.0, "p99": 6.0}, "limiter": "gpu", "gpu_ms": {"average": 4.9},
                 "cpu_ms": {"render": {"average": 1.0}, "game": {"average": 0.5}},
                 "tracer_passes": {"paths": {"average": 1.1, "worst": 2.0}},
                 "measures": {"gpu_buckets_ms": buckets, "frame_breakdown": {"unexplained_ms": 0.0, "explained": True}, "faults": []}}
        if fault == "limiter" and stage == "HeavenlyBeachGalaxy":
            scene["limiter"] = "render thread"
        if fault == "untimed" and stage == "BattleShipGalaxy":
            scene["measures"]["gpu_buckets_ms"]["untimed"] = 0.004
        if fault == "no-buckets" and stage == "EggStarGalaxy":
            scene["measures"]["gpu_buckets_ms"] = None
        if fault == "hidden" and stage == "AstroGalaxy":
            scene["measures"]["frame_breakdown"]["unexplained_ms"] = 0.31
        if fault == "clipped":
            scene["output"] = [3840, 2130]
        if fault == "empty" and stage == "OceanFloaterLandGalaxy":
            scene["frames"] = 0
        if fault == "untraced" and stage == "AstroGalaxy":
            # As Vulkan's Observatory read on 12-15: a third of the frames shown without the tracer lift the average.
            scene["measures"]["faults"] = ["the tracer timed 632 of 980 frames"]
            scene.update(frame_ms={"average": 3.3, "p50": 5.0, "p99": 6.0}, average_fps=300.0)
        if fault == "pipelines" and stage == "EggStarGalaxy":
            scene["work"] = {"pipelines_built": 72}
        scenes.append(scene)
    status = "aborted" if fault == "aborted" else "complete"
    settings = {"upscaler": 0, "frame_generation": 0, "vsync_interval": 0, "max_fps": 0.0, "display_mode": 1}
    device = {"gpu": "NVIDIA GeForce RTX 5090", "vendor_id": 0x10DE}
    if fault == "upscaled":
        settings["upscaler"] = 3
    if fault == "other-card":
        device = {"gpu": "Microsoft Basic Render Driver", "vendor_id": SOFTWARE_VENDOR}
    if fault == "stage-missing":
        scenes.pop()
    if fault == "stage-twice":
        scenes[4] = json.loads(json.dumps(scenes[3]))
    if fault == "fewer-pixels":
        scenes[2]["pixels"] /= 4
    if fault == "not-held":
        scenes[1]["settings_held"] = False
    if fault == "no-passes":
        scenes[1]["tracer_passes"] = {}
    return {"schema": 4, "settings": settings, "status": status, "failure": "stopped" if status != "complete" else "", "backend": renderer,
            "device": device, "runs": [{"part": "yours", "scenes": scenes}]}


def self_test() -> int:
    config = BY_KEY["4k-native-high"]
    refused = 0
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)

        def cell_for(fault: str, log: str = "") -> dict:
            work = root / fault
            shutil.rmtree(work, ignore_errors=True)
            work.mkdir()
            if fault != "no-result":
                (work / "benchmark.json").write_text(json.dumps(made_result(config, "d3d12", fault)), encoding="utf-8")
            (work / "run.log").write_text(log, encoding="utf-8")
            (work / "meta.json").write_text(json.dumps({"exit": 3221225477 if fault == "crash-at-end" else 0}), encoding="utf-8")
            return read_cell(work, config, "d3d12")

        clean = cell_for("")
        bad = [f for r in clean["rows"] for f in r["flags"]] + clean["flags"]
        if bad or len(clean["rows"]) != 5:
            print(f"self-test: a clean result is flagged: {bad}")
            return 1
        planted = {"limiter": "limiter", "untimed": "untimed", "no-buckets": "untimed", "hidden": "cpu-hidden", "clipped": "output",
                   "empty": "incomplete", "aborted": "incomplete", "no-result": "incomplete", "untraced": "game fault",
                   "pipelines": "pipelines built", "upscaled": "settings", "other-card": "adapter", "stage-missing": "incomplete",
                   "stage-twice": "incomplete", "fewer-pixels": "pixels", "not-held": "settings", "no-passes": "untraced", "crash-at-end": "exit"}
        for fault, flag in planted.items():
            cell = cell_for(fault)
            flags = [f for r in cell["rows"] for f in r["flags"]] + cell["flags"]
            if not any(f.startswith(flag) for f in flags):
                print(f"self-test: planted fault '{fault}' was not flagged as {flag}: {flags}")
                return 1
            refused += 1
        untraced = cell_for("untraced")
        if not any(f.startswith("card time") for r in untraced["rows"] for f in r["flags"]):
            print("self-test: a card time over the frame time was not flagged")
            return 1
        refused += 1
        stage_ids = stage_names(STAGES)

        def run_log(before: str, inside: str = "", calibration: str = "") -> str:
            """A log as the benchmark leaves it: the start, a probe (calibration), then each stage's measured window."""
            text = before + "[benchmark] 1/7 BattleShipGalaxy probe\n" + calibration
            for i, stage in enumerate(stage_ids):
                text += f"[benchmark] {i + 2}/7 {stage} your settings\n" + (inside if i == 2 else "")
            return text + "[benchmark] complete: result written\n"

        good = "[rt] parts: preset high (x)\n[rt] denoiser: the tracer's own filters\n"
        mode = "[rt] mode: asked high, runs high (integrator real-time)\n"
        plan_ok = '[rt] plan: {"mode": "high", "integrator": "real-time", "reconstruction": "built-in", "frame_generation": "off"}\n'
        cases = (
            (run_log(good), None),
            (run_log(good + mode + plan_ok), None),
            # calibration says another preset and DLSS RR: not what was measured, so no flag (the whole-log check flagged it)
            (run_log(good, calibration="[rt] parts: preset low (x)\n[rt] denoiser: DLSS RR\n" + good), None),
            (run_log(good.replace("high", "ultra")), "preset"),
            (run_log(good, inside="[rt] parts: preset low (x)\n"), "preset"),
            (run_log(good.replace("the tracer's own filters", "DLSS RR")), "denoiser"),
            (run_log(good, inside="[rt] denoiser: DLSS RR\n"), "denoiser"),
            (run_log(good + "[rt] mode: asked high, runs ultra (integrator real-time)\n"), "mode"),
            (run_log(good + plan_ok.replace('"off"', '"dlss"')), "plan"),
            (run_log(good + plan_ok.replace('"built-in"', '"dlss-rr"')), "plan"),
            (run_log(good + "[rt] plan: {not json}\n"), "plan"),
            (good, "log: no measured window"),
            ("[boot] x\n", "log: no measured window"),
        )
        for log, flag in cases:
            cell = cell_for("", log)
            flags = [f for r in cell["rows"] for f in r["flags"]] + cell["flags"]
            if (flag is None and flags) or (flag and not any(f.startswith(flag) for f in flags)):
                print(f"self-test: the log {log!r} gives {flags}, expected {flag}")
                return 1
        refused += sum(1 for _, flag in cases if flag)
        # Path traced asked: where Ultra ran instead the stage is flagged with the reason; where it ran, not.
        pt = BY_KEY["4k-native-path-traced"]
        pt_work = root / "pt"
        pt_work.mkdir()
        (pt_work / "benchmark.json").write_text(json.dumps(made_result(pt, "d3d12")), encoding="utf-8")
        (pt_work / "meta.json").write_text('{"exit": 0}', encoding="utf-8")
        pt_good = "[rt] parts: preset ultra (x)\n[rt] denoiser: the tracer's own filters\n"
        for said, flag in (("[rt] mode: asked path_traced, runs path_traced (integrator path)\n", None),
                           ("[rt] mode: asked path_traced, runs ultra (integrator real-time): this renderer does not path trace, Ultra runs\n", "mode: runs ultra")):
            (pt_work / "run.log").write_text(run_log(pt_good + said), encoding="utf-8")
            cell = read_cell(pt_work, pt, "d3d12")
            flags = [f for r in cell["rows"] for f in r["flags"]] + cell["flags"]
            if (flag is None and flags) or (flag and not any(f.startswith(flag) for f in flags)):
                print(f"self-test: path traced {said!r} gives {flags}, expected {flag}")
                return 1
            if flag is None and cell["rows"][0].get("ran", {}).get("mode", {}).get("integrator") != "path":
                print("self-test: the stage's own mode is not attributed")
                return 1
        refused += 1
        lost = cell_for("", "[d3d12] DXGI_ERROR_DEVICE_REMOVED 0x887a0006\n")
        if not any(f.startswith("device") for f in lost["flags"]):
            print("self-test: a lost card in the log was not flagged")
            return 1
        refused += 1
        # The RT-off row has no tracer: no bucket table is no fault there.
        off = root / "off"
        off.mkdir()
        result = made_result(BY_KEY["4k-enhanced-rt-off"], "d3d12", "no-buckets")
        (off / "benchmark.json").write_text(json.dumps(result), encoding="utf-8")
        (off / "meta.json").write_text('{"exit": 0}', encoding="utf-8")
        if any(f.startswith("untimed") for r in read_cell(off, BY_KEY["4k-enhanced-rt-off"], "d3d12")["rows"] for f in r["flags"]):
            print("self-test: ray tracing off is flagged for a tracer table it cannot have")
            return 1
        # The tables: both come out, and a delta is the after less the before.
        before = {"label": "before", "made_utc": "x", "north_star_ms": 4.167, "cells": [clean]}
        slower = json.loads(json.dumps(clean))
        for r in slower["rows"]:
            r["frame_ms"] += 1.0
        after = {"label": "after", "made_utc": "x", "north_star_ms": 4.167, "cells": [slower]}
        text, data = compare(before, after)
        same, one_side = compare(before, before)[1]["faults"], json.loads(json.dumps(before))
        one_side["cells"][0]["rows"].pop()
        if same or len(data["faults"]) != 5 or not compare(before, one_side)[1]["faults"] or not compare(one_side, before)[1]["faults"]:
            print(f"self-test: the comparison's faults are wrong: {same} {data['faults']}")
            return 1
        if stage_names(chosen_stages("beach bowl,AstroGalaxy", 5)) != ["HeavenlyBeachGalaxy", "AstroGalaxy"]:
            print("self-test: a choice of stages by name is wrong")
            return 1
        try:
            chosen_stages("Beach Bowl,Beech Bowl", 5)
            print("self-test: a misspelt stage is taken")
            return 1
        except CannotRun:
            pass
        if any(abs(r["delta_ms"] - 1.0) > 1e-9 for r in data["rows"]) or "+1.000" not in text or "Battlerock" not in table_md(before):
            print("self-test: the comparison is wrong")
            return 1
        # The lock: no lock file, no run.
        global GATE_LOCK
        kept = GATE_LOCK
        try:
            GATE_LOCK = root / "gate.lock"
            if not lock_is_ours():
                print("self-test: a run without the lock is allowed")
                return 1
            GATE_LOCK.mkdir()
            (GATE_LOCK / "holder.json").write_text(json.dumps({"agent": 4, "token": "rwl-a4-1-2"}), encoding="utf-8")
            if not lock_is_ours():
                print("self-test: another agent's lock is taken for ours")
                return 1
            (GATE_LOCK / "holder.json").write_text(json.dumps({"agent": 10, "token": "rwl-a10-1-2"}), encoding="utf-8")
            if lock_is_ours():
                print("self-test: our own lock is refused")
                return 1
        finally:
            GATE_LOCK = kept
        refused += 2
    print(f"wave7_perf_matrix self-test: pass ({refused} planted faults refused, a clean result passes, the comparison holds)")
    return 0


# ---- command line ----------------------------------------------------------------------------------------------------

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = parser.add_subparsers(dest="what", required=True)
    run = sub.add_parser("run")
    run.add_argument("--bin", required=True)
    run.add_argument("--pak", required=True)
    run.add_argument("--out", required=True)
    run.add_argument("--label", required=True)
    run.add_argument("--renderers", default=",".join(RENDERERS))
    run.add_argument("--configs", default=",".join(c.key for c in CONFIGS))
    run.add_argument("--minutes", type=float, default=25.0)
    run.add_argument("--vendor", default=str(pathlib.Path(os.environ.get("LOCALAPPDATA", "")) / "Nebula" / "vendor"))
    run.add_argument("--stages", help="a benchmark.tsv of your own (default: the five stages of STAGES)")
    run.add_argument("--stage", help="only these of the five stages, by title or name (\"Beach Bowl,Observatory\")")
    run.add_argument("--seconds", type=int, default=10, help="each stage's window, with --stage")
    run.add_argument("--adapter", default=ADAPTER, help="what the card's name must hold")
    run.add_argument("--commit", default="")
    run.add_argument("--keep", action="store_true", help="skip a finished cell of the same programs, data, stages and settings with nothing flagged")
    table = sub.add_parser("table")
    table.add_argument("--out", required=True)
    table.add_argument("--label", default="")
    comp = sub.add_parser("compare")
    comp.add_argument("--before", required=True)
    comp.add_argument("--after", required=True)
    comp.add_argument("--out", required=True)
    comp.add_argument("--slower-percent", type=float, default=3.0, help="a stage slower by more than this is a fault")
    sub.add_parser("self-test")
    args = parser.parse_args(argv)
    if args.what == "self-test":
        return self_test()
    if args.what == "compare":
        before = json.loads((pathlib.Path(args.before) / "matrix.json").read_text(encoding="utf-8"))
        after = json.loads((pathlib.Path(args.after) / "matrix.json").read_text(encoding="utf-8"))
        text, data = compare(before, after, args.slower_percent)
        pathlib.Path(args.out).write_text(text, encoding="utf-8", newline="\n")
        pathlib.Path(args.out).with_suffix(".json").write_text(json.dumps(data, indent=1), encoding="utf-8", newline="\n")
        print(text)
        return 1 if data["faults"] else 0
    out = pathlib.Path(args.out).resolve()
    if args.what == "table":
        old = json.loads((out / "matrix.json").read_text(encoding="utf-8")) if (out / "matrix.json").is_file() else {}
        matrix = collect(out, args.label or old.get("label", out.name))
        return write_tables(out, matrix)
    try:
        why = lock_is_ours()
        if why:
            raise CannotRun(why)
        bins, pak = pathlib.Path(args.bin).resolve(), pathlib.Path(args.pak).resolve()
        if not pak.is_file():
            raise CannotRun(f"{pak} is not there")
        unknown = [k for k in args.configs.split(",") if k and k not in BY_KEY] + [r for r in args.renderers.split(",") if r and r not in EXES]
        if unknown:
            raise CannotRun(f"no such configuration or renderer: {', '.join(unknown)}")
        configs = [BY_KEY[k] for k in args.configs.split(",") if k]
        renderers = [r for r in args.renderers.split(",") if r]
        missing = [EXES[r] for r in renderers if not (bins / EXES[r]).is_file()]
        if missing or not configs or not renderers:
            raise CannotRun(f"{bins} has no {', '.join(missing)}" if missing else "no configuration or renderer was asked for")
        if args.stage and args.stages:
            raise CannotRun("--stage and --stages are two ways to say one thing")
        out.mkdir(parents=True, exist_ok=True)
        bin_hash = assemble(bins, out / "bin")
        stages = (chosen_stages(args.stage, args.seconds) if args.stage else
                  pathlib.Path(args.stages).read_text(encoding="utf-8") if args.stages else STAGES)
        data_pak = stage_folder(pak, out, stages)
        about = {"commit": args.commit, "bin": str(bins), "bin_hash": bin_hash, "pak": str(pak), "pak_bytes": pak.stat().st_size,
                 "pak_sha256": whole_hash(pak), "stages": stages, "machine": os.environ.get("COMPUTERNAME", ""), "adapter": args.adapter,
                 "asked": [f"{c.key}-{r}" for c in configs for r in renderers]}
        (out / "about.json").write_text(json.dumps(about, indent=1), encoding="utf-8")
    except CannotRun as error:
        print(f"wave7_perf_matrix: cannot run: {error}", file=sys.stderr)
        return 2
    for config in configs:
        for renderer in renderers:
            work, identity = out / "cells" / f"{config.key}-{renderer}", identity_of(about, config)
            if args.keep and work.is_dir():
                cell = read_cell(work, config, renderer, stages, args.adapter)
                if cell["status"] == "complete" and cell.get("identity") == identity and not cell["flags"] and not any(r["flags"] for r in cell["rows"]):
                    continue
            run_cell(out / "bin", data_pak, out, config, renderer, pathlib.Path(args.vendor), args.minutes, identity=identity, adapter=args.adapter)
    return write_tables(out, collect(out, args.label))


def write_tables(out: pathlib.Path, matrix: dict) -> int:
    (out / "matrix.json").write_text(json.dumps(matrix, indent=1), encoding="utf-8", newline="\n")
    (out / "matrix.md").write_text(table_md(matrix), encoding="utf-8", newline="\n")
    flagged = sum(1 for c in matrix["cells"] for r in c["rows"] if r["flags"]) + sum(1 for c in matrix["cells"] if c["flags"])
    print(f"wave7_perf_matrix: {len(matrix['cells'])} cells, {flagged} flagged; {out / 'matrix.md'}")
    return 1 if flagged or not matrix["cells"] else 0


if __name__ == "__main__":
    started_again = background.again()
    sys.exit(main() if started_again is None else started_again)
