# SPDX-License-Identifier: GPL-3.0-only
"""The verification run around the judges: measures against a reference, contact sheets, scenes, limits of speed, the report,
and a whole live run in which stand-in programs take the game's place (no game is started, the machine's lock is not touched).

    python -m pytest tools/verify/v2_judges/test_gpu_verify.py"""
from __future__ import annotations

import copy
import dataclasses
import json
import math
import os
import pathlib
import re
import subprocess
import sys

import numpy as np
import pytest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import contact_sheets  # noqa: E402
import imaging  # noqa: E402
import judge_milestones  # noqa: E402
import judge_motion_temporal as motion  # noqa: E402
import milestones  # noqa: E402
import picture_error  # noqa: E402
import run_overhaul_gpu_verify as run  # noqa: E402
import scenes  # noqa: E402
import synthetic as made  # noqa: E402
import verify_report as vr  # noqa: E402
from scenes import BUILT_IN, ENHANCED, LOOKS, ORIGINAL, TRACED  # noqa: E402
from verdict import Finding, Report  # noqa: E402


# ---- measures against a reference -----------------------------------------------------------------------------------

@pytest.fixture(scope="module")
def scene():
    return made.leaf(False)


def test_equal_pictures_have_no_error(scene):
    found = picture_error.compare(scene, scene)
    assert math.isinf(found["psnr"]) and found["flip"] == 0.0 and found["light_error"] == 0.0 and abs(found["ssim"] - 1.0) < 1e-9


def test_psnr_is_its_formula():
    a, b = np.full((40, 60, 3), 0.5), np.full((40, 60, 3), 0.6)
    assert abs(picture_error.psnr(a, b) - 20.0) < 1e-6
    half = a.copy()
    half[:20] += 0.1
    assert abs(picture_error.psnr(half, a) - (20.0 + 10.0 * math.log10(2.0))) < 1e-6


def test_ssim_is_its_formula():
    """Two even pictures: only the term of the means is left, (2ab + c1) / (a^2 + b^2 + c1)."""
    a, b = np.full((40, 60, 3), 0.3), np.full((40, 60, 3), 0.6)
    assert abs(picture_error.ssim(a, b) - (2 * 0.18 + 1e-4) / (0.09 + 0.36 + 1e-4)) < 1e-6
    x = np.indices((64, 64)).sum(axis=0) % 2 * 0.5 + 0.25       # a board and its negative: the structure turned over
    board = np.repeat(x[..., None], 3, axis=2)
    assert picture_error.ssim(board, 1.0 - board) < -0.9


def test_flip_has_the_ends_it_is_built_on():
    """Green against blue is the largest difference the measure knows; a picture against itself the smallest."""
    green, blue = np.zeros((80, 80, 3), np.float32), np.zeros((80, 80, 3), np.float32)
    green[..., 1] = blue[..., 2] = 1.0
    assert abs(float(picture_error.flip_map(green, blue).mean()) - 1.0) < 1e-6
    assert np.allclose(picture_error.flip_map(green, blue), picture_error.flip_map(blue, green), atol=1e-9)


def test_flip_sees_what_an_eye_sees():
    """Fine chroma noise is seen less than the same difference in one broad patch, and a lost edge is seen more than nothing."""
    grey = np.full((160, 160, 3), 0.5, np.float32)
    fine, broad = grey.copy(), grey.copy()
    fine[..., 2] += 0.15 * (np.indices((160, 160)).sum(axis=0) % 2 * 2 - 1)
    broad[:, :80, 2] += 0.15
    broad[:, 80:, 2] -= 0.15
    assert float(picture_error.flip_map(fine, grey).mean()) < 0.35 * float(picture_error.flip_map(broad, grey).mean())


def test_light_error_is_a_share_of_the_light(scene):
    light = imaging.linear(scene) * 0.4
    one, twice, none = imaging.encode(light), imaging.encode(2.0 * light), np.zeros_like(scene)
    assert abs(picture_error.light_error(twice, one) - 1.0) < 0.01
    assert abs(picture_error.light_error(none, one) - 1.0) < 0.01


@pytest.mark.parametrize("fault", ["noise", "blur", "darker", "shifted"])
def test_every_measure_tells_a_worse_picture(scene, fault):
    def spoilt(much: float) -> np.ndarray:
        if fault == "noise":
            return np.clip(scene + np.random.default_rng(3).normal(0.0, 0.03 * much, scene.shape), 0, 1).astype(np.float32)
        if fault == "blur":
            return np.stack([imaging.gaussian(scene[..., c].astype(np.float64), 1.2 * much) for c in range(3)], axis=-1).astype(np.float32)
        if fault == "darker":
            return (scene * (1.0 - 0.1 * much)).astype(np.float32)
        return np.roll(scene, round(2 * much), axis=1)
    little, more = (picture_error.compare(spoilt(m), scene) for m in (1.0, 3.0))
    assert more["psnr"] < little["psnr"] < 70.0
    assert more["ssim"] < little["ssim"] < 1.0
    assert more["flip"] > little["flip"] > 0.0
    assert more["light_error"] > little["light_error"] > 0.0


def test_pictures_of_two_sizes_are_refused():
    with pytest.raises(ValueError):
        picture_error.compare(np.zeros((4, 6, 3)), np.zeros((6, 4, 3)))


# ---- contact sheets -------------------------------------------------------------------------------------------------

GOOD = Report("good").add(Finding("geometry.facets", 0.1, 0.5, ""))
BAD = Report("bad").add(Finding("geometry.facets", 0.9, 0.5, "", box=(40, 40, 120, 100), advice="facets"))


def test_the_heat_is_one_way():
    """More difference is always lighter, up to the scale's end; beyond it the scale's last colour."""
    top = contact_sheets.RAMP_TOP
    light = contact_sheets.heat(np.linspace(0, top, 64)[None, :])[0].astype(np.float64) @ imaging.LUMA
    assert (np.diff(light) > 0).all()
    assert np.allclose(contact_sheets.heat(np.array([[top, 1.0]])), contact_sheets.RAMP[-1] / 255.0, atol=1e-6)


def test_a_looks_sheet_is_4k_and_measured(tmp_path, scene):
    worse = scene.copy()
    worse[100:140, 200:260] = 1.0 - worse[100:140, 200:260]
    found = contact_sheets.looks_sheet(tmp_path / "a.png", "Leaf", worse, scene, worse, scene, {"traced": GOOD}, "made")
    sheet = imaging.load(tmp_path / "a.png")
    assert sheet.shape[:2] == (2160, 3840)
    assert math.isinf(found["enhanced"]["psnr"]) and found["traced"] == found["original"] and found["traced"]["psnr"] < 40.0
    x, y, w, h = contact_sheets._worst_place(picture_error.flip_map(worse, scene), 80, 60)
    assert x <= 205 and x + w >= 255 and y <= 105 and y + h >= 135


def test_a_sheet_shows_the_verdict(tmp_path, scene):
    """The header of a failing view is not that of a passing one, and a view no one judged looks like neither."""
    heads = []
    for name, report in (("good", GOOD), ("bad", BAD), ("none", None)):
        contact_sheets.before_after_sheet(tmp_path / f"{name}.png", "Leaf", scene, scene, report, report)
        heads.append(imaging.load(tmp_path / f"{name}.png")[:contact_sheets.BAR])
    for a, b in ((0, 1), (0, 2), (1, 2)):
        assert np.abs(heads[a] - heads[b]).max() > 0.3
    # The failing sheet holds more red than the passing one.
    red = [float(((h[..., 0] > 0.6) & (h[..., 1] < 0.45) & (h[..., 2] < 0.45)).mean()) for h in heads]
    assert red[1] > red[0] and red[1] > red[2]


