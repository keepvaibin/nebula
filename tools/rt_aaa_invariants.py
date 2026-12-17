"""The ray tracer's structural gate (RT-AAA-DEFINITIVE-SPEC 1.7.4): refuses a tree, or a run's log, that brings back a
2007 raster stand-in the tracer replaced. Each check names the file and line it refuses.

Source checks (always, on --tree, the repository by default; comments and string literals are not code):

  raster-rows       no row of crates/nebula-import/data/rt_materials.tsv has `traced` raster (a blended overlay left to
                    the game's raster over the traced picture: the cook's only source of the mark, hit_record.rs)
  framed            no framed_through, framed_shell or framed_mirror path in runtime/shaders/rt (the glass over a copy of
                    the frame or a mirror's view), and no kRtFramedCopy / kRtFramedMirror marker in the shaders or in
                    runtime/src/render/core, which writes it into a draw's word 20
  drop-shadow       no kRtDropSunCos or frame_drop_kept in runtime/src/render/core or the shaders (the game's drop shadow
                    kept where the traced sun's falls)
  rail-glow         rt_glow_chain is called in runtime/src/render/core, and no draw loop skips every code-drawn draw (an
                    `if` with a bare `site_stride != 0u` among its top-level `||` terms, then `continue`) before the
                    loop's glow chain: the electric rails are code-drawn and blended. A skip whose own statement makes a
                    glow chain before its `continue` (the code-drawn draws' chain made at the skip) passes.
  big-bubble        NEBULA_SHADER_BIG_BUBBLE handled by name in runtime/src/render/core (the bubble bridged to the clear
                    layer; never named, it is the game's raster)
  ocean-sphere-env  NEBULA_SHADER_OCEAN_SPHERE_ENV handled by name there (its inside, drawn opaque, kept out of the
                    opaque structure; never named, it enters as a solid wall)
  water-camera      NEBULA_SHADER_WATER_CAMERA handled by name there (the game's under-water screen filter left out
                    while the tracer draws the water)
  landing-setting   RenderConfig::ray_tracing_landing_shadow read in runtime/src/render/core (the menu's LANDING SHADOW
                    reaches the cue)

Log checks (each needs a log of its kind; a log that cannot prove its check exits 2):

  --grounded LOG[=MODE]   a run with the player standing on the ground (no input), MODE the landing shadow it ran
                          with (airborne by default, off or classic). Its frame lines (`[rt] frame N: ... under the
                          landing cue K`) from --from-frame on: airborne and off refuse any K above 0; airborne needs
                          the player's cue placed in a frame line (else the 0s prove nothing); classic needs a K above 0
                          (the counter is live: the control).
  --off LOG               a run with ray tracing off (its `[rt] caps` line says the setting is off): refuses any line of
                          the tracer's past the pak's tables and the caps (the tracer made or ran while off).
  --off-gpu NEW --off-gpu-base OLD (each repeatable): ray tracing off, the whole frame's GPU time
                          ([present-stats] gpu-ms(avg), the first 3 windows dropped, a median a run): refused when the
                          new runs' lowest median stands more than 0.1 ms over the old runs' highest (the speed bar,
                          above every run's noise).
  --finite LOG            a run with ray tracing on: every frame line's `not finite K` (counter 52: the pixels whose
                          light or shown colour is NaN or infinite, counted where it is made: rt_apply.hlsl, and the
                          clear layer's rt_transmit.hlsl and rt_clear.hlsl before rt_radiance or rt_finite hide it; the
                          slot's last frame) is 0, and its `uncovered K` where it prints one (rt_clear_time.hlsl counter
                          62: clear-layer pixels the opaque layer left to it that nothing covers, RTAAA-042) is 0; a log
                          with no such line proves nothing.
  --paths LOG             a path-traced ground truth (--diagnostics rt-paths): the last `[rt] frame N: paths a pixel:`
                          line before the picture (the first [snapshot] line; the log's last without one) has pixels
                          traced and 99.5 % of them holding 1024 paths or more (rt_reference.hlsl counters 58 to 61; a
                          pixel whose surface comes and goes at an edge starts again, so the fewest alone is not the
                          bar); none such line proves nothing.

    python -X utf8 -I tools/rt_aaa_invariants.py [--tree DIR] [--only NAME,...] [--grounded LOG[=MODE]]...
                                                [--off LOG]... [--off-gpu LOG]... [--off-gpu-base LOG]...
                                                [--finite LOG]... [--paths LOG]...

Exit 1 when a check refuses, 2 when a log cannot be read or proves nothing or no check passed, 0 otherwise.
"""
from __future__ import annotations

