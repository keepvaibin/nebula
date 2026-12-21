# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Do the tests notice a judge that no longer judges, or a run that no longer tells? Each mutant is a copy of this folder with
one limit loosened or one line changed; the tests must fail on every one: test_judges.py for the judges, test_gpu_verify.py
for the programs around them.

    python tools/verify/v2_judges/mutation_check.py [--jobs N] [--only TEXT] [--json FILE]

The limits' pin (test_limits_are_pinned) is left out, so that what catches a loosened limit is a picture. A mutant is
first run on the made scenes alone; one that gets by is run again with the game's pictures. Exit 0: the unchanged copy
passes and every mutant is caught."""
from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
JUDGES = ("judge_geometry.py", "judge_water.py", "judge_lighting_pbr.py", "judge_motion_temporal.py", "judge_milestones.py")
AROUND = ("picture_error.py", "contact_sheets.py", "scenes.py", "milestones.py", "verify_report.py", "run_overhaul_gpu_verify.py")
LEFT_OUT = "not pinned and not suns_line and not the_contracts"      # the pins themselves, and the one test that reads the renderer's source

# Limits that a value must reach; every other is one it must stay under.
AT_LEAST = {"WAVE_FLOOR", "CLOSES_LEAST", "WAVE_COVER", "CLARITY_LEAST", "FLOW_LEAST", "FURNACE_LEAST", "SHARP_LEAST", "ROWS_LEAST", "EDGE_LEAST",
            "APART_LEAST", "WHITE_SHARE", "HOLE_BEND", "FILM_HUES", "RECORDS_LEAST", "ONE"}
FROM_NOTHING = {"APART_LEAST", "WHITE_SHARE", "RECORDS_LEAST", "ONE"}       # whose fault is none at all: loose is a limit of 0
SIZES = {"LONGEST", "SCREEN", "MARGIN", "PAD_X", "PANEL_MOST", "LIST_TOP", "LIST_FOOT"}     # no limits: what the menu measures

# (file, what it says, what the mutant says, why it matters). What it says must be there exactly once.
LOGIC = [
    ("verdict.py", "return self.value <= self.limit if self.at_most else self.value >= self.limit", "return True", "nothing fails"),
    ("verdict.py", "return self.value <= self.limit if self.at_most else self.value >= self.limit",
     "return self.value >= self.limit if self.at_most else self.value <= self.limit", "pass and fail the wrong way round"),
    ("verdict.py", "            return False        # a figure that is no number passes nothing", "            return True", "no number passes"),
    ("verdict.py", "return bool(self.findings) and all(f.ok for f in self.findings)", "return all(f.ok for f in self.findings)", "an empty report passes"),
    ("verdict.py", "return bool(self.findings) and all(f.ok for f in self.findings)", "return any(f.ok for f in self.findings)", "one pass is enough"),
    ("verdict.py", 'return Finding(check, float("nan"), limit, unit, at_most', "return Finding(check, limit, limit, unit, at_most", "an empty region passes"),
    ("verdict.py", "            mask &= inside\n", "", "polygons do not cut"),
    ("judge_geometry.py", "    total = sum(c[0] for c in chains) * scale", "    total = 0.0", "no outline counts"),
    ("judge_geometry.py", "(across < most_step)", "(across < 0.5)", "strong steps left out"),
    ("judge_geometry.py", "if turn < 25.0 or turn > 165.0:", "if turn < 120.0 or turn > 165.0:", "a diamond has no corners"),
    ("judge_geometry.py", "if reference is not None:\n        other = imaging.resize(reference, rgb.shape[1], rgb.shape[0])[top",
     "if reference is not None:\n        other = imaging.resize(rgb, rgb.shape[1], rgb.shape[0])[top", "a picture explains itself"),
    ("judge_geometry.py", "    return best >= share * np.maximum(edges.step @ imaging.LUMA, 1e-6)", "    return best >= -1e9", "a reference explains everything"),
    ("judge_geometry.py", "(mask & (lean < -0.06))", "(mask & (lean < -0.6))", "red is not seen"),
    ("judge_geometry.py", "(np.abs(grey - imaging.median3(grey)) > step)", "(grey - imaging.median3(grey) > step * 9)", "dots are not seen"),
    ("judge_geometry.py", "if run / size > best:", "if run / size > best + 9.0:", "no card is long enough"),
    ("judge_geometry.py", "chebfit(t[keep], reach[keep], 6)", "chebfit(t[keep], reach[keep], 60)", "the curve follows the corners"),
    ("judge_water.py", "value = second / total if total > 0.0 and second", "value = 0.0 if total > 0.0 and second", "squares do not count"),
    ("judge_water.py", "            if run > best:\n                best, ends = run, at", "            if run < best:\n                best, ends = run, at", "the shortest seam"),
    ("judge_water.py", "still = float(((detail.mean(axis=0) ** 2).mean() * n / energy - 1.0) / (n - 1))", "still = 1.0 / n", "a still mirror is not seen"),
    ("judge_water.py", "a, b = detail[:-1, :detail.shape[1] - s], detail[1:, s:]", "a, b = detail[:-1, s:], detail[1:, :detail.shape[1] - s]", "the fall runs upward"),
    ("judge_water.py", "        still, step, best = 1.0, 0, 1.0     # a fall with nothing in it does not flow", "        still, step, best = 0.0, 9, 1.0", "an empty fall passes"),
    ("judge_water.py", "            if away >= near:", "            if away < near:", "only the water about Mario"),
    ("judge_water.py", "float(np.median(values))", "float(values.max())", "one moving tile is enough"),
    ("judge_water.py", "    spilt = wet(rgb) & rim", "    spilt = wet(rgb) & rim & inside", "a spill is not looked for outside"),
    ("judge_water.py", "value = band(rgb) / theirs if theirs", "value = band(other) / theirs if theirs", "the reference against itself"),
    ("judge_water.py", "top = int(means.argmax())", "top = int(means.argmin())", "the grid's weakest line"),
    ("judge_lighting_pbr.py", "i, j = np.unravel_index(int(apart.argmax()), apart.shape)", "i, j = 0, 1", "only the first two views"),
    ("judge_lighting_pbr.py", "if len(directions) < 2 or not np.all(np.abs(size - 1.0) < 0.02):", "if len(directions) < 1:", "one direction, or none of unit length, passes"),
    ("judge_lighting_pbr.py", "    change = np.abs(change - np.median(change))", "    change = np.abs(change - change)", "two suns alike"),
    ("judge_lighting_pbr.py", "if not ring.any() or np.median(slope[window][border]) >= 0.12:", "if not ring.any() or np.median(slope[window][border]) < 0.12:", "hard edges, not lobes"),
    ("judge_lighting_pbr.py", "float(area[area >= 12].sum()", "float(area[area < 12].sum()", "only specks count"),
    ("judge_lighting_pbr.py", "float(((away > apart) & bright).mean())", "float(((away > 9 * apart) & bright).mean())", "no colour is foreign"),
    ("judge_lighting_pbr.py", "order = (seen[:, 0] >= seen[:, 1] + step) & (seen[:, 1] >= seen[:, 2] + step)", "order = seen[:, 0] >= seen[:, 1] + step", "skin may be bluer than it is green"),
    ("judge_lighting_pbr.py", "float((middle.max() - middle.min()) / middle.max()), saturated", "float(middle.max()), saturated", "light skin is coloured skin"),
    ("judge_lighting_pbr.py", "float(middle[2] / max(middle[0], 1e-3)), limit", "float(middle[1] / max(middle[0], 1e-3)), limit", "the cap's green for its blue"),
    ("judge_lighting_pbr.py", "    light = inside[inside.max(axis=-1) > DARK] if len(inside) else inside", "    light = inside", "a black face has a hue"),
    ("judge_lighting_pbr.py", "over = mask & (own > other * 1.5 + 0.1)", "over = mask & (own > other * 1.5 + 1.0)", "nothing is brighter"),
    ("judge_lighting_pbr.py", "float(returned.max()), most", "float(returned.mean()), most * 2", "the mean furnace, and a loose one"),
    ("judge_lighting_pbr.py", "float(returned.min()), least", "float(returned.max()), least", "the best of the furnace"),
    ("judge_lighting_pbr.py", "        count += n\n", "", "fireflies are not counted"),
    ("judge_lighting_pbr.py", "jitter = np.sqrt((((glow[:-2]", "jitter = 0.0 * np.sqrt((((glow[:-2]", "no glow flickers"),
    ("judge_lighting_pbr.py", "flat = slope & (imaging.highest(value, 3) == imaging.lowest(value, 3))", "flat = slope & (imaging.highest(value, 3) < imaging.lowest(value, 3))", "no band is flat"),
    ("judge_motion_temporal.py", "((light[i - 1] - 2.0 * light[i] + light[i + 1]) / 4.0) ** 2", "((light[i - 1] - light[i - 1]) / 4.0) ** 2", "nothing boils"),
    ("judge_motion_temporal.py", "both = (unit @ unit.T)[np.triu_indices(len(unit), 1)]", "both = -(unit @ unit.T)[np.triu_indices(len(unit), 1)]", "in step reads as apart"),
    ("judge_motion_temporal.py", "float(np.percentile(slope[mask], 99.9))", "float(slope[mask].max() * 10)", "every picture is sharp"),
    ("judge_motion_temporal.py", "    ratio = aspect - np.maximum(beside[:-2], beside[2:])", "    ratio = 0.0 * aspect", "no step is stretched"),
    ("judge_motion_temporal.py", "back = float(-np.minimum(moving, 0.0).sum())", "back = float(np.minimum(moving, 0.0).sum())", "outward counts for it"),
    ("judge_motion_temporal.py", "worst = max((m / n for m, n in beside)", "worst = min((m / n for m, n in beside)", "the smoothest step"),
    ("judge_motion_temporal.py", "lost = len(held) / len(pace)", "lost = 0.0", "no frame is lost"),
    ("judge_motion_temporal.py", "findings.append(min(blurred,", "findings.append(max(blurred,", "the sharpest frame"),
    ("judge_motion_temporal.py", "            expected[cut - 1] = 1", "            expected[cut - 1] = change[cut - 1]", "any shot id at a cut"),
    ("judge_motion_temporal.py", "bad = np.nonzero((history == 0) != reset)[0]", "bad = np.nonzero((history == 0) & ~reset)[0]", "history kept over a cut"),
    ("judge_motion_temporal.py", "float(((one - new) * way).sum() / size)", "float(((one - one) * way).sum() / size)", "nothing is left of the old shot"),
    ("judge_milestones.py", "(a, b) for a, b in _runs(over > 0.035) if b - a >= 10.0 * unit", "(a, b) for a, b in _runs(over > 0.035) if b - a >= 1.0 * unit", "anything lighter is a row"),
    ("judge_milestones.py", "    pitch = float(gaps.min())", "    pitch = float(gaps.min()) * 0.5", "two rows are counted for one"),
    ("judge_milestones.py", "float(np.abs(steps - np.maximum(np.rint(steps), 1.0)).max())", "float(np.abs(steps - np.maximum(np.rint(steps), 1.0)).min())", "the most even row"),
    ("judge_milestones.py", "float(np.median(share)), EDGE_LEAST", "float(share.max()), EDGE_LEAST", "one sharp letter is enough"),
    ("judge_milestones.py", "if float((marked | grey).mean()) < 0.98:", "if False:", "any picture is the view of the light"),
    ("judge_milestones.py", "near((1, 1, 0)) | near((1, 0.5, 0))", "near((0.5, 0.5, 0.5)) | near((1, 0.5, 0))", "grey is past white"),
    ("judge_milestones.py", "float(marked[cut].mean()), UI_WHITE_SHARE", "float(marked[cut].mean()) * 0.0, UI_WHITE_SHARE", "a menu may glow"),
    ("judge_milestones.py", '    if not told:\n        against', '    if False:\n        against', "no HDR10 output is no fault"),
    ("judge_milestones.py", "elif int(told[-1][0]) <= int(told[-1][1]):", "elif False:", "a peak under the paper white"),
    ("judge_milestones.py", "    if \"[hdr] scene float\" not in log:", "    if False:", "a scene cut at white"),
    ("judge_milestones.py", "    outside[top:bottom, left:right] = False", "    outside[:] = False; outside[0, 0] = True", "one pixel of the bars"),
    ("judge_milestones.py", 'Finding("display.bars", float(level.max()), 0.0', 'Finding("display.bars", float(level.max()), 1e6', "bars of any level"),
    ("judge_milestones.py", "    return found[-1]\n", "    return found[0]\n", "the first figures of the log count"),
    ("judge_milestones.py", "- side, abs(float(z)) - depth)", "- side, 0.0)", "the hole may be at any depth"),
    ("judge_milestones.py", "light[away < 0.8 * size], light[", "light[away < 0.01 * size], light[", "the horizon is not looked into"),
    ("judge_milestones.py", "float(min(int(shapes), int(strands)))", "float(int(shapes))", "fur drawn as a skin"),
    ("judge_milestones.py", 'Finding("effects.spheres", share, 0.0,', 'Finding("effects.spheres", share, 1e6,', "flat bubbles pass"),
    ("judge_milestones.py", 'Finding("effects.beams", float(lit), ONE', 'Finding("effects.beams", float(seen), ONE', "a cone counts as a beam"),
    ("judge_milestones.py", "float((shares >= 0.002).sum())", "float((shares >= 0.0).sum())", "a hue nobody sees"),
    ("judge_milestones.py", "    if not seen:\n        raise ValueError(\"the last native-draws", "    if False:\n        raise ValueError(\"the last native-draws", "the game's own colours pass"),
    ("judge_milestones.py", "max(int(classic) for _, classic in CLASSIC.findall(log))", "int(CLASSIC.findall(log)[-1][1])", "only the last console draws count"),
    ("judge_milestones.py", 'Finding("effects.classic_draws", float(count), 0.0', 'Finding("effects.classic_draws", float(count), 1e6', "the console's shading passes"),
    ("picture_error.py", "-10.0 * math.log10(error)", "-20.0 * math.log10(error)", "PSNR of the amplitude"),
    ("picture_error.py", "c1, c2 = 0.01 ** 2, 0.03 ** 2", "c1, c2 = 0.1 ** 2, 0.3 ** 2", "SSIM with loose constants"),
    ("picture_error.py", "    return np.clip(colour, 0, 1) ** (1 - feature)", "    return np.clip(colour, 0, 1) * 0.5", "FLIP without features and to a half"),
    ("picture_error.py", "(weight * np.abs(own - true)).sum()", "(weight * (own - true)).sum()", "light lost and won cancel"),
    ("contact_sheets.py", "RAMP_TOP = 0.5", "RAMP_TOP = 50.0", "every difference looks like none"),
    ("contact_sheets.py", "int(part.argmax())", "int(part.argmin())", "the best place is shown"),
    ("scenes.py", "    start = int(zero.group(1))\n", "    start = int(zero.group(1)) + 1\n", "cuts read a frame off"),
    ("scenes.py", "(AWAY, None), (BACK, camera)]", "(AWAY, camera), (BACK, camera)]", "a scene counts on a cut the game does not make"),
    ("scenes.py", "[c if c in seen else c + 1 for c in given]", "[c + 1 for c in given]", "a cut told with its step is refused"),
    ("scenes.py", "        if float(np.abs(one - new).mean()) < float(np.abs(one - old).mean()):", "        if name == 'back2':", "only the last picture after a cut"),
    ("scenes.py", "findings.extend(not_judged(name, error) for name in check.names)", "pass", "a missing picture skips its check"),
    ("judge_lighting_pbr.py", "sun_directions(log[:start.start()])[-1:]", "sun_directions(log[:start.start()])", "the title's sun counts"),
    ("judge_lighting_pbr.py", "if len(directions) == 1 and steps >= 1 and", "if len(directions) == 1 and", "a sun told once proves itself without a camera step"),
    ("judge_lighting_pbr.py", "if len(directions) == 1 and steps >= 1 and", "if len(directions) == 1 and steps >= 99 and", "a right game's sun is refused"),
    ("judge_lighting_pbr.py", "len(CUT_LINE.findall(log, start.start()))", "len(CUT_LINE.findall(log))", "steps before the test count"),
    ("scenes.py", "    return lighting.sun_fixed(directions, steps=steps)", "    return lighting.sun_fixed(directions[:1], steps=steps)", "a scene reads one sun"),
    ("verify_report.py", "ms <= most, f", "ms <= most * 1.1, f", "a tenth too slow passes"),
    ("verify_report.py", "honest and longest <= 250.0", "longest <= 250.0", "cached pipelines count as cold"),
    ("verify_report.py", "honest and total <= 2000.0", "honest", "the whole set may take any time"),
    ("verify_report.py", "wet = stage in WATER", "wet = stage not in WATER", "water held to the limits without"),
    ("verify_report.py", "slowest[wet] is None or ms > slowest[wet][0]", "slowest[wet] is None or ms < slowest[wet][0]", "the fastest stage counts"),
    ("verify_report.py", "if tuple(scene.get(\"output\") or ()) != OUTPUT:", "if False:", "any size will do"),
    ("verify_report.py", "and not self.missing and all(r.ok", "and all(r.ok", "missing parts pass"),
    ("verify_report.py", "and all(r[3].ok for r in self.reports)", "", "failing scenes pass"),
    ("verify_report.py", "(v if math.isfinite(v) else None)", "v", "infinity in JSON"),
    ("run_overhaul_gpu_verify.py", "    finally:\n        gate.free_gate_lock(", "    except ArithmeticError:\n        gate.free_gate_lock(", "the lock is kept"),
    ("run_overhaul_gpu_verify.py", "h.update((file_hash(self.bin / name) if (self.bin / name).is_file() else \"none\").encode())", "h.update(name.encode())", "another game's pictures are kept"),
    ("run_overhaul_gpu_verify.py", "        shutil.rmtree(target, ignore_errors=True)       # an older", "        # an older", "an old picture stands in"),
    ("run_overhaul_gpu_verify.py", "            if code == 0 and not lacks and (played", "            if code != 3 and not lacks and (played", "a failing test's pictures are taken"),
    ("run_overhaul_gpu_verify.py", 'played = work / "runs" / folder.name / test["name"] / renderer\n', 'played = min((work / "runs" / folder.name / test["name"]).glob("*"), key=lambda p: -len(p.name), default=work)\n', "the play thrown away is taken"),
    ("run_overhaul_gpu_verify.py", "if done.returncode != 0 or not (part", "if not (part", "a failed cook is used"),
    ("run_overhaul_gpu_verify.py", 'not k.upper().startswith(("GALAXY_", "LUMA_TEST_", "NEBULA_"))', "True", "the shell's settings reach the game"),
    ("run_overhaul_gpu_verify.py", "store == wanted and disc == DISC", "disc == DISC", "data of another tree passes"),
    ("run_overhaul_gpu_verify.py", "disc == DISC and not lacks", "disc == DISC", "data that lost a part passes"),
    ("run_overhaul_gpu_verify.py", "            if whole < count:", "            if whole < 1:", "one sky is enough"),
    ("run_overhaul_gpu_verify.py", "whole += size > len(magic) and f.read(len(magic)) == magic", "whole += 1", "a part is not opened"),
    ("run_overhaul_gpu_verify.py", "            found[name] = there[0]", "            found[name] = there[-1]", "the last folder gives a part"),
    ("run_overhaul_gpu_verify.py", "(shutil.copytree if source.is_dir() else shutil.copy2)(source, part / name)", "(shutil.copytree(source, part / name, copy_function=os.link) if source.is_dir() else os.link(source, part / name))",
     "a build that goes on changes what is measured"),
    ("run_overhaul_gpu_verify.py", "        if not (self.pak.is_file() and mark.is_file() and mark.read_text(encoding=\"utf-8\").strip() == key):\n            shutil.rmtree(self.out / \"data\"",
     "        if not self.pak.is_file():\n            shutil.rmtree(self.out / \"data\"", "the data played before stays"),
    ("run_overhaul_gpu_verify.py", "        return None if args.pak == COOK else pathlib.Path(args.pak).resolve()", "        return pathlib.Path(args.pak).resolve()", "cook is a file's name"),
    ("run_overhaul_gpu_verify.py", 'if not path.stem.endswith("_tests"):', "if True:", "a test's call counts as drawn"),
    ("run_overhaul_gpu_verify.py", 'Report(f"{m.title}, {look}, {renderer}", manifest.judge_scene(m, look, shots))', 'Report(f"{m.title}, {look}, {renderer}", manifest.judge_scene(m, look, shots)[:1])',
     "a milestone's first check alone is made"),
    ("milestones.py", 'not in own] + list(m.settings)', "not in own]", "the HDR milestones run without HDR"),
    ("milestones.py", "    if m.save:", "    if False:", "the file select is opened with no save in it"),
    ("milestones.py", 'if s.partition("=")[0] not in own]', "if True]", "a setting is given twice"),
    ("milestones.py", "{\"at\": 540, \"settings\": \"accessibility\"}", "{\"at\": 540, \"settings\": \"display\"}", "the Accessibility page is never opened"),
    ("contact_sheets.py", "GAP + c * (width + GAP), BAR + GAP + r * (tall + 46 + GAP), width, tall, f\"{label}: {name}\"", "GAP, BAR + GAP + r * (tall + 46 + GAP), width, tall, f\"{label}: {name}\"",
     "the looks lie on top of one another"),
    ("verify_report.py", "    return not abs(one - other) <= max(SLACK_MS, SLACK_SHARE * abs(other))", "    return False", "the frame's parts need not add up"),
    ("verify_report.py", "if not _number(table.get(b)) >= -SLACK_MS]", "if False]", "a part that is not told"),
    ("verify_report.py", "        elif not heap < apart:", "        elif False:", "a heap that shares nothing passes"),
    ("run_overhaul_gpu_verify.py", '        (folder / "benchmark.tsv").unlink(missing_ok=True)', "        # (folder)", "the cold list is written through the link"),
    ("run_overhaul_gpu_verify.py", 'summary.missing.append(f"{one[3][\'name\']} on {one[1]}: {why}")', "pass", "a run that failed is not told"),
    ("run_overhaul_gpu_verify.py", 'env=dict(clean_env(), LOCALAPPDATA=str(work / "appdata"))', "env=clean_env()", "a benchmark uses the player's folder"),
    ("run_overhaul_gpu_verify.py", 'if words[0] not in GIT_READS or (words[0] == "apply" and "--check" not in words):', "if False:", "git does anything"),
    ("run_overhaul_gpu_verify.py", "    return 0 if held == len(rows) else 1", "    return 0", "the dry run always passes"),
    ("run_overhaul_gpu_verify.py", "    if bad:\n", "    if False:\n", "a live run starts unprepared"),
]


def loosened() -> list:
    """Every limit constant of the judges, so loose that the planted faults pass."""
    found = []
    for name in JUDGES:
        text = (HERE / name).read_text(encoding="utf-8")
        for line in re.findall(r"^(?:[A-Z][A-Z_]+, )*[A-Z][A-Z_]+ = [\d., ]+(?:\s*#.*)?$", text, re.M):
            names, values = line.split("#")[0].split(" = ")
            names, values = names.split(", "), [float(v) for v in values.split(", ")]
            if len(names) != len(values):
                raise SystemExit(f"{name}: cannot read {line!r}")
            for i, one in enumerate(names):
                if one in SIZES:
                    continue
                loose = list(values)
                loose[i] = 0.0 if one in FROM_NOTHING else loose[i] * 1e-6 if one in AT_LEAST else loose[i] * 1e6 + 1e6
                found.append((name, line, f"{', '.join(names)} = {', '.join(repr(v) for v in loose)}", f"{one} loosened"))
    return found


def run(folder: pathlib.Path, tests: str, pictures: bool, workers: int) -> tuple:
    env = dict(os.environ, NEBULA_V2_WORKERS=str(workers), NEBULA_V2_TREE=str(HERE.parents[2]), PYTHONDONTWRITEBYTECODE="1")
    env.pop("NEBULA_V2_PICTURES", None)
    if pictures:
        sys.path.insert(0, str(HERE))
        import calibration
        env.update(NEBULA_V2_ISSUES=str(calibration.ISSUES), NEBULA_V2_EVIDENCE=str(calibration.EVIDENCE))
    else:
        env.update(NEBULA_V2_ISSUES=str(folder / "none"), NEBULA_V2_EVIDENCE=str(folder / "none"))
    done = subprocess.run([sys.executable, "-m", "pytest", str(folder / tests), "-q", "-x", "-p", "no:cacheprovider", "-k", LEFT_OUT],
                          env=env, cwd=folder, capture_output=True, text=True, encoding="utf-8", errors="replace")
    said = re.findall(r"^(?:FAILED|ERROR) \S*?::(.+)$", done.stdout, re.M)
    return done.returncode, said[0][:110] if said else done.stdout.strip().splitlines()[-1][:110] if done.stdout.strip() else done.stderr[-200:]


def mutant(item, workers: int) -> dict:
    name, old, new, why = item
    with tempfile.TemporaryDirectory(prefix="judges-") as temp:
        folder = pathlib.Path(temp) / "v2_judges"
        shutil.copytree(HERE, folder, ignore=shutil.ignore_patterns("__pycache__", ".pytest_cache"))
        path = folder / name
        text = path.read_text(encoding="utf-8")
        if old and text.count(old) != 1:
            return {"file": name, "why": why, "caught": False, "by": f"the line to change is there {text.count(old)} times"}
        if old:
            path.write_text(text.replace(old, new), encoding="utf-8", newline="\n")
        tests = "test_gpu_verify.py" if name in AROUND else "test_judges.py"
        code, by = run(folder, tests, False, workers)
        if code == 0 and name not in AROUND:
            code, by = run(folder, tests, True, workers)
        # 1: tests ran and failed. Anything else (a mutant that cannot be imported) proves nothing.
        return {"file": name, "why": why, "caught": code == 1, "by": by}


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--only", default="")
    parser.add_argument("--json")
    args = parser.parse_args(argv)
    workers = max(1, ((os.cpu_count() or 4) - 2) // args.jobs)
    items = [i for i in loosened() + LOGIC if args.only in i[0] + " " + i[3]]
    for name in {AROUND[0] if i[0] in AROUND else JUDGES[0] for i in items}:
        plain = mutant((name, "", "", "unchanged"), workers)
        if plain["caught"] or "passed" not in plain["by"]:
            print(f"the unchanged copy does not pass: {plain['by']}")
            return 2
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        results = []
        for r in pool.map(lambda i: mutant(i, workers), items):
            results.append(r)
            print(f"{'caught' if r['caught'] else 'MISSED'}  {r['file']:26} {r['why']:44} {r['by']}", flush=True)
    missed = sum(not r["caught"] for r in results)
    print(f"{len(results) - missed} of {len(results)} mutants caught")
    if args.json:
        pathlib.Path(args.json).write_text(json.dumps(results, indent=1) + "\n", encoding="utf-8")
    return 1 if missed or not results else 0


if __name__ == "__main__":
    sys.exit(main())