def test_a_milestones_sheet_has_a_column_a_look(tmp_path, scene):
    """A picture a look side by side, a row a picture; what is missing is said and the sheet is still one of 4K."""
    path = tmp_path / "menu.png"
    reports = {ENHANCED: Report("e", [Finding("interface.rows", 9.0, 9.0, "rows", False)]), TRACED: Report("t", [Finding("interface.rows", 6.0, 9.0, "rows", False)])}
    contact_sheets.milestone_sheet(path, "The menu", [(ENHANCED, "Enhanced"), (TRACED, "Ray Traced")], [("display", {ENHANCED: scene, TRACED: scene}), ("accessibility", {ENHANCED: scene, TRACED: None})], reports, "what it is")
    whole = imaging.load(path)
    assert whole.shape == (2160, 3840, 3)
    ground = np.array([int(contact_sheets.SURFACE[i:i + 2], 16) for i in (1, 3, 5)]) / 255.0 if isinstance(contact_sheets.SURFACE, str) else np.array(contact_sheets.SURFACE) / 255.0
    drawn = (np.abs(whole - ground).max(axis=-1) > 0.1)
    quarters = [drawn[y0:y1, x0:x1].mean() for y0, y1 in ((300, 1150), (1250, 2100)) for x0, x1 in ((40, 1880), (1960, 3800))]
    assert min(quarters[:3]) > 0.3 and quarters[3] < 0.1, quarters


def test_a_sheet_is_made_of_what_there_is(tmp_path, scene):
    assert contact_sheets.looks_sheet(tmp_path / "a.png", "Leaf", None, scene, None, None) == {}
    assert contact_sheets.before_after_sheet(tmp_path / "b.png", "Leaf", None, scene) == {}
    for name in ("a", "b"):
        assert imaging.load(tmp_path / f"{name}.png").shape == (2160, 3840, 3)


# ---- scenes ---------------------------------------------------------------------------------------------------------

def told(*cuts, zero=1000, sun="") -> str:
    return "\n".join([f"[rt] camera cut at game frame {zero - 40}", f"harness: frame 0 is game frame {zero}", *(f"[rt] camera cut at game frame {zero + c + 1}" for c in cuts), sun])


def shots_of(log: str, **pictures):
    return scenes.Shots(lambda n: pictures.get(n), log)


def test_a_camera_step_is_read_from_the_log():
    good = scenes._cuts(shots_of(told(scenes.POSE, scenes.AWAY, scenes.BACK)))
    assert good and all(f.ok for f in good), [f.line() for f in good]


def test_the_cut_may_come_with_the_step_that_gives_the_camera_back():
    """Given back, the game's camera cuts with the step or a frame on; taken again it shows exactly one frame on."""
    for away, back, right in ((-1, 0, True), (0, 0, True), (1, 0, False), (-2, 0, False), (0, -1, False), (0, 1, False)):
        found = scenes._cuts(shots_of(told(scenes.POSE, scenes.AWAY + away, scenes.BACK + back)))
        assert all(f.ok for f in found) == right, (away, back)


def test_the_game_cuts_where_a_scene_says():
    """The game's own rule (LumaMainCameraCuts.hpp) over each run's camera steps: a held camera's first showing and the game's
    camera shown again are cuts, a held camera that moves is none. A scene that counted on another cut would fail a right game."""
    for s in scenes.SCENES:
        for test in (scenes.scene_test(s, TRACED, run.SETTINGS[TRACED], run.WINDOW), scenes.reference_test(s, run.SETTINGS["reference"], run.WINDOW)):
            held, cuts = False, []
            for step in test["steps"]:
                if "camera" in step:
                    takes = step["camera"] is not False
                    if takes != held:
                        cuts.append(step["at"])
                    held = takes
            assert cuts == ([] if s.camera is None else [scenes.POSE, scenes.AWAY, scenes.BACK]), s.key
            assert held == (s.camera is not None), s.key


def test_real_logs_tell_their_cuts():
    """Logs of the game (m19): the cuts where the test stepped the camera, told one frame on, and none other."""
    for name, steps in (("sun-egg-with-mario", (136, 240)), ("sun-battlerock-walks", (240,)), ("sun-beach-steady", (200,))):
        path = run.calibration.EVIDENCE / "calibration" / f"{name}.log"
        if not path.is_file():
            pytest.skip(f"{path} is not on this machine")
        log = path.read_text(encoding="utf-8")
        assert all(f.ok for f in motion.shot_resets(*scenes.cut_record(log, 100, 300, steps))), name
        assert not all(f.ok for f in motion.shot_resets(*scenes.cut_record(log, 100, 300, (*steps, 260)))), name
        assert not all(f.ok for f in motion.shot_resets(*scenes.cut_record(log, 100, 300, steps[1:]))), name


@pytest.mark.parametrize("cuts", [(scenes.POSE, scenes.AWAY), (scenes.POSE, scenes.BACK), (scenes.POSE,), (scenes.POSE, scenes.AWAY, scenes.AWAY + 4, scenes.BACK),
                                  (scenes.POSE, scenes.AWAY + 1, scenes.BACK), (scenes.POSE, scenes.AWAY, scenes.BACK + 2)])
def test_a_cut_lost_added_or_late_fails(cuts):
    assert not all(f.ok for f in scenes._cuts(shots_of(told(*cuts))))


def test_a_log_without_the_tests_start_fails():
    assert not all(f.ok for f in scenes._cuts(shots_of("[rt] camera cut at game frame 5")))


def test_every_traced_scene_with_a_camera_holds_the_sun():
    """One sun a stage: a scene whose log tells a second direction fails, one told once over the camera's steps does not."""
    sun = "[rt] the traced sun: the stage's row (toward {} in the world, 33.0 degrees over the ground)"
    steps = told(scenes.POSE, scenes.AWAY, scenes.BACK)
    for s in scenes.SCENES:
        if s.camera is None:
            continue
        for log, right in ((sun.format("0.000 1.000 0.000") + "\n" + steps, True), (sun.format("0.000 1.000 0.000") + "\n" + steps + sun.format("0.000 0.000 1.000"), False)):
            found = [f for f in scenes.judge_scene(s, TRACED, shots_of(log)) if f.check == "lighting.sun_fixed"]
            assert len(found) == 1 and found[0].ok == right, s.key


def test_the_old_shot_after_a_cut_is_seen(scene):
    old, new = np.roll(scene, 170, axis=1)[::-1].copy(), scene
    mixed = imaging.encode(0.4 * imaging.linear(old) + 0.6 * imaging.linear(new)).astype(np.float32)
    clean = scenes._after_cut(shots_of("", away=old, fresh=new, back0=old, back1=new, back2=new))
    ghost = scenes._after_cut(shots_of("", away=old, fresh=new, back0=old, back1=mixed, back2=new))
    stuck = scenes._after_cut(shots_of("", away=old, fresh=new, back0=old, back1=old, back2=old))
    assert clean.ok and not ghost.ok and not stuck.ok and abs(ghost.value - 0.4) < 0.05


