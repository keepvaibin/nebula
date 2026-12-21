# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The one report of a verification run: what each benchmark must reach, and the Markdown and JSON made from everything the
run found. Nothing here starts a program."""
from __future__ import annotations

import json
import math
import pathlib
from dataclasses import dataclass, field

FORMAT = 1
WATER = ("HeavenlyBeachGalaxy", "OceanFloaterLandGalaxy")       # the benchmark's stages with open water in view
OUTPUT = (3840, 2160)
# The twelve parts of a frame's time on the graphics card, as the game's file names them (gpu_pass_times.cpp kFrameBucketKeys).
BUCKETS = ("async_simulation", "visibility", "top_level", "surface", "world_cache", "direct_light", "paths", "water", "volume", "finish", "denoise", "post")
SLACK_MS, SLACK_SHARE = 0.02, 0.01      # how far the parts may be from their whole: the game's own slack


@dataclass(frozen=True)
class Config:
    """One of the six ways the benchmark runs, and the frame time it must hold on an RTX 5090 at 3840 x 2160, in
    milliseconds: in the worst stage with water, and in the worst one without."""
    key: str
    title: str
    settings: tuple
    water_ms: float
    dry_ms: float
    source: str


_4K = ("GALAXY_WINDOW_WIDTH=3840", "GALAXY_WINDOW_HEIGHT=2160", "GALAXY_VSYNC_INTERVAL=0", "GALAXY_FRAME_GENERATION=0", "GALAXY_DYNAMIC_RESOLUTION=0")
_RAYS = ("GALAXY_RAY_TRACING=1", "GALAXY_RAY_TRACING_QUALITY=high", "GALAXY_UPSCALER=dlss")
ORIGINAL_SETTINGS = ("GALAXY_RAY_TRACING=0", "GALAXY_ENHANCED_LIGHTING=0", "GALAXY_AMBIENT_OCCLUSION=0", "GALAXY_BLOOM=100", "GALAXY_AA=off", "GALAXY_UPSCALER=bilinear")
ENHANCED_SETTINGS = ("GALAXY_RAY_TRACING=0", "GALAXY_ENHANCED_LIGHTING=1", "GALAXY_AMBIENT_OCCLUSION=1", "GALAXY_BLOOM=100", "GALAXY_AA=smaa", "GALAXY_UPSCALER=bilinear")
CONTRACT = "Contract 5"

CONFIGS = (
    Config("dlss-performance-rr", "DLSS Performance, Ray Reconstruction", _4K + _RAYS + ("GALAXY_TEMPORAL_QUALITY=performance", "GALAXY_RAY_TRACING_DENOISER=dlss"),
           4.1, 3.6, CONTRACT),
    Config("dlss-performance-built-in", "DLSS Performance, built-in denoiser",
           _4K + _RAYS + ("GALAXY_TEMPORAL_QUALITY=performance", "GALAXY_RAY_TRACING_DENOISER=built-in"),
           4.6, 3.7, f"{CONTRACT} names none: at the least as fast as DLSS Quality with the same denoiser"),
    Config("dlss-quality-rr", "DLSS Quality, Ray Reconstruction", _4K + _RAYS + ("GALAXY_TEMPORAL_QUALITY=quality", "GALAXY_RAY_TRACING_DENOISER=dlss"),
           6.4, 5.4, CONTRACT),
    Config("dlss-quality-built-in", "DLSS Quality, built-in denoiser", _4K + _RAYS + ("GALAXY_TEMPORAL_QUALITY=quality", "GALAXY_RAY_TRACING_DENOISER=built-in"),
           4.6, 3.7, CONTRACT),
    Config("original", "Ray tracing off, Original", _4K + ORIGINAL_SETTINGS, 1000.0 / 1800.0, 1000.0 / 1800.0, f"{CONTRACT}: about 1,800 pictures a second"),
    Config("enhanced", "Ray tracing off, Enhanced", _4K + ENHANCED_SETTINGS, 3.0, 3.0, CONTRACT),
)


@dataclass
class Row:
    """One thing that was held to a limit."""
    what: str
    ok: bool
    value: str = ""
    limit: str = ""
    note: str = ""

    def as_dict(self) -> dict:
        return {"what": self.what, "ok": self.ok, "value": self.value, "limit": self.limit, "note": self.note}


def _number(value) -> float:
    return float(value) if isinstance(value, (int, float)) and not isinstance(value, bool) and math.isfinite(value) else float("nan")


def judge_cold(renderer: str, result: dict) -> list:
    """The cold compile: every pipeline made afresh, each within its limit and the whole set within its own. The game says
    both; the sums are done again here, so a game that says `pass` over its limits is refused."""
    cold = result.get("cold_compile")
    if not isinstance(cold, dict):
        return [Row(f"cold compile, {renderer}", False, note="the benchmark's file has no cold_compile")]
    longest, total = _number(cold.get("max_pipeline_ms")), _number(cold.get("total_cold_compile_ms"))
    said = []
    if not cold.get("measured"):
        said.append("no pipeline of the tracer was compiled: the start was not cold")
    if cold.get("cached"):
        said.append(f"{cold['cached']} came from a cache")
    if cold.get("left_out"):
        said.append(f"{cold['left_out']} were left out")
    honest = not said
    rows = [Row(f"cold compile, {renderer}, longest pipeline", honest and longest <= 250.0, f"{longest:.0f} ms ({cold.get('max_pipeline') or 'unnamed'})",
                "250 ms", "; ".join(said)),
            Row(f"cold compile, {renderer}, whole set", honest and total <= 2000.0, f"{total:.0f} ms for {cold.get('tracer_pipelines')} pipelines", "2,000 ms", "; ".join(said))]
    if bool(cold.get("pass")) != all(r.ok for r in rows):
        rows.append(Row(f"cold compile, {renderer}, the game's own word", False, f"pass = {cold.get('pass')}", "", "the game's verdict and its figures do not agree"))
    return rows


def needed_buckets(config: Config, stage: str) -> tuple:
    """The parts that must have been timed: with ray tracing all of them, water only where there is some; without it the
    picture's drawing and its end."""
    if "GALAXY_RAY_TRACING=1" not in config.settings:
        return ("visibility", "post")
    return tuple(b for b in BUCKETS if b != "water" or stage in WATER)


