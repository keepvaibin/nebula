# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The judges against the owner's pictures of defects, the audits' evidence and planted faults (calibration.py).

    python -m pytest tools/verify/v2_judges/test_judges.py

The game's pictures are read from outside the repository; without them their rows are skipped, and with
NEBULA_V2_PICTURES=required (the dry run of run_overhaul_gpu_verify.py sets it) a missing one is a failure.
mutation_check.py proves the other way round: each judge loosened or turned about makes this file fail."""
from __future__ import annotations

import math
import zlib
import os
import pathlib
import re
import sys

import numpy as np
import pytest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))

import calibration  # noqa: E402
import imaging  # noqa: E402
import judge_geometry as geometry  # noqa: E402
import judge_lighting_pbr as lighting  # noqa: E402
import judge_milestones as added  # noqa: E402
import judge_motion_temporal as motion  # noqa: E402
import judge_water as water  # noqa: E402
import synthetic as made  # noqa: E402
from calibration import CASES, CLEAR, FAIL_MARGIN, LIMITS, PASS_MARGIN  # noqa: E402
from verdict import WHOLE, Finding, Region, Report  # noqa: E402

REQUIRED = os.environ.get("NEBULA_V2_PICTURES") == "required"


# "k/n": only the k'th of n shares of the cases is judged here (groups.py runs the shares side by side); "": all of them.
SHARE = os.environ.get("NEBULA_JUDGE_SHARE", "")


def mine(name: str) -> bool:
    if not SHARE:
        return True
    k, n = map(int, SHARE.split("/"))
    return zlib.crc32(name.encode()) % n == k


@pytest.fixture(scope="session")
def results(request):
    names = [item.callspec.params["name"] for item in request.session.items if "name" in getattr(getattr(item, "callspec", None), "params", {})]
    whole = any(item.name in ("test_judging_twice_gives_one_answer", "test_the_limit_shown_is_the_limit_judged") for item in request.session.items)
    return calibration.judge_all(sorted(filter(mine, CASES)) if whole or not names else sorted(set(names)))


def need(results, name):
    found, missing = results[name]
    if missing:
        if REQUIRED:
            pytest.fail(f"picture missing: {missing}")
        pytest.skip(f"picture missing: {missing}")
    return found


# ---- the table ------------------------------------------------------------------------------------------------------

@pytest.mark.parametrize("name", [n for n, c in CASES.items() if c.fails and mine(n)])
def test_a_fault_is_caught(results, name):
    """Each defect fails its own check, clearly, and the finding says where."""
    by_check = {f.check: f for f in need(results, name)}
    for check in CASES[name].fails:
        f = by_check[check]
        assert not f.ok, f.line()
        assert math.isfinite(f.value), f.line()
        assert f.margin <= 1.0 / FAIL_MARGIN, f"too near the limit to be relied on: {f.line()}"
        if CASES[name].source == "issues" and check != "motion.sharpness":     # a blur is everywhere
            assert f.box is not None and f.box[2] > f.box[0] >= -60 and f.box[3] > f.box[1] >= -60, f.line()
        assert f.line().startswith("FAIL " + check) and f.advice, f.line()


@pytest.mark.parametrize("name", [n for n, c in CASES.items() if not c.fails and mine(n)])
def test_a_clean_picture_passes(results, name):
    for f in need(results, name):
        assert f.ok, f.line()
        if f.check in CLEAR:
            clear = f.value <= CLEAR[f.check] if f.at_most else f.value >= CLEAR[f.check]
        else:
            clear = f.margin >= PASS_MARGIN or (f.limit == 0.0 and f.value == 0.0)
        assert clear, f"too near the limit to be relied on: {f.line()}"


def test_every_check_is_held_from_both_sides():
    """Each check has a case that must fail it and a case that must pass it, so neither a looser nor a tighter judge
    goes through. Both from made scenes, which are there on every machine."""
    for source in (("made",),):
        fails, passes = set(), set()
        for case in CASES.values():
            if case.source in source:
                fails |= set(case.fails)
        results = calibration.judge_all([c.name for c in CASES.values() if c.source in source and not c.fails])
        for found, _ in results.values():
            passes |= {f.check for f in found if f.ok}
        assert fails == set(LIMITS), sorted(set(LIMITS) - fails)
        assert passes == set(LIMITS), sorted(set(LIMITS) - passes)


def test_every_picture_of_the_owner_is_judged():
    clocks = {i for c in CASES.values() if c.fails for i in c.issues}
    assert len(clocks) == 21
    if not calibration.ISSUES.is_dir():
        if REQUIRED:
            pytest.fail(f"{calibration.ISSUES} is missing")
        pytest.skip("the owner's pictures are not on this machine")
    there = {re.search(r"(\d{6})\.png$", p.name).group(1) for p in calibration.ISSUES.glob("Screenshot*.png")}
    assert there == clocks


def test_limits_are_pinned():
    """A limit moved alone is refused: the pictures have to be measured and looked at again (calibration.LIMITS)."""
    names = {"geometry.facets": geometry.FACET_LIMIT, "geometry.fallback": geometry.FALLBACK_LIMIT, "geometry.speckle": geometry.SPECKLE_LIMIT,
             "geometry.card": geometry.CARD_LIMIT, "geometry.outline": geometry.OUTLINE_LIMIT, "water.squares": water.SQUARES_LIMIT,
             "water.seam": water.SEAM_LIMIT, "water.streaks": water.STREAK_LIMIT, "water.fall_still": (water.STILL_FALL_SHORT, water.STILL_FALL_LONG),
             "water.waves_far": water.WAVE_FLOOR, "water.waves_cover": water.WAVE_COVER, "water.containment": water.SPILL_LIMIT,
             "water.clarity": water.CLARITY_LEAST, "water.blocks": water.BLOCK_LIMIT, "lighting.sun_fixed": lighting.SUN_LIMIT,
             "lighting.sun_views": lighting.SUN_VIEW_LIMIT, "lighting.hot_spots": lighting.HOT_LIMIT, "lighting.baked_highlight": lighting.BAKED_LIMIT,
             "lighting.unlit": lighting.UNLIT_LIMIT, "lighting.foreign": lighting.FOREIGN_LIMIT, "lighting.overshoot": lighting.OVERSHOOT_LIMIT,
             "lighting.furnace_most": lighting.FURNACE_MOST, "lighting.furnace_least": lighting.FURNACE_LEAST, "lighting.fireflies": lighting.FIREFLY_LIMIT,
             "lighting.bloom_pulse": lighting.PULSE_LIMIT, "lighting.banding": lighting.BAND_LIMIT, "lighting.skin_warm": lighting.WARM_LEAST,
             "lighting.skin_saturation": (lighting.SKIN_LEAST, lighting.FAIR_LEAST), "lighting.cap_red": lighting.CAP_LIMIT, "motion.shimmer": motion.BOIL_LIMIT,
             "motion.twinkle": motion.LOCKSTEP_LIMIT, "motion.entry_stretch": motion.STRETCH_LIMIT, "motion.entry_back": motion.BACK_LIMIT,
             "motion.entry_jump": motion.JUMP_LIMIT, "motion.sharpness": motion.SHARP_LEAST, "motion.after_cut": motion.MIX_LIMIT,
             "motion.entry_lost": motion.LOST_LIMIT, "motion.entry_closes": motion.CLOSES_LEAST, "water.fall_flow": water.FLOW_LEAST, "motion.shot_id": 0.0, "motion.history_reset": 0.0}
    names |= {"interface.rows": added.ROWS_LEAST, "interface.row_pitch": added.PITCH_MOST, "interface.text_edge": added.EDGE_LEAST, "interface.pages_apart": added.APART_LEAST,
              "display.past_white": added.WHITE_SHARE, "display.interface_white": added.UI_WHITE_SHARE, "display.hdr": 0.0, "display.bars": 0.0,
              "effects.surfaces": added.RECORDS_LEAST, "effects.hole_place": added.HOLE_OFF, "effects.hole_bends": added.HOLE_BEND, "effects.hole_dark": added.HOLE_LIGHT,
              "effects.fur": added.ONE, "effects.spheres": 0.0, "effects.beams": added.ONE, "effects.film": added.FILM_HUES, "effects.classic_draws": 0.0}
    assert names == LIMITS


def test_the_limit_shown_is_the_limit_judged(results):
    for name in CASES:
        for f in results.get(name, ([], ""))[0]:
            limit = LIMITS[f.check]
            assert f.limit == limit or (isinstance(limit, tuple) and f.limit in limit), f.line()


def test_judging_twice_gives_one_answer(results):
    names = [n for n in [n for n, c in CASES.items() if c.source == "made"][::5] if mine(n)]
    again = calibration.judge_all(names, workers=1)
    for name in names:
        first, second = [(f.check, f.value, f.box) for f in results[name][0]], [(f.check, f.value, f.box) for f in again[name][0]]
        assert repr(first) == repr(second), name


# ---- where a finding is ---------------------------------------------------------------------------------------------

def _meets(box, left, top, right, bottom):
    return box is not None and box[0] < right and box[2] > left and box[1] < bottom and box[3] > top


def test_a_finding_names_the_planted_place():
    assert _meets(geometry.fallback(made.traced_source(True), WHOLE).box, 270, 150, 330, 210)
    assert _meets(geometry.card(made.butterfly(True), Region(hue=(270, 330), saturation=(0.35, 1), light=(0.1, 1))).box, 136, 76, 264, 204)
    assert _meets(geometry.speckle(made.leaf(True), WHOLE).box, 160, 0, 340, 360)
    assert _meets(lighting.hot_spots(made.metal_ball("lobe"), WHOLE).box, 150, 140, 230, 220)
    assert _meets(lighting.overshoot(made.metal_ball("lobe"), made.metal_ball()).box, 130, 120, 250, 240)
    spilt = water.containment(made.bowl(True), Region((0.35, 0.35, 0.65, 0.65)), Region((0.82, 0.1, 1, 0.9)))
    assert _meets(spilt.box, 395, 60, 470, 170) and spilt.box[3] <= 173
    ring = water.waves(made.wave_frames("ring"), WHOLE, (0.25, 0.5))[0]
    assert math.hypot(ring.box[0] + 8 - 160, ring.box[1] + 8 - 200) > 0.18 * 400


# ---- what the checks must not be fooled by --------------------------------------------------------------------------

def test_no_number_passes_nothing():
    assert not Finding("x", float("nan"), 1.0, "").ok
    assert not Finding("x", float("inf"), 1.0, "", at_most=False).ok
    assert not Finding("x", float("nan"), 1.0, "", at_most=False).ok
    assert Finding("x", 1.0, 1.0, "").ok and Finding("x", 1.0, 1.0, "", at_most=False).ok
    assert not Finding("x", 1.01, 1.0, "").ok and not Finding("x", 0.99, 1.0, "", at_most=False).ok


def test_nothing_judged_is_no_pass():
    assert not Report("empty").ok
    report = Report("one").add(Finding("a", 0.0, 1.0, ""), Finding("b", 2.0, 1.0, "", advice="two"))
    assert not report.ok and [f.check for f in report.failures] == ["b"] and "FAIL b" in report.text()
    assert Report("one").add(Finding("a", 0.0, 1.0, "")).ok


def test_an_empty_region_is_no_pass():
    """A region that names nothing in the picture (the camera stood elsewhere) must not read as clean."""
    nothing = Region(hue=(300, 301), saturation=(0.99, 1.0))
    grey = np.full((200, 300, 3), 0.4, np.float32)
    assert not geometry.facets(grey, nothing).ok
    assert not geometry.speckle(grey, nothing).ok
    assert not geometry.card(grey, nothing).ok
    assert not geometry.outline(grey, (0.5, 0.5), (0, 90), (0.1, 0.4)).ok
    assert not geometry.fallback(grey, nothing).ok
    assert not water.squares(grey, nothing).ok
    assert not water.seam(grey, nothing).ok
    assert not water.blocks(grey, nothing).ok
    assert not water.clarity(grey, grey, nothing).ok
    assert not water.containment(grey, nothing, WHOLE).ok
    assert not any(f.ok for f in water.waves([grey] * 4, nothing, (0.5, 0.5)))
    assert not lighting.hot_spots(grey, nothing).ok
    assert not lighting.baked_highlight(grey, nothing).ok
    assert not lighting.unlit(grey, nothing, WHOLE).ok
    assert not any(f.ok for f in lighting.skin(grey, nothing)) and not lighting.red_cap(grey, nothing).ok
    black = np.full((200, 300, 3), (0.035, 0.02, 0.005), np.float32)        # no light, and so no hue, whatever is left of one
    assert not any(f.ok for f in lighting.skin(black, WHOLE)) and not lighting.red_cap(black, WHOLE).ok
    assert not lighting.foreign(grey, nothing).ok
    assert not lighting.overshoot(grey, grey, nothing).ok
    assert not lighting.fireflies([grey] * 3, nothing).ok
    assert not lighting.bloom_pulse([grey] * 3, nothing).ok
    assert not lighting.banding(grey, nothing).ok
    assert not motion.shimmer([grey] * 3, nothing).ok
    assert not motion.sharpness(grey, nothing).ok
    assert not lighting.sun_fixed(np.zeros((0, 3))).ok
    assert not lighting.sun_fixed(np.array([[0.0, 1.0, 0.0]])).ok
    assert not lighting.sun_fixed(np.array([[0.0, 0.5, 0.0]]), steps=3).ok
    assert not lighting.sun_fixed(np.zeros((0, 3)), steps=3).ok
    assert not lighting.sun_fixed(np.zeros((3, 3))).ok
    assert not all(f.ok for f in lighting.white_furnace([]))
    assert not any(f.ok for f in added.menu_rows(grey))
    assert not added.text_edge(grey).ok
    assert not added.pages_apart(grey, grey).ok
    assert not added.film(grey, nothing).ok and not added.film(grey).ok
    assert not added.past_white(grey).ok
    assert not added.interface_white(np.full((540, 960, 3), 0.1, np.float32)).ok     # no menu stands open
    assert not added.bars(np.zeros((1920, 640, 3), np.float32)).ok                  # nothing is drawn between them


def test_a_picture_of_another_kind_is_no_pass():
    """The view of the light past white, and a window with bars: another picture cannot be judged as one, and says so."""
    with pytest.raises(ValueError, match="not the view"):
        added.past_white(made.soap(False))
    with pytest.raises(ValueError, match="no bars"):
        added.bars(np.full((540, 960, 3), 0.4, np.float32))


def test_a_log_that_tells_nothing_is_no_pass():
    """Each judge of the run's log, with the line it reads taken out of it."""
    log, where = made.tracer_lines(), (0.5, 0.5)
    without = lambda word: "\n".join(line for line in log.splitlines() if word not in line)  # noqa: E731
    assert added.fur(log).ok and added.spheres(log).ok and added.beams(log).ok and added.surfaces(log).ok and added.classic_draws(log).ok
    assert not added.surfaces(without("surfaces")).ok and not added.hdr_log("").ok and not added.hdr_log(without("hdr")).ok
    for judged in (lambda: added.fur(without("fur")), lambda: added.spheres(without("bubbles")), lambda: added.beams(without("beams")),
                   lambda: added.classic_draws(without("classic")), lambda: added.hole_place(without("black hole"), 0.0, 20000.0),
                   lambda: added.hole_bends(without("black hole"), 20000.0, 60.0, 540), lambda: added.hole_dark(made.black_hole(False), without("black hole"), where, 20000.0, 60.0)):
        with pytest.raises(ValueError, match="does not tell"):
            judged()