@pytest.mark.parametrize("look", LOOKS + (BUILT_IN,))
def test_a_missing_picture_never_skips_a_check(look):
    for scene_ in scenes.SCENES:
        wanted = [n for c in scene_.checks if look in c.looks for n in c.names]
        found = scenes.judge_scene(scene_, look, shots_of(""))
        assert {f.check for f in found} >= set(wanted) and not any(f.ok for f in found), scene_.key


def test_the_manifest_is_whole():
    assert [s.number for s in scenes.SCENES] == list(range(1, 17))
    whole = run.Plan()
    assert whole.partial == [] and len(whole.scenes) == 16 and whole.looks == LOOKS + (BUILT_IN,) and whole.renderers == ("d3d12", "vulkan")
    runs = whole.runs()
    assert len({(n, r, look) for n, r, look, _, _ in runs}) == len(runs)
    by_name = {}
    for _, _, _, test, _ in runs:
        assert by_name.setdefault(test["name"], test) == test
    for s in scenes.SCENES:
        for renderer in scenes.RENDERERS:
            assert {look for n, r, look, _, _ in runs if n == s.key and r == renderer} >= set(LOOKS) | {BUILT_IN, "reference"}


def test_the_milestones_are_whole():
    """Each in every look it names on each renderer, with a check of its own in each, a fault for the dry run, and a key the
    runs' names can be taken apart by."""
    runs = run.Plan().runs()
    for m in milestones.MILESTONES:
        assert "-" not in m.key and m.key not in scenes.BY_KEY and m.looks and set(m.looks) <= set(LOOKS) | {BUILT_IN}
        assert {(r, look) for n, r, look, _, _ in runs if n == m.key} == {(r, look) for r in scenes.RENDERERS for look in m.looks}
        fault, told = milestones.FAULTS[m.key]
        assert fault and told in {n for c in m.checks for n in c.names}
        for look in m.looks:
            test = milestones.milestone_test(m, look, run.SETTINGS[look], run.WINDOW)
            taken = [s["picture"] for s in test["steps"] if "picture" in s]
            assert taken == [n for _, n in m.pictures] and len({w.split("=")[0] for w in test.get("settings", ())}) == len(test.get("settings", ())), m.key
            assert set(m.settings) <= set(test["settings"]), m.key
    assert [s["settings"] for s in milestones.BY_MILESTONE["menu"].steps] == ["display", "accessibility"]
    select = milestones.milestone_test(milestones.BY_MILESTONE["select"], TRACED, run.SETTINGS[TRACED], run.WINDOW)
    assert select["save"] == {"spin": True} and select["stage"] == {"name": "FileSelect", "scenario": 1, "ready": "loaded"}
    asked = {w.split("=")[0] for m in milestones.MILESTONES for w in m.settings}
    assert {"GALAXY_HDR", "GALAXY_HDR_BLACK"} <= asked
    assert {w for m in milestones.MILESTONES for w in m.diagnostics} >= {"hdr-highlights", "rt-items"}
    named = {n for m in milestones.MILESTONES for c in m.checks for n in c.names}
    assert named >= {n for n in run.calibration.LIMITS if n.startswith(("interface.", "display.", "effects."))}


@pytest.mark.parametrize("key", milestones.BY_MILESTONE)
def test_a_milestones_missing_picture_never_skips_a_check(key):
    m = milestones.BY_MILESTONE[key]
    for look in m.looks:
        found = scenes.judge_scene(m, look, shots_of(""))
        assert {f.check for f in found} == {n for c in m.checks if look in c.looks for n in c.names} and not any(f.ok for f in found), look


def test_the_menus_measures_are_the_menus_own():
    """judge_milestones.py looks for the rows where the menu puts them: the numbers of NebulaSettingsLayout.hpp."""
    source = (run.TREE / "native/petari/include/Game/Screen/NebulaSettingsLayout.hpp").read_text(encoding="utf-8")
    own = {name: float(value) for name, value in re.findall(r"const f32 (c\w+) = ([\d.]+)f;", source)}
    judge = judge_milestones
    assert f"the screen is {judge.SCREEN:.0f} high" in source and (judge.MARGIN, judge.PAD_X) == (own["cMargin"], own["cPadX"])
    assert judge.LIST_TOP == own["cMargin"] + own["cPadY"] + own["cTabHeight"] + own["cTabFoot"]
    assert judge.SCREEN - judge.LIST_FOOT == own["cMargin"] + own["cPadY"] + own["cFooterHeight"] + 2 * own["cStatusGap"] + own["cStatusHeight"]
    assert int((judge.LIST_FOOT - judge.LIST_TOP) / own["cRowLeast"] + 0.001) == judge.ROWS_LEAST
    menu = (run.TREE / "native/petari/src/Game/Screen/NebulaSettingsMenu.cpp").read_text(encoding="utf-8")
    assert f"cMaxWidth = {judge.PANEL_MOST:.1f}f;" in menu


def test_each_look_is_its_own():
    """No two looks with the same settings, rays only where they belong, and the reference drawn at full size."""
    sets = [tuple(sorted(s)) for s in run.SETTINGS.values()]
    assert len(set(sets)) == len(sets)
    for look in (ORIGINAL, ENHANCED):
        assert "GALAXY_RAY_TRACING=0" in run.SETTINGS[look]
    for look in (TRACED, BUILT_IN, "reference"):
        assert "GALAXY_RAY_TRACING=1" in run.SETTINGS[look]
    assert "GALAXY_UPSCALER=bilinear" in run.SETTINGS["reference"]
    for words in run.SETTINGS.values():
        assert len({w.split("=")[0] for w in words}) == len(words)


def test_the_reference_has_its_paths():
    """16 paths a pixel a frame over the frames the view is held: 4,096 before the picture is taken."""
    test = scenes.reference_test(scenes.SCENES[0], run.SETTINGS["reference"], run.WINDOW)
    steps = test["steps"]
    taken = next(s["at"] for s in steps if "picture" in s)
    held = max(s["at"] for s in steps if s["at"] < taken and "picture" not in s)
    assert (taken - held) * 16 >= 4096 and "rt-paths" in json.dumps(test)


def test_a_plan_of_a_part_says_so():
    part = run.Plan(("castle", "shore"), (TRACED,), ("vulkan",))
    assert part.partial[:2] == ["scenes: only shore, castle", "milestones: none"] and len(part.partial) == 4 and part.milestones == ()
    own = run.Plan(("menu", "hole"), (ORIGINAL,), ("d3d12",))
    assert own.scenes == () and [m.key for m in own.milestones] == ["menu", "hole"] and [n for n, *_ in own.runs() if n in ("menu", "hole")] == ["menu"]
    assert {r for _, r, _, _, _ in part.runs()} == {"vulkan"}
    assert ORIGINAL in {look for _, _, look, _, _ in part.runs()}       # its held picture is a reference of the traced look
    for wrong in ((("nowhere",), None, None), (None, ("shiny",), None), (None, None, ("metal",))):
        with pytest.raises(run.CannotRun):
            run.Plan(*wrong)


# ---- speed and the report -------------------------------------------------------------------------------------------