import argparse
import pathlib
import re
import statistics
import sys
from dataclasses import dataclass, field

ROOT = pathlib.Path(__file__).resolve().parent.parent
MATERIALS = pathlib.Path("crates/nebula-import/data/rt_materials.tsv")
SHADERS = pathlib.Path("runtime/shaders/rt")
CORE = pathlib.Path("runtime/src/render/core")

SOURCE_CHECKS = ("raster-rows", "framed", "drop-shadow", "rail-glow", "big-bubble", "ocean-sphere-env", "water-camera",
                 "landing-setting")
LANDING_MODES = ("off", "airborne", "classic")
SPEED_BAR_MS = 0.1
SKIP_WINDOWS = 3
PATHS_PROVEN = 1024  # rt_reference.hlsl kPathsProven: the ground truth's floor a pixel
PATHS_SHARE = 0.995  # of the traced pixels at PATHS_PROVEN or more


@dataclass
class Report:
    faults: list[str] = field(default_factory=list)
    unproven: list[str] = field(default_factory=list)
    passed: list[str] = field(default_factory=list)


# --- Source text -----------------------------------------------------------------------------------------------------


def code_only(text: str) -> str:
    """The text with comments and string and character literals blanked to spaces (newlines kept), so offsets and line
    numbers stay those of the file."""
    out = list(text)
    i, n = 0, len(text)

    def blank(a: int, b: int) -> None:
        for k in range(a, min(b, n)):
            if out[k] != "\n":
                out[k] = " "

    while i < n:
        c = text[i]
        if c == "/" and i + 1 < n and text[i + 1] == "/":
            end = text.find("\n", i)
            end = n if end < 0 else end
            blank(i, end)
            i = end
        elif c == "/" and i + 1 < n and text[i + 1] == "*":
            end = text.find("*/", i + 2)
            end = n if end < 0 else end + 2
            blank(i, end)
            i = end
        elif c == "R" and text.startswith('R"', i) and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_")):
            open_at = text.find("(", i + 2)
            delim = text[i + 2:open_at] if open_at >= 0 else ""
            end = text.find(")" + delim + '"', open_at + 1) if open_at >= 0 else -1
            end = n if end < 0 else end + len(delim) + 2
            blank(i + 1, end)
            i = end
        elif c == '"' or (c == "'" and (i == 0 or not (text[i - 1].isalnum() or text[i - 1] == "_"))):
            k = i + 1
            while k < n and text[k] != c and text[k] != "\n":
                k += 2 if text[k] == "\\" else 1
            blank(i + 1, k)
            i = k + 1
        else:
            i += 1
    return "".join(out)


def line_of(text: str, at: int) -> int:
    return text.count("\n", 0, at) + 1


def sources(tree: pathlib.Path, folder: pathlib.Path, suffixes: tuple[str, ...]) -> list[pathlib.Path]:
    base = tree / folder
    if not base.is_dir():
        return []
    return sorted(p for p in base.iterdir() if p.is_file() and p.suffix in suffixes and "_tests" not in p.stem)


def read_code(path: pathlib.Path) -> str:
    return code_only(path.read_text(encoding="utf-8", errors="replace"))


def rel(tree: pathlib.Path, path: pathlib.Path) -> str:
    try:
        return path.relative_to(tree).as_posix()
    except ValueError:
        return path.as_posix()


def find_names(tree: pathlib.Path, files: list[pathlib.Path], names: tuple[str, ...]) -> list[str]:
    pattern = re.compile(r"\b(" + "|".join(re.escape(n) for n in names) + r")\b")
    found = []
    for path in files:
        code = read_code(path)
        for m in pattern.finditer(code):
            found.append(f"{rel(tree, path)}:{line_of(code, m.start())}: {m.group(1)}")
    return found


# --- raster-rows -----------------------------------------------------------------------------------------------------