def _apart(one: float, other: float) -> bool:
    """Whether two figures that must be one are not."""
    return not abs(one - other) <= max(SLACK_MS, SLACK_SHARE * abs(other))


def judge_telemetry(config: Config, scene: dict) -> list:
    """What is wrong with one stage's figures of where the graphics card's time and memory went, in words; none: nothing. The
    sums are done again here, whatever the game says of itself."""
    stage, measures, traced = str(scene.get("stage")), scene.get("measures") or {}, "GALAXY_RAY_TRACING=1" in config.settings
    said = []
    table = measures.get("gpu_buckets_ms")
    if not isinstance(table, dict):
        said.append("no table of the frame's parts")
    else:
        said += [f"{b} told no time" for b in needed_buckets(config, stage) if not _number(table.get(b)) >= -SLACK_MS]
        unknown = sorted(set(table) - set(BUCKETS) - {"untimed", "frame", "async"})
        if unknown:
            said.append(f"parts nobody knows: {', '.join(unknown)}")
        parts = sum(v for v in (_number(table.get(b)) for b in BUCKETS + ("untimed",)) if math.isfinite(v))
        whole = _number(table.get("frame")) + (0.0 if table.get("async") is None else _number(table["async"]))
        if _apart(parts, whole) or not whole > 0.0:
            said.append(f"the parts add up to {parts:.2f} ms of {whole:.2f}")
    overlap = measures.get("async_overlap")
    if not isinstance(overlap, dict):
        said += ["nothing told of the two queues side by side"] if traced else []
    else:
        graphics, compute, hidden, exposed, frame, share = (_number(overlap.get(k)) for k in ("graphics_ms", "async_ms", "hidden_ms", "exposed_ms", "frame_ms", "efficiency"))
        if _apart(hidden + exposed, compute) or _apart(graphics + exposed, frame) or not min(graphics, compute, hidden, exposed) >= 0.0:
            said.append(f"the queues do not add up: graphics {graphics:.2f}, compute {compute:.2f} (hidden {hidden:.2f}, exposed {exposed:.2f}), frame {frame:.2f} ms")
        elif not (0.0 <= share <= 1.0 and abs(share * compute - hidden) <= SLACK_MS):
            said.append(f"an overlap of {share:.2f} where {hidden:.2f} of {compute:.2f} ms are hidden")
        if traced and stage in WATER and not compute > 0.0:
            said.append("nothing ran on the compute queue, with water to simulate")
    memory = measures.get("memory") or {}
    peak, heap, apart, saved = (_number(memory.get(k)) for k in ("dedicated_peak_mb", "transient_heap_mb", "transient_unaliased_mb", "transient_saved_mb"))
    if not peak > 0.0:
        said.append("no peak of the memory")
    if traced:
        if not heap > 0.0:
            said.append("the tracer's images share no heap")
        elif not heap < apart:
            said.append(f"the shared heap of {heap:.0f} MB saves nothing: {apart:.0f} MB apart")
        elif not abs(apart - heap - saved) <= 1.0:
            said.append(f"{saved:.0f} MB saved where the figures give {apart - heap:.0f}")
        elif not heap <= peak:
            said.append(f"a heap of {heap:.0f} MB in a peak of {peak:.0f}")
    return said