@pytest.mark.parametrize("config", vr.CONFIGS, ids=lambda c: c.key)
def test_a_benchmark_is_held_to_its_limits(config):
    def rows(change) -> list:
        result = run.made_bench(config)
        change({s["stage"]: s for s in result["runs"][0]["scenes"]}, result)
        return vr.judge_benchmark("d3d12", config, result)

    def slow(stage, ms):
        return lambda by, result: by[stage]["frame_ms"].update(average=ms)
    assert all(r.ok for r in rows(lambda by, result: None))
    assert all(r.ok for r in rows(slow("HeavenlyBeachGalaxy", config.water_ms * 0.999)))
    assert not all(r.ok for r in rows(slow("HeavenlyBeachGalaxy", config.water_ms * 1.001)))
    assert all(r.ok for r in rows(slow("BattleShipGalaxy", config.dry_ms * 0.999)))
    assert not all(r.ok for r in rows(slow("BattleShipGalaxy", config.dry_ms * 1.001)))
    for spoil in (lambda by, result: result.update(status="stopped"), lambda by, result: result.update(runs=[]), lambda by, result: result["runs"][0].update(scenes=[]),
                  lambda by, result: by["AstroGalaxy"]["frame_ms"].update(average=0.0), lambda by, result: by["AstroGalaxy"]["frame_ms"].pop("average"),
                  lambda by, result: by["AstroGalaxy"].update(settings_held=False), lambda by, result: by["AstroGalaxy"].update(output=[3840, 2159]),
                  lambda by, result: by["AstroGalaxy"].pop("measures"), lambda by, result: by["AstroGalaxy"]["measures"].update(whole=False),
                  lambda by, result: by["AstroGalaxy"]["measures"]["frame_breakdown"].update(explained=False),
                  lambda by, result: result["runs"][0].update(scenes=[by["AstroGalaxy"]]), lambda by, result: result["runs"][0].update(scenes=[by["HeavenlyBeachGalaxy"]])):
        assert not all(r.ok for r in rows(spoil))


@pytest.mark.parametrize("config", vr.CONFIGS, ids=lambda c: c.key)
def test_the_cards_time_and_memory_add_up(config):
    """Each planted fault of the frame's parts, the two queues and the shared heap is told by the one row that holds them."""
    traced = "GALAXY_RAY_TRACING=1" in config.settings
    for fault in run.CARD_FAULTS + (run.RAYS_FAULTS if traced else ()):
        bad = [r.what for r in vr.judge_benchmark("d3d12", config, run.made_bench(config, fault)) if not r.ok]
        assert len(bad) == 1 and bad[0].endswith("time and memory"), (fault, bad)
    scene = next(s for s in run.made_bench(config)["runs"][0]["scenes"] if s["stage"] == "HeavenlyBeachGalaxy")
    assert vr.judge_telemetry(config, scene) == []
    for nothing in (dict(scene, measures={}), dict(scene, measures=None), {"stage": "HeavenlyBeachGalaxy"}):
        assert vr.judge_telemetry(config, nothing)
    assert ("water" in vr.needed_buckets(config, "HeavenlyBeachGalaxy")) == traced and "water" not in vr.needed_buckets(config, "BattleShipGalaxy")


def test_the_frames_parts_are_the_games():
    """The 12 parts this report adds up are the ones the game tells, by its own names and in its own order (diag_report.cpp)."""
    source = (run.TREE / "runtime" / "src" / "diag_report.cpp").read_text(encoding="utf-8")
    table = source[source.index('{"gpu_buckets_ms"'):source.index('{"async_overlap"')]
    assert tuple(re.findall(r'\{"(\w+)", n\}', table)) == vr.BUCKETS + ("untimed", "frame", "async") and len(vr.BUCKETS) == 12


def test_the_speed_limits_are_the_contracts():
    """PHASE2-MASTER-ARCHITECTURE.md, Contract 5: a 4K frame on an RTX 5090, with water and without."""
    limits = {c.key: (c.water_ms, c.dry_ms) for c in vr.CONFIGS}
    assert limits == {"dlss-performance-rr": (4.1, 3.6), "dlss-performance-built-in": (4.6, 3.7), "dlss-quality-rr": (6.4, 5.4), "dlss-quality-built-in": (4.6, 3.7),
                      "original": (1000 / 1800, 1000 / 1800), "enhanced": (3.0, 3.0)}


def test_a_cold_compile_is_held_to_its_limits():
    def ok(**change) -> bool:
        result = run.made_cold()
        result["cold_compile"].update(change)
        return all(r.ok for r in vr.judge_cold("vulkan", result))
    assert ok() and ok(max_pipeline_ms=250.0) and ok(total_cold_compile_ms=2000.0)
    for change in ({"max_pipeline_ms": 250.5}, {"total_cold_compile_ms": 2000.5}, {"measured": False}, {"cached": 1}, {"left_out": 1}, {"max_pipeline_ms": None},
                   {"total_cold_compile_ms": float("nan")}, {"pass": False}):
        assert not ok(**change), change
        assert not ok(**(change | {"pass": True, "measured": change.get("measured", True)})) or change == {"pass": False}, change
    assert not all(r.ok for r in vr.judge_cold("vulkan", {}))
    for change in ({"measured": False}, {"cached": 1}, {"left_out": 1}):     # a start that was not cold says nothing of either figure
        result = run.made_cold()
        result["cold_compile"].update(change)
        assert not any(r.ok for r in vr.judge_cold("vulkan", result)), change


def filled(**more) -> vr.Summary:
    measures = {"psnr": math.inf, "ssim": 1.0, "flip": 0.0, "light_error": 0.0}
    return vr.Summary(head={"Commit": "abc"}, rows=[vr.Row("game data", True, "a | b")], reports=[("shore", "d3d12", TRACED, GOOD)], measures=[("shore", "d3d12", TRACED, measures)],
                      between=[("shore", TRACED, measures)], sheets=["sheets/a.png"], benchmarks={("d3d12", "original"): run.made_bench(vr.CONFIGS[4])}, **more)


def test_the_report_tells_every_failure(tmp_path):
    assert filled().ok and filled().verdict == "PASS" and "**PASS**" in vr.markdown(filled())
    assert filled(partial=["looks: only traced"]).verdict == "PASS, of the parts asked for"
    assert not vr.Summary().ok and not vr.Summary(partial=["all"]).ok
    for spoil, word in ((lambda s: s.missing.append("a picture of the shore"), "a picture of the shore"), (lambda s: s.rows.append(vr.Row("cold compile", False)), "cold compile"),
                        (lambda s: s.reports.append(("bee", "vulkan", TRACED, BAD)), "geometry.facets"), (lambda s: s.reports.append(("bee", "vulkan", TRACED, Report("none"))), "nothing was judged")):
        spoilt = filled()
        spoil(spoilt)
        failed = vr.markdown(spoilt).split("## What failed (1)")
        assert not spoilt.ok and spoilt.verdict == "FAIL" and len(failed) == 2 and word in failed[1].split("\n## ")[0]
        _, data = vr.write(spoilt, tmp_path)
        assert json.loads(data.read_text(encoding="utf-8"))["ok"] is False


def test_a_missing_picture_is_told_in_a_few_words(tmp_path):
    findings = scenes.judge_scene(scenes.BY_KEY["castle"], TRACED, scenes.Shots(lambda n: tmp_path / f"{n}.png"))
    gone = next(f for f in findings if f.check == "geometry.facets")
    assert gone.line() == "FAIL geometry.facets: no number; not judged: no picture held.png"
    _, data = vr.write(vr.Summary(reports=[("castle", "d3d12", TRACED, Report("x", findings))]), tmp_path)
    told_ = json.loads(data.read_text(encoding="utf-8"), parse_constant=lambda c: pytest.fail(c))
    assert not told_["ok"] and {f["limit"] for f in told_["scenes"][0]["findings"] if f["check"] == "geometry.facets"} == {None}