def test_the_last_word_of_the_log_counts():
    """The tracer tells its figures again each 300 frames, and the first are from before the scene stands."""
    before, after = made.tracer_lines("skin"), made.tracer_lines()
    assert added.fur(before + after).ok and not added.fur(after + before).ok
    assert added.spheres(made.tracer_lines("flat") + after).ok and not added.spheres(after + made.tracer_lines("flat")).ok


def test_a_bright_line_between_the_rows_is_no_row():
    """A mark three units high where no box is: the list counts the same rows as without it, and they stand as evenly."""
    plain = made.menu()
    marked, unit = plain.copy(), plain.shape[0] / added.SCREEN
    marked[int(64 * unit):int(67 * unit), int(plain.shape[1] * 0.1):int(plain.shape[1] * 0.9)] = 1.0
    assert [f.value for f in added.menu_rows(marked)] == [f.value for f in added.menu_rows(plain)]
    assert all(f.ok for f in added.menu_rows(marked))


def test_a_peak_no_higher_than_the_paper_white_is_no_hdr():
    """A display that says its peak is the paper white leaves no room for light past it."""
    told = added.HDR_ON.search(made.hdr_lines())
    peak, paper = told.groups()
    for said, right in ((int(paper) + 1, True), (int(paper), False), (int(paper) - 1, False)):
        judged = added.hdr_log(made.hdr_lines().replace(f"peak {peak} nits", f"peak {said} nits"))
        assert judged.ok == right, judged.line()
    assert peak != paper