def raster_rows(text: str) -> list[tuple[int, str, str]]:
    """The rows of the materials table whose `traced` cell is raster (case-blind, trimmed, as hit_record.rs reads it):
    (line, model, material)."""
    traced_at = None
    rows = []
    for number, line in enumerate(text.splitlines(), start=1):
        if not line.strip() or line.startswith("#"):
            continue
        cells = line.split("\t")
        if traced_at is None:
            header = [c.strip().lower() for c in cells]
            if "model" in header and "traced" in header:
                traced_at = header.index("traced")
            continue
        if traced_at < len(cells) and cells[traced_at].strip().lower() == "raster":
            rows.append((number, cells[0].strip(), cells[1].strip() if len(cells) > 1 else ""))
    if traced_at is None:
        raise ValueError("no header row with a `traced` column")
    return rows


def check_raster_rows(tree: pathlib.Path, report: Report) -> None:
    path = tree / MATERIALS
    if not path.is_file():
        report.faults.append(f"raster-rows: {MATERIALS.as_posix()} missing")
        return
    try:
        rows = raster_rows(path.read_text(encoding="utf-8", errors="replace"))
    except ValueError as e:
        report.faults.append(f"raster-rows: {MATERIALS.as_posix()}: {e}")
        return
    for line, model, material in rows:
        report.faults.append(f"raster-rows: {MATERIALS.as_posix()}:{line}: {model} {material} traced raster")
    if not rows:
        report.passed.append("raster-rows: no traced raster row")


# --- framed, drop-shadow, named shaders --------------------------------------------------------------------------------


def shader_files(tree: pathlib.Path) -> list[pathlib.Path]:
    return sources(tree, SHADERS, (".hlsl", ".hlsli"))


def core_files(tree: pathlib.Path) -> list[pathlib.Path]:
    return sources(tree, CORE, (".cpp", ".h", ".hpp", ".inc"))


def check_absent(tree: pathlib.Path, report: Report, name: str, files: list[pathlib.Path], names: tuple[str, ...],
                 what: str) -> None:
    found = find_names(tree, files, names)
    for f in found:
        report.faults.append(f"{name}: {f} ({what})")
    if not found:
        report.passed.append(f"{name}: none of {', '.join(names)}")


def check_named(tree: pathlib.Path, report: Report, name: str, symbol: str, what: str) -> None:
    found = find_names(tree, core_files(tree), (symbol,))
    if found:
        report.passed.append(f"{name}: {symbol} handled at {found[0]}")
    else:
        report.faults.append(f"{name}: {symbol} named nowhere in {CORE.as_posix()} ({what})")


# --- rail-glow ---------------------------------------------------------------------------------------------------------


@dataclass(frozen=True)
class Block:
    start: int  # the '{'
    end: int  # the '}'
    kind: str  # loop, plain, boundary


def matching_back(code: str, close: int, opener: str, closer: str) -> int:
    depth = 0
    for k in range(close, -1, -1):
        if code[k] == closer:
            depth += 1
        elif code[k] == opener:
            depth -= 1
            if depth == 0:
                return k
    return -1


def word_before(code: str, at: int) -> str:
    k = at - 1
    while k >= 0 and code[k].isspace():
        k -= 1
    if k >= 0 and code[k] == "]":
        return "]"
    end = k + 1
    while k >= 0 and (code[k].isalnum() or code[k] == "_"):
        k -= 1
    return code[k + 1:end]


def block_kind(code: str, brace: int) -> str:
    k = brace - 1
    while k >= 0 and code[k].isspace():
        k -= 1
    if k < 0 or code[k] in ";{}":
        return "plain"
    if code[k] == ")":
        open_at = matching_back(code, k, "(", ")")
        word = word_before(code, open_at) if open_at >= 0 else ""
        if word in ("for", "while"):
            return "loop"
        if word in ("if", "switch", "catch"):
            return "plain"
        return "boundary"  # a function's or a lambda's body
    word = word_before(code, k + 1)
    if word == "do":
        return "loop"
    if word in ("else", "try"):
        return "plain"
    if code[k] in "=,(":
        return "plain"  # an initializer list
    return "boundary"


def blocks(code: str) -> list[Block]:
    stack, out = [], []
    for k, c in enumerate(code):
        if c == "{":
            stack.append(k)
        elif c == "}" and stack:
            start = stack.pop()
            out.append(Block(start, k, block_kind(code, start)))
    return out