def test_the_report_is_json_and_tables(tmp_path):
    text, data = vr.write(filled(), tmp_path)
    told_ = json.loads(data.read_text(encoding="utf-8"), parse_constant=lambda c: pytest.fail(c))
    assert text.name == "overhaul-gpu-verify-report.md" and data.name == "overhaul-gpu-verify-report.json"
    assert told_["reference"][0]["psnr"] is None and told_["benchmarks"][0]["config"] == "original" and told_["contact_sheets"] == ["sheets/a.png"]
    for block in text.read_text(encoding="utf-8").split("\n\n"):
        rows = [line.replace("\\|", "") for line in block.splitlines() if line.startswith("|")]
        assert len({r.count("|") for r in rows}) <= 1, block


# ---- the run --------------------------------------------------------------------------------------------------------

STAND_IN = '''
import json, os, pathlib, shutil, sys
kind, book, *rest = sys.argv[1:]
book = pathlib.Path(book)
plan = json.loads((book / "plan.json").read_text())
with open(book / "calls.txt", "a") as f:
    f.write(json.dumps([kind, *rest, (book / "gate.lock").exists(), os.environ.get("LOCALAPPDATA", ""), [k for k in os.environ if k.startswith("GALAXY_")]]) + "\\n")
if kind == "cook":
    folder = pathlib.Path(rest[1]); folder.mkdir(parents=True)
    if plan.get("cook") == "makes nothing": sys.exit(0)
    (folder / "game.pak").write_bytes(b"NBSTORE".ljust(8, b"\\0") + int(plan["store"]).to_bytes(4, "little") + bytes(36) + b"RMGE01" + bytes(10) + bytes(64))
    (folder / "benchmark.tsv").write_text("as cooked")
    if plan.get("cook") == "fails late": sys.exit(5)
elif kind == "bench":
    result, work, pak = map(pathlib.Path, rest[:3])
    if plan.get("bench") == "crash":
        sys.exit(9)
    assert (work / "appdata/Nebula/vendor/library.dll").is_file() and any((work / "settings").iterdir())
    assert ((pak.parent / "benchmark.tsv").read_text() != "as cooked") == bool(rest[3])
    result.write_text((book / ("cold.json" if rest[3] else work.name.rsplit("-", 1)[0] + ".json")).read_text())
else:
    test, renderer, work = pathlib.Path(rest[0]), rest[1], pathlib.Path(rest[2])
    name = json.loads((test / "test.json").read_text())["name"]
    _, _, scene, look = name.split("-", 3)
    source = book / "shots" / renderer / scene / look
    played = work / "runs" / test.name / name / renderer
    tries = book / (name + renderer + ".tries")
    count = int(tries.read_text()) if tries.exists() else 0
    tries.write_text(str(count + 1))
    said = plan.get("test", {}).get(name, "")
    if said == "unfit": sys.exit(3)
    if said == "again itself":
        thrown = played.with_name(renderer + "-first") / "pictures"; thrown.mkdir(parents=True)
        for p in source.glob("*.png"): (thrown / p.name).write_bytes(b"of the play thrown away")
    (played / "pictures").mkdir(parents=True)
    for p in source.glob("*.png"):
        if not (said == "lacks one" and p.name == "held.png"): shutil.copy2(p, played / "pictures" / p.name)
    shutil.copy2(source / "run.log", played / "run.log")
    if said == "fails" or (said == "fails once" and count == 0): sys.exit(1)       # with all its pictures: they must not be taken
'''


class Rehearsal:
    """A live run in which every program is the stand-in."""

    def __init__(self, folder: pathlib.Path, monkeypatch):
        self.folder, self.out, self.bin = folder, folder / "out", folder / "bin"
        self.bin.mkdir()
        for name in run.IN_BIN:
            (self.bin / name).write_bytes(name.encode())
        monkeypatch.setattr(run, "BINS", ())
        monkeypatch.setattr(run, "PAK", folder / "none.pak")
        monkeypatch.setattr(run, "IN_PAK", ())              # the stand-in's data is a header and no more (test_game_data_is_looked_through)
        (folder / "vendor").mkdir()
        (folder / "vendor" / "library.dll").write_bytes(b"x")
        (folder / "image.iso").write_bytes(b"x")
        (folder / "stand_in.py").write_text(STAND_IN, encoding="utf-8")
        data = run.load_module(run.TREE / "tools" / "gate" / "gamedata.py", "gamedata")
        assert data.MAGIC == b"NBSTORE"
        self.plan = {"store": int(data.tree_store_version(run.TREE))}
        for config in vr.CONFIGS:
            (folder / f"{config.key}.json").write_text(json.dumps(run.made_bench(config)), encoding="utf-8")
        (folder / "cold.json").write_text(json.dumps(run.made_cold()), encoding="utf-8")
        run.made_shots(folder / "shots", run.Plan(("castle",)))
        base = [sys.executable, "-I", str(folder / "stand_in.py")]
        monkeypatch.setattr(run, "cook_command", lambda importer, image, to: base + ["cook", str(folder), str(image), str(to)])
        monkeypatch.setattr(run, "benchmark_command", lambda exe, pak, result, work, d: base + ["bench", str(folder), str(result), str(work), str(pak), d, pathlib.Path(exe).name])
        monkeypatch.setattr(run, "test_command", lambda test, b, renderer, work, pak, warm: base + ["test", str(folder), str(test), renderer, str(work), str(warm)])
        monkeypatch.setattr(run, "GATE_LOCK", folder / "gate.lock")
        monkeypatch.setattr(run, "PREFLIGHT", ())
        monkeypatch.setattr(run, "cold_known", lambda: True)
        monkeypatch.setenv("GALAXY_RAY_TRACING", "9")       # what a shell left behind must not reach the game

    def go(self, *more) -> int:
        (self.folder / "plan.json").write_text(json.dumps(self.plan), encoding="utf-8")
        (self.folder / "calls.txt").write_text("", encoding="utf-8")
        for old in self.folder.glob("*.tries"):
            old.unlink()
        return run.main(["--bin", str(self.bin), "--out", str(self.out), "--disc-image", str(self.folder / "image.iso"), "--vendor", str(self.folder / "vendor"), "--jobs", "4",
                         "--wait", "0", "--scenes", "castle", *more])

    def calls(self, kind: str) -> list:
        rows = [json.loads(line) for line in (self.folder / "calls.txt").read_text(encoding="utf-8").splitlines()]
        return [r for r in rows if r[0] == kind]

    def report(self) -> dict:
        return json.loads((self.out / "overhaul-gpu-verify-report.json").read_text(encoding="utf-8"))

    def row(self, what: str) -> dict:
        return next(r for r in self.report()["rows"] if r["what"].startswith(what))


@pytest.fixture
def rehearsal(tmp_path, monkeypatch):
    return Rehearsal(tmp_path, monkeypatch)