def test_a_hole_nearer_or_farther_than_its_place_is_told():
    """In the right direction and at another distance: the lens belongs to another hole, or to none."""
    side = float(np.hypot(1500.0, 800.0))
    assert added.hole_place(made.tracer_lines(), side, 20000.0).ok
    for depth in (18000.0, 22000.0):
        assert not added.hole_place(made.tracer_lines(lens=(1500.0, -800.0, -depth)), side, 20000.0).ok


def test_the_console_draws_are_counted_over_the_whole_run():
    """The game counts anew every two seconds: a console draw in any of the lines is a fault, and a last line without one
    solid surface says that the overhaul's picture was given up."""
    good, bad, own = (made.tracer_lines(f) for f in ("", "classic", "own"))
    assert added.classic_draws(good).ok and added.classic_draws(own + good).ok
    assert not added.classic_draws(bad + good).ok and not added.classic_draws(good + bad).ok
    for log in (own, good + own):
        with pytest.raises(ValueError, match="the game's own"):
            added.classic_draws(log)


def test_the_bars_are_where_the_game_puts_them():
    """content_viewport.h: a picture between 9:21 and 96:9 fills the window, else it stands in the middle of it."""
    assert added.content_box(3840, 2160) == (0, 0, 3840, 2160) and added.content_box(900, 2100) == (0, 0, 900, 2100)
    assert added.content_box(640, 1920) == (0, 213, 640, 1706)
    left, top, right, bottom = added.content_box(6400, 400)
    assert (top, bottom) == (0, 400) and right - left == round(400 * 96 / 9) and abs(left - (6400 - right)) <= 1
    assert not all(f.ok for f in motion.shot_resets([], [], []))