def innermost_loop(all_blocks: list[Block], at: int) -> Block | None:
    around = sorted((b for b in all_blocks if b.start < at < b.end), key=lambda b: b.start, reverse=True)
    for b in around:
        if b.kind == "loop":
            return b
        if b.kind == "boundary":
            return None
    return None


def top_level_terms(condition: str, op: str) -> list[str]:
    terms, depth, last, k = [], 0, 0, 0
    while k < len(condition):
        c = condition[k]
        if c in "([{":
            depth += 1
        elif c in ")]}":
            depth -= 1
        elif depth == 0 and condition.startswith(op, k):
            terms.append(condition[last:k])
            last = k + len(op)
            k += len(op)
            continue
        k += 1
    terms.append(condition[last:])
    return [t.strip() for t in terms]


def bare(term: str) -> str:
    term = re.sub(r"\s+", "", term)
    while term.startswith("(") and term.endswith(")") and matching_back(term, len(term) - 1, "(", ")") == 0:
        term = term[1:-1]
    return term


SITE_DRAWN = re.compile(r"^(?:(?:[A-Za-z_]\w*(?:\.|->))*site_stride!=0u?|0u?!=(?:[A-Za-z_]\w*(?:\.|->))*site_stride)$")


@dataclass(frozen=True)
class Skip:
    at: int  # the `if`
    body: int  # its statement's first character
    leaves: int  # its first `continue`
    end: int  # its statement's last character


def code_drawn_skips(code: str) -> list[Skip]:
    """Each `if` whose condition holds a bare site_stride != 0 among its top-level || terms and whose statement
    continues the loop: a skip of every code-drawn draw."""
    out = []
    for m in re.finditer(r"\bif\s*\(", code):
        open_at = m.end() - 1
        depth, k = 0, open_at
        while k < len(code):
            if code[k] == "(":
                depth += 1
            elif code[k] == ")":
                depth -= 1
                if depth == 0:
                    break
            k += 1
        condition = code[open_at + 1:k]
        if not any(SITE_DRAWN.match(bare(t)) for t in top_level_terms(condition, "||")):
            continue
        after = k + 1
        while after < len(code) and code[after].isspace():
            after += 1
        if after < len(code) and code[after] == "{":
            depth, end = 0, after
            while end < len(code):
                depth += {"{": 1, "}": -1}.get(code[end], 0)
                if depth == 0:
                    break
                end += 1
        else:
            end = code.find(";", after)
        leaves = re.search(r"\bcontinue\s*;", code[after:end + 1])
        if leaves:
            out.append(Skip(m.start(), after, after + leaves.start(), end))
    return out


GLOW_CALL = re.compile(r"\brt_glow_chain\s*\(")


def glow_calls(code: str) -> list[int]:
    """The offsets of each call of rt_glow_chain (a definition or declaration has its type before the name)."""
    out = []
    for m in GLOW_CALL.finditer(code):
        k = m.start() - 1
        while k >= 0 and code[k].isspace():
            k -= 1
        if k >= 0 and (code[k].isalnum() or code[k] in "_>*&"):
            continue
        out.append(m.start())
    return out


def check_rail_glow(tree: pathlib.Path, report: Report) -> None:
    any_call = False
    faults_before = len(report.faults)
    for path in core_files(tree):
        code = read_code(path)
        calls = glow_calls(code)
        any_call |= bool(calls)
        if not calls:
            continue
        all_blocks = blocks(code)
        for skip in code_drawn_skips(code):
            loop = innermost_loop(all_blocks, skip.at)
            if loop is None or any(skip.body <= c < skip.leaves for c in calls):
                continue  # no loop, or the code-drawn draws' chain is made at the skip itself
            later = [c for c in calls if skip.end < c < loop.end]
            if later:
                report.faults.append(
                    f"rail-glow: {rel(tree, path)}:{line_of(code, skip.at)}: every code-drawn draw skipped before the glow "
                    f"chain at line {line_of(code, later[0])} (the electric rails' glow never made)")
    if not any_call:
        report.faults.append(f"rail-glow: rt_glow_chain called nowhere in {CORE.as_posix()} (no rail glows)")
    elif len(report.faults) == faults_before:
        report.passed.append("rail-glow: the glow chain is made before any skip of the code-drawn draws")


# --- Logs ------------------------------------------------------------------------------------------------------------