def test_a_live_run_from_end_to_end(rehearsal):
    """Cook, two cold compiles, twelve benchmarks, every run of one scene, judges, sheets, report; then again from where it
    stands, and once more after the game changed."""
    r = rehearsal
    runs = run.Plan(("castle",)).runs()
    r.go()
    assert len(r.calls("cook")) == 1 and len(r.calls("bench")) == 2 + 2 * len(vr.CONFIGS) and len(r.calls("test")) == len(runs)
    assert all(c[-3] for k in ("cook", "bench", "test") for c in r.calls(k)), "a program ran without the gate lock"
    assert not (r.folder / "gate.lock").exists()
    assert all(c[-1] == [] for k in ("cook", "bench", "test") for c in r.calls(k))
    assert all(pathlib.Path(c[-2]).is_relative_to(r.out) for c in r.calls("bench")), "a benchmark wrote in the player's own folder"
    assert {c[5] for c in r.calls("bench")} == {"Nebula.exe", "NebulaVk.exe"}
    assert (r.out / "data" / "benchmark.tsv").read_text() == "as cooked"
    found = r.report()
    assert found["missing"] == [] and all(row["ok"] for row in found["rows"]), [row for row in found["rows"] if not row["ok"]]
    assert len(found["benchmarks"]) == 12 and len(found["contact_sheets"]) == 2 * (1 + len(scenes.BY_KEY["castle"].issues))
    assert all((r.out / s).is_file() for s in found["contact_sheets"])
    assert {(s["renderer"], s["look"]) for s in found["scenes"] if s["scene"] == "castle"} == {(a, b) for a in scenes.RENDERERS for b in LOOKS + (BUILT_IN,)}
    assert len(found["reference"]) == 8 and len(found["between_renderers"]) == 4
    assert found["verdict"] in ("FAIL", "PASS, of the parts asked for") and found["left_out"]

    r.go()
    assert not r.calls("cook") and not r.calls("bench") and not r.calls("test"), "what stands was made again"
    assert len(r.report()["scenes"]) == len(found["scenes"])

    (r.bin / "Nebula.exe").write_bytes(b"another game")
    r.go("--renderers", "d3d12")
    assert not r.calls("cook") and len(r.calls("test")) == len(run.Plan(("castle",), None, ("d3d12",)).runs()), "pictures of another game were kept"


def test_a_live_run_of_a_faulty_game(rehearsal):
    """A test that fails once is tried again and told; one that fails twice, or lacks a picture, is missing from the report; a
    slow game and a cold compile over its limit fail; nothing stops the rest."""
    r = rehearsal
    r.plan["test"] = {"v2-12-castle-original": "fails once", "v2-12-castle-enhanced": "fails", "v2-12-castle-traced": "lacks one", "v2-12-castle-built-in": "again itself"}
    (r.folder / "cold.json").write_text(json.dumps(run.made_cold("pipeline")), encoding="utf-8")
    (r.folder / "enhanced.json").write_text(json.dumps(run.made_bench(vr.CONFIGS[5], "slow")), encoding="utf-8")
    assert r.go("--renderers", "d3d12") == 1
    found = r.report()
    assert found["verdict"] == "FAIL" and not (r.folder / "gate.lock").exists()
    missing = " ".join(found["missing"])
    assert "v2-12-castle-enhanced" in missing and "v2-12-castle-traced" in missing and "v2-12-castle-original" not in missing and "v2-12-castle-built-in on" not in missing
    second = r.row("runs that needed a second try")
    assert second["value"] == "2" and "v2-12-castle-original" in second["note"] and "v2-12-castle-built-in" in second["note"]
    assert not r.row("cold compile")["ok"] and not r.row("Ray tracing off, Enhanced")["ok"]
    assert imaging.load(r.out / "shots/d3d12/castle/built-in/held.png").shape == (216, 384, 3), "a picture of the play thrown away was taken"
    by_look = {s["look"]: s for s in found["scenes"]}
    assert not by_look[ENHANCED]["ok"] and not by_look[TRACED]["ok"]


def test_an_old_picture_never_stands_in(rehearsal):
    r = rehearsal
    r.go("--renderers", "d3d12", "--looks", "traced")
    held = r.out / "shots/d3d12/castle/traced/held.png"
    assert held.is_file()
    (r.bin / "Nebula.exe").write_bytes(b"another game")
    r.plan["test"] = {"v2-12-castle-traced": "fails"}
    assert r.go("--renderers", "d3d12", "--looks", "traced") == 1
    assert not held.exists() and any("v2-12-castle-traced" in m for m in r.report()["missing"])


def test_a_run_that_cannot_be_made_frees_the_lock(rehearsal, capsys):
    r = rehearsal
    r.plan["test"] = {"v2-12-castle-original": "unfit"}
    assert r.go() == 2 and not (r.folder / "gate.lock").exists() and "not fit" in capsys.readouterr().err
    (r.folder / "gate.lock").write_text("someone pid 4 now\n", encoding="utf-8")
    assert r.go() == 2 and not r.calls("test") and not r.calls("cook")
    assert (r.folder / "gate.lock").read_text(encoding="utf-8") == "someone pid 4 now\n", "another's lock was touched"


def test_a_benchmark_that_dies_is_told(rehearsal):
    r = rehearsal
    r.plan["bench"] = "crash"
    assert r.go("--renderers", "vulkan", "--looks", "original") == 1
    assert all(not r.row(c.title)["ok"] and "ended with 9" in r.row(c.title)["note"] for c in vr.CONFIGS) and not r.row("cold compile")["ok"]


@pytest.mark.parametrize("how, said", [("fails late", "ended with 5 and left a game.pak"), ("makes nothing", "ended with 0 and made no game.pak")])
def test_a_cook_that_fails_is_never_used(rehearsal, capsys, how, said):
    r = rehearsal
    r.plan["cook"] = how
    assert r.go("--renderers", "d3d12", "--looks", "original") == 2 and said in capsys.readouterr().err
    assert not r.calls("bench") and not r.calls("test") and not (r.out / "data").exists() and not (r.folder / "gate.lock").exists()


def test_game_data_of_another_tree_is_told(rehearsal):
    r = rehearsal
    r.plan["store"] += 1
    assert r.go("--renderers", "d3d12", "--looks", "original") == 1 and not r.row("game data")["ok"]


def test_a_live_run_needs_what_it_needs(rehearsal, monkeypatch, capsys):
    r = rehearsal
    assert run.main(["--out", str(r.out)]) == 2 and run.main(["--bin", str(r.bin)]) == 2
    monkeypatch.setattr(run, "cold_known", lambda: False)
    assert r.go() == 2 and not r.calls("cook") and "rt-cold-pipelines" in capsys.readouterr().err
    monkeypatch.setattr(run, "PREFLIGHT", (("planted", lambda args, plan: 1 / 0),))
    assert r.go() == 2 and not r.calls("cook") and "planted: ZeroDivisionError" in capsys.readouterr().err


def test_a_live_run_judges_the_milestones(rehearsal):
    """Each with its sheet and all its checks, and one with a fault in it fails by its name."""
    r = rehearsal
    asked = run.Plan(("menu", "bars"), None, ("d3d12",))
    for fault, told in (("", set()), ("milestone", {("menu", "interface.rows"), ("bars", "display.bars")})):
        run.made_shots(r.folder / "shots", asked, fault)
        (r.bin / "Nebula.exe").write_bytes(b"a game with " + (fault or "none").encode())
        code = r.go("--renderers", "d3d12", "--scenes", "menu,bars")
        found = r.report()
        assert code == (1 if fault else 0) and found["missing"] == [] and found["head"]["Milestones"] == 2
        assert {(s["scene"], s["look"]) for s in found["scenes"]} == {("white furnace", "all")} | {(m.key, look) for m in asked.milestones for look in m.looks}
        for m in asked.milestones:
            for s in (s for s in found["scenes"] if s["scene"] == m.key):
                assert [f["check"] for f in s["findings"]] == [n for c in m.checks if s["look"] in c.looks for n in c.names]
        assert {(s["scene"], f["check"]) for s in found["scenes"] for f in s["findings"] if not f["ok"]} == told
        assert len(found["contact_sheets"]) == 2 and all((r.out / s).is_file() for s in found["contact_sheets"])