def judge_benchmark(renderer: str, config: Config, result: dict) -> list:
    """One configuration's file: whole, at the size asked for, with nothing hidden in a frame, and as fast as it must be."""
    name = f"{config.title}, {renderer}"
    if result.get("status") != "complete" or not result.get("runs"):
        return [Row(name, False, note=f"the benchmark did not finish: {result.get('failure') or result.get('status')}")]
    rows, faults, wrong, slowest = [], [], [], {True: None, False: None}
    scenes = result["runs"][0].get("scenes") or []
    for scene in scenes:
        stage = str(scene.get("stage"))
        ms = _number((scene.get("frame_ms") or {}).get("average"))
        if not math.isfinite(ms) or ms <= 0.0:
            faults.append(f"{stage}: no frame time")
            continue
        if not scene.get("settings_held"):
            faults.append(f"{stage}: the settings did not hold")
        if tuple(scene.get("output") or ()) != OUTPUT:
            faults.append(f"{stage}: drawn at {scene.get('output')}")
        measures = scene.get("measures")
        if not isinstance(measures, dict) or not measures.get("whole"):
            faults.append(f"{stage}: " + ("; ".join(measures.get("faults") or ["measures not whole"]) if isinstance(measures, dict) else "no measures"))
        elif not (measures.get("frame_breakdown") or {}).get("explained"):
            faults.append(f"{stage}: part of the frame's time is in no row")
        wrong += [f"{stage}: {w}" for w in judge_telemetry(config, scene)]
        wet = stage in WATER
        if slowest[wet] is None or ms > slowest[wet][0]:
            slowest[wet] = (ms, stage, scene)
    for wet, most, what in ((True, config.water_ms, "with water"), (False, config.dry_ms, "without")):
        worst = slowest[wet]
        if worst is None:
            rows.append(Row(f"{name}, worst stage {what}", False, note="no such stage was measured"))
            continue
        ms, stage, scene = worst
        rows.append(Row(f"{name}, worst stage {what}", ms <= most, f"{ms:.2f} ms ({1000.0 / ms:.0f} a second)", f"{most:.2f} ms",
                        f"{stage}; 1 % low {_number(scene.get('low_1_fps')):.0f}, 0.1 % low {_number(scene.get('low_01_fps')):.0f} a second"))
    for what, against, must in (("measures", faults, "every one whole"), ("the graphics card's time and memory", wrong, "every part told, the sums right")):
        rows.append(Row(f"{name}, {what}", bool(scenes) and not against, f"{len(scenes)} stages", must,
                        "; ".join(against[:6]) + (f"; {len(against) - 6} more" if len(against) > 6 else "")))
    return rows