FRAME_LINE = re.compile(r"^\[rt\] frame (\d+): .*?drop shadows traced( \(the player's as the landing cue\))?, "
                        r"under the landing cue (\d+)")
CAPS_LINE = re.compile(r"^\[rt\] caps \S+: .*")
ALLOWED_OFF = (re.compile(r"^\[rt\] the pak's "), CAPS_LINE)
GPU_MS = re.compile(r"\[present-stats\].*?gpu-ms\(avg\)=([0-9.]+)")
NOT_FINITE = re.compile(r"^\[rt\] frame (\d+): .*; not finite (\d+)(?:; uncovered (\d+))?$")
PATHS_LINE = re.compile(r"^\[rt\] frame (\d+): paths a pixel: (\d+) pixels traced, the fewest (\d+), the median [^;]*; "
                        r"(\d+) at 1024 or more")
SNAPSHOT = re.compile(r"^\[snapshot\] ")


def read_log(path: pathlib.Path) -> list[str]:
    return path.read_text(encoding="utf-8", errors="replace").splitlines()


def check_grounded(path: pathlib.Path, mode: str, from_frame: int, report: Report) -> None:
    try:
        lines = read_log(path)
    except OSError as e:
        report.unproven.append(f"grounded {path}: {e}")
        return
    frames = []
    for line in lines:
        m = FRAME_LINE.match(line)
        if m and int(m.group(1)) >= from_frame:
            frames.append((int(m.group(1)), m.group(2) is not None, int(m.group(3))))
    if not frames:
        report.unproven.append(f"grounded {path.name}: no `[rt] frame N: ... under the landing cue` line from frame {from_frame}")
        return
    darkened = [(f, k) for f, _, k in frames if k > 0]
    placed = [f for f, cue, _ in frames if cue]
    if mode == "classic":
        if darkened:
            report.passed.append(f"grounded {path.name} (classic, the control): {darkened[0][1]} pixels under the cue at frame {darkened[0][0]}")
        else:
            report.unproven.append(f"grounded {path.name} (classic, the control): no frame with a pixel under the cue: the counter proves nothing")
        return
    for f, k in darkened:
        report.faults.append(f"grounded {path.name} ({mode}): frame {f}: {k} pixels darkened by the landing cue with the player on the ground")
    if mode == "airborne" and not placed:
        report.unproven.append(f"grounded {path.name} (airborne): the player's cue placed in no frame line: its 0s prove nothing")
    elif mode == "off" and placed:
        report.faults.append(f"grounded {path.name} (off): the player's cue placed at frame {placed[0]} with the landing shadow off")
    elif not darkened:
        report.passed.append(f"grounded {path.name} ({mode}): 0 pixels under the cue in {len(frames)} frame lines")


def off_setting(lines: list[str]) -> bool | None:
    for line in lines:
        if CAPS_LINE.match(line):
            if "setting=0" in line:
                return True
            if "setting=1" in line:
                return False
    return None


def check_off(path: pathlib.Path, report: Report) -> None:
    try:
        lines = read_log(path)
    except OSError as e:
        report.unproven.append(f"off {path}: {e}")
        return
    off = off_setting(lines)
    if off is None:
        report.unproven.append(f"off {path.name}: no `[rt] caps` line: not a run of this tracer")
        return
    if not off:
        report.unproven.append(f"off {path.name}: ray tracing on in this run (caps setting=1)")
        return
    tracer = [(n, line) for n, line in enumerate(lines, start=1)
              if line.startswith("[rt") and not any(a.match(line) for a in ALLOWED_OFF)]
    for n, line in tracer[:8]:
        report.faults.append(f"off {path.name}:{n}: the tracer with ray tracing off: {line[:120]}")
    if len(tracer) > 8:
        report.faults.append(f"off {path.name}: {len(tracer) - 8} more lines of the tracer")
    if not tracer:
        report.passed.append(f"off {path.name}: no line of the tracer past its tables and caps")


def off_gpu_median(path: pathlib.Path, report: Report) -> float | None:
    try:
        lines = read_log(path)
    except OSError as e:
        report.unproven.append(f"off-gpu {path}: {e}")
        return None
    if off_setting(lines) is not True:
        report.unproven.append(f"off-gpu {path.name}: not a run with ray tracing off (its caps line)")
        return None
    ms = [float(m.group(1)) for line in lines if (m := GPU_MS.search(line))][SKIP_WINDOWS:]
    if not ms:
        report.unproven.append(f"off-gpu {path.name}: no [present-stats] gpu-ms past the first {SKIP_WINDOWS} windows")
        return None
    return statistics.median(ms)