def test_a_black_or_frozen_game_is_no_pass():
    """Three equal black frames agree with each other in everything; the checks that need motion or detail refuse them."""
    black = [np.zeros((216, 384, 3), np.float32)] * 12
    assert not any(f.ok for f in water.fall_flow(black, (0.1, 0.1, 0.9, 0.9)))
    assert not all(f.ok for f in water.waves(black, WHOLE, (0.1, 0.1)))
    assert not motion.sharpness(black[0], WHOLE).ok
    assert not all(f.ok for f in motion.first_person(black, WHOLE))
    assert not motion.twinkle(np.ones((4, 48))).ok


def test_a_slow_change_is_no_flicker():
    """Light that rises steadily, and a lamp that comes on once, are the scene's own."""
    frames = made.pipe_frames(False)
    rising = [np.clip(f * (1 + 0.03 * i), 0, 1) for i, f in enumerate(frames)]
    assert motion.shimmer(rising, WHOLE).ok
    sky = made.night_sky(True)
    assert not lighting.banding(sky, WHOLE).ok and lighting.banding(np.full_like(sky, 0.05), WHOLE).ok


def test_follow_takes_a_camera_out():
    """A slow pan over a still wall is no boiling once the frames lie on one another."""
    wall = imaging.encode(np.exp(0.4 * made._noise(30, 300, 460, 2.5))[..., None] * np.array([0.3, 0.25, 0.2]))
    frames = [wall[20:260, 20 + 3 * i:20 + 3 * i + 400] for i in range(5)]
    inner = Region((0.1, 0.1, 0.9, 0.9))
    assert not motion.shimmer(frames[::2] + frames[1::2], inner).ok
    assert motion.shimmer(motion.follow(frames), inner).ok