@dataclass
class Summary:
    """Everything a run found, as it comes in; `ok` when every part that was asked for is there and held."""
    head: dict = field(default_factory=dict)            # commit, renderers, looks, times
    rows: list = field(default_factory=list)            # Row: preparations, cold compiles, benchmarks
    reports: list = field(default_factory=list)         # (scene, renderer, look, verdict.Report)
    measures: list = field(default_factory=list)        # (scene, renderer, look, picture_error.compare's figures)
    between: list = field(default_factory=list)         # (scene, look, figures): one renderer against the other
    sheets: list = field(default_factory=list)          # paths, relative to the report
    benchmarks: dict = field(default_factory=dict)      # (renderer, config) -> the game's own file
    missing: list = field(default_factory=list)         # what was asked for and is not there
    partial: list = field(default_factory=list)         # what was left out by the command line

    @property
    def ok(self) -> bool:
        return bool(self.rows or self.reports) and not self.missing and all(r.ok for r in self.rows) and all(r[3].ok for r in self.reports)

    @property
    def verdict(self) -> str:
        return "FAIL" if not self.ok else "PASS, of the parts asked for" if self.partial else "PASS"

    def as_dict(self) -> dict:
        return {"format": FORMAT, "verdict": self.verdict, "ok": self.ok, "head": self.head, "missing": self.missing, "left_out": self.partial,
                "rows": [r.as_dict() for r in self.rows],
                "scenes": [{"scene": s, "renderer": r, "look": l, **report.as_dict()} for s, r, l, report in self.reports],
                "reference": [{"scene": s, "renderer": r, "look": l, **_finite(m)} for s, r, l, m in self.measures],
                "between_renderers": [{"scene": s, "look": l, **_finite(m)} for s, l, m in self.between],
                "benchmarks": [{"renderer": r, "config": c, "result": b} for (r, c), b in self.benchmarks.items()],
                "contact_sheets": self.sheets}


def _finite(figures: dict) -> dict:
    """JSON has no infinity: equal pictures have no finite PSNR."""
    return {k: (v if math.isfinite(v) else None) for k, v in figures.items()}


def _table(head: tuple, rows: list) -> list:
    def cell(value) -> str:
        return str(value).replace("|", "\\|").replace("\n", " ")
    return ["| " + " | ".join(head) + " |", "|" + " --- |" * len(head)] + ["| " + " | ".join(cell(c) for c in row) + " |" for row in rows] + [""]


def _word(ok: bool) -> str:
    return "PASS" if ok else "**FAIL**"


def markdown(s: Summary) -> str:
    out = ["# Overhaul GPU verification", "", f"**{s.verdict}**", ""]
    out += [f"- {key}: {value}" for key, value in s.head.items()] + [""]
    if s.partial:
        out += ["Left out by the command line: " + "; ".join(s.partial) + ".", ""]
    failed = [(r.what, r.value, r.limit, r.note) for r in s.rows if not r.ok]
    failed += [(f"{scene}, {look}, {renderer}", f.check, "", f.line()[5:]) for scene, renderer, look, report in s.reports for f in report.failures]
    failed += [(f"{scene}, {look}, {renderer}", "", "", "nothing was judged") for scene, renderer, look, report in s.reports if not report.findings]
    out += [f"## What failed ({len(failed) + len(s.missing)})", ""]
    out += ([f"- missing: {m}" for m in s.missing] + [""]) if s.missing else []
    out += _table(("Where", "Value or check", "Limit", "More"), failed) if failed else ([] if s.missing else ["Nothing.", ""])
    out += ["## Preparation, cold compiles and speed", ""]
    out += _table(("What", "Result", "Value", "Limit", "More"), [(r.what, _word(r.ok), r.value, r.limit, r.note) for r in s.rows])
    for (renderer, key), result in s.benchmarks.items():
        out += _breakdown(renderer, key, result)
    out += ["## Scenes", "", "Each cell: checks held of checks made.", ""]
    looks = list(dict.fromkeys((r, l) for _, r, l, _ in s.reports))
    scenes = list(dict.fromkeys(r[0] for r in s.reports))
    by = {(scene, r, l): report for scene, r, l, report in s.reports}
    grid = []
    for scene in scenes:
        line = [scene]
        for r, l in looks:
            report = by.get((scene, r, l))
            line.append("" if report is None else f"{_word(report.ok)} {len(report.findings) - len(report.failures)}/{len(report.findings)}")
        grid.append(line)
    out += _table(("Scene",) + tuple(f"{l}, {r}" for r, l in looks), grid)
    if s.measures:
        out += ["## Against 4,096 paths a pixel", "", "Of the held world, drawn again by the path tracer. PSNR and SSIM: higher is nearer. FLIP and light error: lower is nearer.", ""]
        out += _table(("Scene", "Renderer", "Look", "PSNR, dB", "SSIM", "FLIP", "Light error"),
                      [(a, r, l, "equal" if math.isinf(m["psnr"]) else f"{m['psnr']:.1f}", f"{m['ssim']:.4f}", f"{m['flip']:.4f}", f"{m['light_error']:.4f}") for a, r, l, m in s.measures])
    if s.between:
        out += ["## One renderer against the other", ""]
        out += _table(("Scene", "Look", "PSNR, dB", "SSIM", "FLIP"),
                      [(a, l, "equal" if math.isinf(m["psnr"]) else f"{m['psnr']:.1f}", f"{m['ssim']:.4f}", f"{m['flip']:.4f}") for a, l, m in s.between])
    out += ["## Every check", ""]
    for scene, renderer, look, report in s.reports:
        out += [f"<details><summary>{'PASS' if report.ok else 'FAIL'} {scene}, {look}, {renderer}</summary>", "", "```"] + [f.line() for f in report.findings] + ["```", "", "</details>", ""]
    if s.sheets:
        out += ["## Contact sheets", ""] + [f"- [{pathlib.PurePosixPath(p).stem}]({p})" for p in s.sheets] + [""]
    return "\n".join(out)