def check_off_gpu(new: list[pathlib.Path], old: list[pathlib.Path], report: Report) -> None:
    if not new and not old:
        return
    if not new or not old:
        report.unproven.append("off-gpu: needs both --off-gpu and --off-gpu-base runs")
        return
    new_ms = [m for p in new if (m := off_gpu_median(p, report)) is not None]
    old_ms = [m for p in old if (m := off_gpu_median(p, report)) is not None]
    if len(new_ms) != len(new) or len(old_ms) != len(old):
        return
    rise = min(new_ms) - max(old_ms)
    text = (f"off-gpu: ray tracing off, GPU {min(new_ms):.3f}-{max(new_ms):.3f} ms against {min(old_ms):.3f}-{max(old_ms):.3f} ms "
            f"({len(new_ms)} and {len(old_ms)} runs)")
    if rise > SPEED_BAR_MS + 1e-9:
        report.faults.append(f"{text}: {rise:.3f} ms over every old run (bar {SPEED_BAR_MS} ms)")
    else:
        report.passed.append(text)


def check_finite(path: pathlib.Path, report: Report) -> None:
    try:
        lines = read_log(path)
    except OSError as e:
        report.unproven.append(f"finite {path}: {e}")
        return
    matches = [m for line in lines if (m := NOT_FINITE.match(line))]
    counts = [(int(m.group(1)), int(m.group(2))) for m in matches]
    # The clear layer's holes (rt_clear_time.hlsl counter 62): pixels it named that nothing covers (a build before
    # RTAAA-042's fix prints no such count).
    holes = [(int(m.group(1)), int(m.group(3))) for m in matches if m.group(3) is not None]
    if not counts:
        report.unproven.append(f"finite {path.name}: no `[rt] frame N: ... not finite K` line (ray tracing never ran a frame line)")
        return
    bad = [(f, k) for f, k in counts if k > 0]
    for f, k in bad[:8]:
        report.faults.append(f"finite {path.name}: frame {f}: {k} pixels not finite before the tone curve")
    if len(bad) > 8:
        report.faults.append(f"finite {path.name}: {len(bad) - 8} more frame lines with pixels not finite")
    open_ = [(f, k) for f, k in holes if k > 0]
    for f, k in open_[:8]:
        report.faults.append(f"finite {path.name}: frame {f}: {k} clear-layer pixels uncovered (named, nothing shown)")
    if len(open_) > 8:
        report.faults.append(f"finite {path.name}: {len(open_) - 8} more frame lines with clear-layer pixels uncovered")
    if not bad and not open_:
        held = f", 0 uncovered in {len(holes)}" if holes else " (no uncovered count: a build before it)"
        report.passed.append(f"finite {path.name}: 0 pixels not finite in {len(counts)} frame lines{held}")


def check_paths(path: pathlib.Path, report: Report) -> None:
    try:
        lines = read_log(path)
    except OSError as e:
        report.unproven.append(f"paths {path}: {e}")
        return
    last = None
    for line in lines:
        if SNAPSHOT.match(line):
            break
        if m := PATHS_LINE.match(line):
            last = (int(m.group(1)), int(m.group(2)), int(m.group(3)), int(m.group(4)))
    if last is None:
        report.unproven.append(f"paths {path.name}: no `[rt] frame N: paths a pixel:` line before the picture (not an rt-paths run of this build)")
        return
    frame, traced, fewest, proven = last
    if traced == 0:
        report.unproven.append(f"paths {path.name}: frame {frame}: no pixel traced")
        return
    share = proven / traced
    text = (f"paths {path.name}: frame {frame}: {proven} of {traced} traced pixels ({100.0 * share:.3f} %) at "
            f"{PATHS_PROVEN} paths or more, the fewest {fewest}")
    if share < PATHS_SHARE:
        report.faults.append(f"{text}: under {100.0 * PATHS_SHARE:.1f} % (the view moved, or the picture came too soon)")
    else:
        report.passed.append(text)