def test_the_suns_line_is_the_games():
    """The line the judge reads is the one the renderer writes."""
    source = HERE.parents[2] / "runtime" / "src" / "render" / "core" / "rt_glue.cpp"
    assert "[rt] the traced sun: %s (toward %.3f %.3f %.3f in the world" in source.read_text(encoding="utf-8")
    assert "[rt] camera cut at game frame" in source.read_text(encoding="utf-8")
    log = "[rt] the traced sun: the stage's light (toward -0.251 0.902 0.351 in the world, 64.4 degrees over the ground; warm)\n"
    assert np.allclose(lighting.sun_directions(log), [[-0.251, 0.902, 0.351]])


def test_a_sun_told_once_is_a_sun_that_stood():
    """The game tells a direction again only when it turned: one line and a camera step is what a right game writes."""
    line = "[rt] the traced sun: the stage's row (toward {} in the world, 33.0 degrees over the ground)\n"
    title, up, side = (line.format(d) for d in ("1.000 0.000 0.000", "0.000 1.000 0.000", "0.000 0.000 1.000"))
    start, cut = "extension: harness: frame 0 is game frame 900\n", "[rt] camera cut at game frame 1101\n"

    def judged(log):
        directions, steps = lighting.suns_of_a_test(log)
        return lighting.sun_fixed(directions, steps=steps)
    assert judged(title + up + start + cut).value == 0.0 and judged(title + up + start + cut).ok
    assert abs(judged(title + up + start + cut + side).value - 90.0) < 1e-6
    assert abs(judged(title + up + start + side + cut).value - 90.0) < 1e-6
    assert not judged(title + up + start).ok            # the camera never moved: nothing is shown
    assert not judged(cut + title + up + start).ok      # nor by a step before the test
    assert not judged(title + up + cut).ok and not judged(start + cut).ok and not judged("").ok


def test_the_furnace_is_physics():
    """The single scatter's albedo has known values: 1 for a smooth mirror, falling with roughness."""
    table = made.ggx_albedo(np.array([0.05, 0.5, 1.0]), np.array([0.5, 1.0]))
    assert abs(table[0, 1] - 1.0) < 0.005 and table[0, 0] > 0.98
    assert (np.diff(table, axis=0) < 0).all()
    # At roughness 1 seen straight on the visible normals are a cosine lobe and the masking is 2 nl / (nl + 1): the
    # integral of 2 - 1 / t from 1/2 to 1.
    assert abs(table[2, 1] - (1.0 - math.log(2.0))) < 0.002


if __name__ == "__main__":
    sys.exit(pytest.main([__file__, "-q"]))