def _breakdown(renderer: str, key: str, result: dict) -> list:
    """Where the frame's time went, a row a stage: the frame, then the parts the render thread waited in, then the GPU's
    passes, its two queues side by side and the memory the tracer's images share."""
    scenes = ((result.get("runs") or [{}])[0].get("scenes")) or []
    if not scenes:
        return []
    title = next((c.title for c in CONFIGS if c.key == key), key)

    def ms(value) -> str:
        number = _number(value)
        return f"{number:.2f}" if math.isfinite(number) else ""
    parts = ("cpu_submit_ms", "gpu_active_ms", "present_wait_ms", "swapchain_acquire_ms", "pacing_sleep_ms")
    rows, buckets = [], []
    for scene in scenes:
        m = scene.get("measures") or {}
        split, frame = m.get("frame_breakdown") or {}, scene.get("frame_ms") or {}
        rows.append([scene.get("stage"), ms(frame.get("average")), ms(frame.get("p95")), ms(frame.get("p99")), ms(frame.get("worst")), m.get("missed_pictures", "")]
                    + [ms(split.get(p)) for p in parts] + [ms((m.get("memory") or {}).get("dedicated_peak_mb"))])
        for name in (m.get("gpu_buckets_ms") or {}):
            if name not in buckets:
                buckets.append(name)
    out = [f"### {title}, {renderer}", ""]
    out += _table(("Stage", "Frame", "p95", "p99", "Worst", "Missed") + tuple(p.removesuffix("_ms").replace("_", " ") for p in parts) + ("Memory, MB",), rows)
    if buckets:
        out += _table(("Stage",) + tuple(b.replace("_", " ") for b in buckets),
                      [[scene.get("stage")] + [ms(((scene.get("measures") or {}).get("gpu_buckets_ms") or {}).get(b)) for b in buckets] for scene in scenes])
    queues = ("graphics_ms", "async_ms", "hidden_ms", "exposed_ms", "frame_ms", "efficiency")
    heaps = ("transient_heap_mb", "transient_unaliased_mb", "transient_saved_mb")
    if any((scene.get("measures") or {}).get("async_overlap") for scene in scenes):
        out += _table(("Stage", "Graphics queue", "Compute queue", "Hidden", "Exposed", "Both", "Overlap", "Shared heap, MB", "The same apart, MB", "Saved, MB"),
                      [[scene.get("stage")] + [ms(((scene.get("measures") or {}).get("async_overlap") or {}).get(q)) for q in queues]
                       + [ms(((scene.get("measures") or {}).get("memory") or {}).get(h)) for h in heaps] for scene in scenes])
    return out


def write(summary: Summary, folder) -> tuple:
    folder = pathlib.Path(folder)
    folder.mkdir(parents=True, exist_ok=True)
    text, data = folder / "overhaul-gpu-verify-report.md", folder / "overhaul-gpu-verify-report.json"
    text.write_text(markdown(summary), encoding="utf-8", newline="\n")
    data.write_text(json.dumps(summary.as_dict(), indent=1, allow_nan=False) + "\n", encoding="utf-8", newline="\n")
    return text, data