def test_the_programs_come_from_several_folders(rehearsal, capsys):
    """The first folder that has a part gives it, in a folder of the run's own: a build that goes on changes nothing in it.
    What no folder has is named, and nothing is started."""
    r = rehearsal
    game, rest = r.folder / "game", r.folder / "rest"
    for name in run.IN_BIN:
        folder = game / "luma_types" if name == "luma_types.json" else game if name in ("Nebula.exe", "smg_game.dll") else rest / "cargo/release"
        folder.mkdir(parents=True, exist_ok=True)
        (folder / name).write_bytes(b"first " + name.encode())
    (rest / "Nebula.exe").write_bytes(b"second")
    (game / "D3D12").mkdir()
    (game / "D3D12" / "D3D12Core.dll").write_bytes(b"runtime")
    r.bin = f"{game};{rest}"
    r.go("--renderers", "d3d12", "--looks", "original")
    own = r.out / "bin"
    assert {p.relative_to(own).as_posix(): p.read_bytes() for p in own.rglob("*") if p.is_file()} == {n: b"first " + n.encode() for n in run.IN_BIN} | {"D3D12/D3D12Core.dll": b"runtime"}
    assert r.calls("test") and r.report()["head"]["Programs"] == f"{game}; {rest}"
    (game / "D3D12" / "D3D12Core.dll").write_bytes(b"another")
    assert (own / "D3D12" / "D3D12Core.dll").read_bytes() == b"runtime"
    r.go("--renderers", "d3d12", "--looks", "original")
    assert r.calls("test"), "pictures drawn by another Direct3D runtime were kept"
    (rest / "cargo/release/luma-test.dll").unlink()
    assert r.go("--renderers", "d3d12") == 2 and "luma-test.dll" in capsys.readouterr().err and not r.calls("test")


def test_game_data_made_before_is_taken(rehearsal, capsys):
    """--pak: nothing is imported, the data is the very file, and other data is taken anew. `cook` imports it all the same."""
    r = rehearsal
    header = lambda store: b"NBSTORE".ljust(8, b"\0") + store.to_bytes(4, "little") + bytes(36) + b"RMGE01" + bytes(10) + bytes(64)  # noqa: E731
    pak = r.folder / "made before" / "game.pak"
    pak.parent.mkdir()
    pak.write_bytes(header(r.plan["store"]))
    r.go("--renderers", "d3d12", "--looks", "original", "--pak", str(pak))
    assert not r.calls("cook") and r.calls("test") and os.path.samefile(r.out / "data/game.pak", pak)
    row = r.row("game data")
    assert row["ok"] and run.file_hash(pak) in row["note"] and str(pak) in row["value"]
    r.go("--renderers", "d3d12", "--looks", "original", "--pak", str(pak))
    assert not r.calls("cook") and not r.calls("test")
    other = r.folder / "other.pak"
    other.write_bytes(header(r.plan["store"] - 1) + b"x")
    assert r.go("--renderers", "d3d12", "--looks", "original", "--pak", str(other)) == 1
    assert os.path.samefile(r.out / "data/game.pak", other) and not r.row("game data")["ok"]
    r.go("--renderers", "d3d12", "--looks", "original", "--pak", "cook")
    assert len(r.calls("cook")) == 1 and not os.path.samefile(r.out / "data/game.pak", other) and other.read_bytes() == header(r.plan["store"] - 1) + b"x"


def test_game_data_is_looked_through(monkeypatch, tmp_path):
    """Data that lost a part while it was cooked is refused before anything starts, and the part is named; so is data of
    another version, another disc, and a file that is not there."""
    pak = tmp_path / "game.pak"
    pak.write_bytes(b"NPBR" + b"NPRO" + b"NBPI" + b"NFLD" + b"none" + bytes(100))
    at = {b"NPBR": 0, b"NPRO": 4, b"NBPI": 8, b"NFLD": 12, b"": 16}
    names = {}
    for begins, ends, magic, count, _ in run.IN_PAK:
        for i in range(count):
            names[begins if count == 1 else f"{begins}Stage{i}{ends}"] = (at[magic], 40)
    whole = run.load_module
    wanted = int(whole(run.TREE / "tools/gate/gamedata.py", "gamedata").tree_store_version(run.TREE))
    said = {"header": (wanted, "RMGE01"), "files": names}

    def stands(path, name):
        module = whole(path, name)
        if name == "pakfiles":
            module.files = lambda f: said["files"]
        elif name == "gamedata":
            module.read_header = lambda p: said["header"]
        return module
    monkeypatch.setattr(run, "load_module", stands)
    args = run.arguments(["--dry-run", "--pak", str(pak)])
    assert "48 stages' fluids" in run.check_data(args, None) and "skies" not in run.check_data(args, None)
    faults = [(dict(files={k: v for k, v in names.items() if not k.startswith(begins) or not k.endswith(ends)}), name) for begins, ends, _, _, name in run.IN_PAK]
    faults += [(dict(files={k: v for k, v in names.items() if k != "NebulaData/Fluid/Stage7/Fluid.nfld"}), "stages' fluids: 47 of 48"),
               (dict(files=dict(names, **{"NebulaData/Sky/Stage7": (16, 40)})), "no skies' texels, retired, where it holds 1"),
               (dict(files=dict(names, **{f"NebulaData/Probes/Stage{i}": (4, 40) for i in range(46)})), "baked light, retired, where it holds 46"), (dict(files=dict(names, **{"NebulaData/Surfaces.npbr": (16, 40)})), "the surfaces: 0 of 1"),
               (dict(files=dict(names, **{"NebulaData/Surfaces.npbr": (0, 4)})), "the surfaces: 0 of 1"), (dict(header=(wanted - 1, "RMGE01")), f"store {wanted - 1}"), (dict(header=(wanted, "RMGP01")), "RMGP01")]
    good = dict(said)
    for change, word in faults:
        said.update(good, **change)
        with pytest.raises(run.CannotRun, match=word):
            run.check_data(args, None)
    with pytest.raises(run.CannotRun, match="no game data"):
        run.check_data(run.arguments(["--dry-run", "--pak", str(tmp_path / "none.pak")]), None)
    assert "afresh" in run.check_data(run.arguments(["--dry-run", "--pak", "cook"]), None)


def test_what_is_not_drawn_is_said(monkeypatch):
    """The sky's last pass counts as drawn when something calls for it, not when a renderer has it to give."""
    has = "SkyPostSeatD3D12* RendererD3D12::sky_post(std::string& why) {\n"
    texts = {"renderer_d3d12.cpp": has, "a_tests.cpp": "x->sky_post(why); native-draws(vis-only/classic-opaque)="}
    monkeypatch.setattr(run, "_texts", lambda *a, **k: [(pathlib.Path(n), t) for n, t in texts.items()])
    assert run.check_drawn(None, None).count("NOT ") == 2
    texts["frame.cpp"] = "if (auto* seat = renderer.sky_post(why)) {"
    assert run.check_drawn(None, None).count("NOT ") == 1 and "frame.cpp" in run.check_drawn(None, None)
    texts["items.cpp"] = "++classic_opaque_draws;"         # counted, and told to nobody
    assert run.check_drawn(None, None).count("NOT ") == 1
    texts["items.cpp"] = 'message << " native-draws(vis-only/classic-opaque)=" << seen'
    assert "NOT " not in run.check_drawn(None, None) and "items.cpp" in run.check_drawn(None, None)