# --- Main --------------------------------------------------------------------------------------------------------------


def run_source_checks(tree: pathlib.Path, only: set[str], report: Report) -> None:
    def wanted(name: str) -> bool:
        return not only or name in only

    if wanted("raster-rows"):
        check_raster_rows(tree, report)
    if wanted("framed"):
        check_absent(tree, report, "framed", shader_files(tree),
                     ("framed_through", "framed_shell", "framed_mirror", "kRtFramedCopy", "kRtFramedMirror"),
                     "the glass over a copy of the frame or a mirror's view")
        check_absent(tree, report, "framed", core_files(tree), ("kRtFramedCopy", "kRtFramedMirror"),
                     "a draw marked as glass over the frame's copy")
    if wanted("drop-shadow"):
        check_absent(tree, report, "drop-shadow", core_files(tree) + shader_files(tree), ("kRtDropSunCos", "frame_drop_kept"),
                     "the game's drop shadow kept beside the traced sun's")
    if wanted("rail-glow"):
        check_rail_glow(tree, report)
    if wanted("big-bubble"):
        check_named(tree, report, "big-bubble", "NEBULA_SHADER_BIG_BUBBLE", "the big bubble left to the game's raster")
    if wanted("ocean-sphere-env"):
        check_named(tree, report, "ocean-sphere-env", "NEBULA_SHADER_OCEAN_SPHERE_ENV",
                    "the water sphere's inside enters the opaque structure as a wall")
    if wanted("water-camera"):
        check_named(tree, report, "water-camera", "NEBULA_SHADER_WATER_CAMERA",
                    "the game's under-water filter drawn over the traced water")
    if wanted("landing-setting"):
        check_named(tree, report, "landing-setting", "ray_tracing_landing_shadow", "the menu's landing shadow never reaches the cue")


def grounded_arg(text: str) -> tuple[pathlib.Path, str]:
    path, _, mode = text.rpartition("=") if re.search(r"=(off|airborne|classic)$", text) else (text, "", "airborne")
    return pathlib.Path(path), mode


def main(argv: list[str] | None = None) -> int:
    ap = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    ap.add_argument("--tree", type=pathlib.Path, default=ROOT)
    ap.add_argument("--only", default="", help="source checks to run, by name (comma-separated); none: all")
    ap.add_argument("--no-source", action="store_true", help="the log checks alone")
    ap.add_argument("--grounded", action="append", default=[], type=grounded_arg)
    ap.add_argument("--from-frame", type=int, default=600)
    ap.add_argument("--off", action="append", default=[], type=pathlib.Path)
    ap.add_argument("--off-gpu", action="append", default=[], type=pathlib.Path)
    ap.add_argument("--off-gpu-base", action="append", default=[], type=pathlib.Path)
    ap.add_argument("--finite", action="append", default=[], type=pathlib.Path)
    ap.add_argument("--paths", action="append", default=[], type=pathlib.Path)
    ap.add_argument("--quiet", action="store_true", help="print refusals and unproven checks only")
    args = ap.parse_args(argv)
    only = {o.strip() for o in args.only.split(",") if o.strip()}
    unknown = only - set(SOURCE_CHECKS)
    if unknown:
        ap.error(f"unknown check {', '.join(sorted(unknown))} (of {', '.join(SOURCE_CHECKS)})")

    report = Report()
    if not args.no_source:
        run_source_checks(args.tree.resolve(), only, report)
    for path, mode in args.grounded:
        check_grounded(path, mode, args.from_frame, report)
    for path in args.off:
        check_off(path, report)
    check_off_gpu(args.off_gpu, args.off_gpu_base, report)
    for path in args.finite:
        check_finite(path, report)
    for path in args.paths:
        check_paths(path, report)

    if not args.quiet:
        for p in report.passed:
            print(f"pass     {p}")
    for u in report.unproven:
        print(f"UNPROVEN {u}")
    for f in report.faults:
        print(f"REFUSED  {f}")
    print(f"rt_aaa_invariants: {len(report.faults)} refused, {len(report.unproven)} unproven, {len(report.passed)} passed")
    # Nothing judged (no log given, or none of a kind any check reads) proves nothing: 2, as an unproven check is.
    return 1 if report.faults else 2 if report.unproven or not report.passed else 0


if __name__ == "__main__":
    sys.exit(main())