def test_git_only_looks(monkeypatch):
    asked = []
    monkeypatch.setattr(subprocess, "run", lambda words, **more: asked.append(words))
    for words in (("push",), ("fetch",), ("pull",), ("commit", "-a"), ("checkout", "main"), ("reset",), ("update-ref", "x"), ("branch", "x"), ("apply", "x.patch")):
        with pytest.raises(run.CannotRun):
            run.git(*words)
    assert asked == []


def test_no_branch_is_named():
    """Nothing in this folder's programs names a remote branch to act on."""
    for name in ("run_overhaul_gpu_verify.py", "verify_report.py", "scenes.py", "calibration.py", "contact_sheets.py"):
        text = (HERE / name).read_text(encoding="utf-8")
        assert "origin/" not in text and "git push" not in text, name


# ---- the dry run ----------------------------------------------------------------------------------------------------

def test_the_dry_run_fails_with_one_check(monkeypatch, capsys):
    monkeypatch.setattr(run, "PREFLIGHT", (("one", lambda args, plan: "held"), ("two", lambda args, plan: "held")))
    monkeypatch.setattr(run, "REHEARSAL", ())
    assert run.main(["--dry-run"]) == 0

    def refuses(args, plan):
        raise run.CannotRun("planted")
    monkeypatch.setattr(run, "PREFLIGHT", (("one", lambda args, plan: "held"), ("two", refuses)))
    assert run.main(["--dry-run"]) == 1 and "FAIL  two" in capsys.readouterr().out


def plant(monkeypatch, where, name, value):
    monkeypatch.setattr(where, name, value)


class _Usage:
    """shutil.disk_usage's answer with `free` bytes free."""

    def __init__(self, free):
        self.free = free


DRY_FAULTS = {
    "an argument the game has not": (run.check_programs, lambda m: plant(m, run, "benchmark_command", lambda *a: ["e", "--no-such-argument"]), "--no-such-argument"),
    "an argument the test runner has not": (run.check_programs, lambda m: plant(m, run, "test_command", lambda *a: ["--no-such-argument"]), "--no-such-argument"),
    "a setting of no tree": (run.check_settings, lambda m: plant(m, run, "SETTINGS", {TRACED: ("GALAXY_NO_SUCH=1",)}), "GALAXY_NO_SUCH"),
    "a value the game does not read": (run.check_settings, lambda m: plant(m, run, "SETTINGS", {TRACED: ("GALAXY_UPSCALER=dlls",)}), "dlls"),
    "a scene left out": (run.check_manifest, lambda m: plant(m, scenes, "SCENES", scenes.SCENES[:-1]), "1 to 16"),
    "a stage with a slip in it": (run.check_manifest, lambda m: plant(m, scenes, "SEQUENCES", (spelt("EggStarGalaxie"),)), "EggStarGalaxie"),
    "a class the game has not": (run.check_manifest, lambda m: plant(m, run, "game_classes", lambda b: {"Mario"}), "class"),
    "a milestone left out": (run.check_manifest, lambda m: plant(m, milestones, "MILESTONES", milestones.MILESTONES[1:]), "milestones"),
    "a milestone's stage with a slip in it": (run.check_manifest, lambda m: plant(m, milestones, "MILESTONES", (copy.copy(milestones.MILESTONES[0]),) + (spelt("EggStarGalaxie", milestones.MILESTONES[1]),)
                                                                                 + milestones.MILESTONES[2:]), "EggStarGalaxie"),
    "a view the game has not": (run.check_diagnostics, lambda m: plant(m, milestones, "MILESTONES", (dataclasses.replace(milestones.MILESTONES[1], diagnostics=("hdr-hilites",)),)), "hdr-hilites"),
    "programs in no folder": (run.check_machine, lambda m: plant(m, run, "BINS", (HERE,)), "none of the programs' folders"),
    "a check no scene makes": (run.check_bindings, lambda m: plant(m, run.calibration, "LIMITS", dict(run.calibration.LIMITS, **{"water.new": 1.0})), "water.new"),
    "a furnace that gives light": (run.check_furnace, lambda m: plant(m, run.lighting, "white_furnace", lambda a: [Finding("lighting.furnace_most", 1.2, 1.02, "")]), "FAIL"),
    "a machine without the disc": (run.check_machine, lambda m: None, "no disc image"),
    "a drive without room": (run.check_machine, lambda m: plant(m, run.shutil, "disk_usage", lambda place: _Usage(10e9)), "a whole run needs 80"),
    "a git that pushes": (run.check_hands_off, lambda m: plant(m, run, "GIT_READS", ("rev-parse", "push", "apply")), "push"),
    "speed limits that hold nothing": (run.check_speed, lambda m: plant(m, vr, "judge_benchmark", lambda *a: [vr.Row("x", True)]), "passes"),
    "a cold compile nobody judges": (run.check_speed, lambda m: plant(m, vr, "judge_cold", lambda *a: [vr.Row("x", True)]), "passes"),
}


def spelt(stage: str, one=scenes.SEQUENCES[0]):
    other = copy.copy(one)
    object.__setattr__(other, "stage", stage)
    return other


@pytest.mark.parametrize("fault", DRY_FAULTS)
def test_the_dry_run_tells_a_fault(fault, monkeypatch):
    check, spoil, word = DRY_FAULTS[fault]
    monkeypatch.setattr(run, "BINS", ())        # this machine's own builds may be whole or not
    monkeypatch.setattr(run.calibration, "ISSUES", HERE)     # and the owner's pictures may be elsewhere
    monkeypatch.setattr(run.shutil, "disk_usage", lambda place: _Usage(200e9))   # and its drives fuller or emptier
    args = run.arguments(["--dry-run"] + (["--disc-image", "Z:/nowhere.iso"] if "disc" in fault else []))
    if "disc" not in fault:
        assert check(args, None)
    spoil(monkeypatch)
    with pytest.raises((run.CannotRun, SystemExit, Exception)) as told_:
        check(args, None)
    assert word in str(told_.value)


def test_a_lock_that_is_not_freed_is_told(monkeypatch):
    sys.path.insert(0, str(run.TREE / "tools" / "gate"))
    import gate
    args = run.arguments(["--dry-run"])
    assert run.check_lock(args, None)
    monkeypatch.setattr(gate, "free_gate_lock", lambda path, holder, board, who, summary="": None)
    with pytest.raises(run.CannotRun):
        run.check_lock(args, None)


def test_the_patch_must_apply(monkeypatch, tmp_path):
    """While the game lacks rt-cold-pipelines the dry run wants the patch that brings it, and a patch that applies."""
    (tmp_path / "bad.patch").write_text('--- a/none.h\n+++ b/none.h\n@@ -1 +1 @@\n-x\n+"rt-cold-pipelines"\n', encoding="utf-8")
    (tmp_path / "empty").mkdir()
    monkeypatch.setattr(run, "cold_known", lambda: False)
    for folder in ("empty", "."):
        with pytest.raises(run.CannotRun):
            run.check_diagnostics(run.arguments(["--dry-run", "--patches", str(tmp_path / folder)]), None)


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
