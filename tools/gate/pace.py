"""pace.py: the pacing measures of docs/plan/00-READ-FIRST.md 4.3 and the planner's bars (brief AD), from the game's [pace] lines.

  pace.py run --bin BIN --work WORK [--renderers d3d12,vulkan,d3d11] [--suite tests/pace/suite.json]
              [--device SERIAL [--device-lock PATH] [--apk APK --pak PAK]] [--lock D:/NebulaWork/plan/measure.lock]
              [--lock-wait MINUTES] [--quiet-minutes MINUTES] [--paks ...] [--diagnostics NAMES] [--history FILE] [--again]
              [--method auto|frametimeline|latency] [--start step|vsync] [--trace-processor PATH] [--baseline FILE]
              [--quarantine FILE] [--live-row NAME ...]
      Takes the measurement lock (waiting --lock-wait minutes for it); with --quiet-minutes, waits for a quiet machine before
      each PC run (tools/measure/quiet.py: no compiler, build tool or other copy of the game), and a machine still busy after
      that wait plays nothing more: WORK/pace-run.json names what kept it busy, as measure.py leaves a run that was not quiet unmeasured
      (pacing read beside another game is not the change's). Runs the suite through the harness (tools/lumacore/luma_test.py:
      real time, a visible window, no sound, a run lock of its own in WORK; a list such as gate.json as harness_calls says)
      on each renderer, or on an Android device,
      then digests the runs. With --apk and --pak the device's run installs the test app with the pak inside the device's
      lock and removes it after, as measure.py's tablet run does. --diagnostics: the game's --diagnostics for every run
      (`pace-fault`: the render thread sleeps four refreshes once every 2 s, the planted stutter the checks must refuse). --again:
      the median of three plays, with an early stop (the owner's yes of 11-30 to the planner's rule): a renderer whose first run
      has no FAIL row is done; one with a FAIL row is played twice more and each row takes the median of the three (median_run:
      a row fails that failed in two plays, or that failed in one with fewer than two plays that judged it and did not fail it).
      A play that was not played or wrote no run leaves the renderer without a run (not judged), unless two plays fail one row.
      The three plays stay in WORK/first, WORK/second and WORK/third.
      A device run also writes the game's timeline (--diagnostics timeline: its step moments) and takes the platform's records
      of the frames (tools/gate/frametimeline.py: Perfetto's FrameTimeline trace, SurfaceFlinger's --latency history).
  pace.py digest WORK [--history FILE] [--method ...] [--start ...] [--trace-processor PATH] [--baseline FILE]
      Reads every run under WORK (a renderer's three plays as one run, the median of each row), writes WORK/pace.json and prints
      the table. A device run's capture is read
      to its frametimeline.json (--method, --start: frametimeline.py; the trace by --trace-processor or NEBULA_TRACE_PROCESSOR)
      and gives its rows: refreshes from a frame's start to its scan-out, the misses by cause (a miss of no named cause, Unknown,
      fails above 0.05% of the frames), the game's own split of its late presents beside them, the GPU's composition; with
      --baseline (whose method and start then hold) the run against the stored figures of its rate. Each run's header prints the
      game's [platform] lines (what the platform offers the pacing, G10.3); a device run missing one of PLATFORM_KINDS fails the
      row "what the platform offers".
  pace.py keep WORK --history FILE --commit SHA [--quarantine FILE]
      Adds each run's figures of WORK/pace.json to FILE, the readings of main that the load row is judged against (the
      gate keeps them after main moved). With --quarantine, the passes of the quarantined rows go to that counters file.

A row whose name tools/gate/quarantine-live.tsv does not list, and whose counters line has fewer than 5 passes, is quarantined
(tools/gate/quarantine.py): it is shown with the verdict `quarantined: report only (n of 5 passes on main)` and refuses nothing,
whatever it says; --live-row NAME (a plant run's) makes a row live in that run. Digest names a quarantined row that would have failed.

The game writes a [pace] line every ten seconds of steps (runtime/include/galaxy/pacing_recorder.h). A run's measured
windows are those written after the harness's "frame 0" line (the test in its stage) except the first after it, which
may have begun before; the others are its load windows (the boot, the title, the stage's load). Each measure gets its
value, its target and pass, FAIL, recorded, or not measured (and why). The bars of brief AD:
  - bar 1, "even pictures" (the PC, VSync on): no missed refresh of the game's and no doubled picture in the measured
    windows. A missed refresh whose present call had returned half a refresh before the refresh it was due at is the
    system's (pacing.h Summary::missed_system): reported beside, not refused.
  - bar 2, "jumps": no two pictures shown one after the other whose (display moment - content moment) differ by more than
    1 ms, except across a seam (a closed wipe, a new swap chain, another refresh period: pacing.h Picture::seam).
  - the system's share (the PC; the owner's yes of 11-30: only what the check attributes to the game refuses): the game
    attributes missed refreshes alone, so in a window whose missed refreshes are all the system's, up to two jumps and one
    doubled picture for each of them are the system's too (system_share): bars 1 and 2 and the loads' jumps count without
    them and say them. A window with a miss of the game's, or with no miss, gives the system nothing.
  - the display lead in play (brief AD: a lead change in play is itself a jump; read from the game's `[display-lead] a->b refreshes`
    lines after frame 0, those between the wipe closing and the scene ready being a load's): one lead change in a run, up or
    down, is filed "lead moved" and refuses nothing (M-012: a line without a covered flag cannot tell a step down under a closed
    wipe from one in play), two or more fail. This live row and its stopgap stay until the row beside it, COVERED_LEAD_ROW, is
    live (5 passes on main, tools/gate/quarantine.py); the step that makes it so removes them.
  - COVERED_LEAD_ROW "display lead in play, covered flag" (G10.5, born in quarantine): the line's covered flag says whose a change
    is (`covered=1`: a closed wipe or a scene loading, a load's; `covered=0`: play's; a line without it is a load's between the
    wipe closing and the scene ready). In play one step up is filed "lead moved" where its [pace] window shows LEAD_MISSES missed
    refreshes of the game's (the one step up to stop repeated misses), and so is one step down after it (G10.5m: the clean spell
    after a late one takes the depth back down in play); every other change in play fails.
  - "animation error" (within 1 ms of the run's median) is a report only since brief AD, and so is the in-between delay's p99
    in a run whose lead moved in play (two leads in one figure: the lead row judges). With the lead still the delay is judged
    against its bound as before.
  - "loads": the game's missed refreshes and the jumps of the load windows. The row is a report ("recorded", with the figures) and
    refuses only a gross break (M-013): a count above LOAD_GROSS (2) times the most of the readings of its renderer since G10.1
    landed (--history, and LOAD_SEEN's, the first plays and refused landings the history does not keep; misses and jumps
    separately; no reading of the renderer: recorded, refused nothing). It stays until HELD_LOADS_ROW is live.
  - HELD_LOADS_ROW "loads, no miss or jump" (G10.5, born in quarantine): any game miss or jump of the load windows fails (brief AD
    bar 1, the whole run; G10.5's depth holds the worst ready time the scene transitions measure).
One row reads every window from the start, the boot's loads included: each shows at least nine tenths of the pictures its
rate asks for (a lead held high or a stalled schedule shows fewer: R-009, 36 pictures in ten seconds hid before frame 0).
Exit status: 0 when nothing failed and every run gave windows, 1 otherwise; 3 when the measurement lock stayed held, or
when a renderer was not played because the machine stayed busy and no run that was played failed.

The gate's two checks (tools/gate/gate.py):
  pace/pc      every landing that builds the game: tests/pace/gate.json (the test match cut to about 30 s of play) on
               Direct3D 12 and Vulkan, --again (the median of three plays where the first fails), the loads a report that refuses
               a gross break against the gate's pace-history.tsv; a FAIL row refuses.
  pace/tablet  an extra check by name (docs/plan/native/step-checks.tsv): tests/pace/tablet.json (rate-60, rate-120) on the
               tablet, under the tablet's lock and the measurement lock. Until tests/pace/tablet-base.json is stored (G10.2m,
               from frametimeline.py baseline), it records its rows and refuses nothing. With it stored, each row of the frame
               timeline's report (frametimeline.ROWS: the late, three-refresh and unnamed shares, the mean refreshes from a
               step to the screen, and the repeated, skipped and shifted pictures and jumps a minute that the present times
               show) is set against the bound of its rate, the median of the baseline's runs plus their range (the row "against
               the stored baseline"). A row refuses only where BASELINE_REFUSES names it for the rate (G10.4m: at 120 Hz the mean
               refreshes from a step to the screen); another row beyond its bound is said and refuses nothing, except that the
               jumps a minute refuse a gross break, a figure above BASELINE_GROSS (twice the highest clean run on record). A baseline that cannot judge a run (another method, no frames) is still the tool's fault.
               G10.5 adds HELD_BASELINE_ROW beside it (born in quarantine; the old row and BASELINE_GROSS stay until it is live):
               at 120 and 60 Hz the mean refreshes from a step to the screen and the jumps a minute refuse by their bounds
               (HELD_BASELINE_REFUSES), and at 60 Hz the jumps are held to 0 whatever the stored bound (BASELINE_HELD). The stored
               file holds the bounds of the gate's own length, clean 80 s runs of tests/pace/tablet.json; a 5-minute suite is read
               against tests/pace/tablet-base-300.json (G10.5m, the planner's order of 11-28). The owner's two bars are rows of
               their own, born in quarantine, each naming the step that owes it (quarantine-owners.tsv): OWNER_60_ROW, no second
               at a depth above two game steps at 60 Hz (G10.14; G10.11's until 11-29), and OWNER_120_ROW, no jump the screen shows at 120 Hz
               (G10.16; G10.12's until 11-29). A device run also records the renderer's depth report.
               G10.3 adds a second row, "what the platform offers": a device run whose log lacks a line of what the platform
               offers (PLATFORM_KINDS) is refused by it, which pace/tablet refuses by.
"""
import argparse
import datetime
import json
import math
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

TREE = pathlib.Path(__file__).resolve().parents[2]
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import frametimeline  # noqa: E402
import lockholder  # noqa: E402
import measure_wait  # noqa: E402
import quarantine  # noqa: E402

STEP_MS = 1000.0 / 60.0
PACE = re.compile(r"\[pace\] (.*)$")
FRAME_ZERO = re.compile(r"harness: frame 0 is game frame")
# The Vulkan renderer's own report of its presents (renderer_vk.cpp report_present_timing): late split by whether the picture
# reached the compositor after its time (available late) or was ready and shown later than asked (delayed late).
PRESENT_TIMING = re.compile(r"\[present-timing\] (\d+) frames: .*? (\d+) late, .*?late\(available/delayed\)=(\d+)/(\d+)")
# The display model's report of a change of its lead (runtime/src/render/frame_schedule.cpp begin_waiting): the lead in refreshes, and
# (G10.5) whether the screen was covered: 1 while a closed wipe covers it or a scene loads, 0 in play.
LEAD = re.compile(r"\[display-lead\] (-?\d+)->(-?\d+) refreshes(?: at qpc -?\d+)?(?: covered=([01]))?")
# A load's lines: the wipe closes, the old scene is destroyed, the new one is ready. A lead change between them is a load's, not play's
# (for COVERED_LEAD_ROW only where the line has no covered flag).
LOAD_OPENS = re.compile(r"held under the wipe|game: scene: \[(destroy|initialize) Scene")
LOAD_ENDS = re.compile(r"game: scene: \[scene ready\]")
# The row of COVERED_LEAD_ROW allows a step up of the lead in play only where its window shows this many of the game's missed refreshes.
LEAD_MISSES = 2
LEAD_ROW = "display lead in play"
COVERED_LEAD_ROW = "display lead in play, covered flag"
# The Vulkan renderer's report of its presents' depth (renderer_vk.cpp report_present_timing, G10.5): its steps up in play, the late
# presents after a mode change or a stage load it left out, and the seconds at a depth above two game steps (a fault state).
PRESENT_DEPTH = re.compile(r"\[present-timing\] .*?depth: steps in play (\d+), late after a mode change or stage load (\d+), "
                           r"seconds above two steps ([0-9.]+)")
DEPTH_ROW = "present depth"
# No picture held on the screen over a second (the coordinator's order of 11-29 after T-001), at every rate, from the game's own
# present times (VK_GOOGLE_display_timing's actual times in the [present-timing] lines' interval-max, every window from the start,
# the loads' too): the compositor's --latency rows hold only the last 128 pictures (1.07 s at 120 Hz), so a late read of them loses
# pictures and showed T-001's 12.4 s "stall" where the game's present times show none. Born in quarantine (quarantine.py).
STALL_ROW = "no picture held over a second"
PRESENT_INTERVAL = re.compile(r"\[present-timing\] .*?interval-max ([0-9.]+) ms")
STALL_MS = 1000.0
# Display reports must cover this share of a run's pictures before its display measures are judged.
COVERAGE = 0.99
# Every window from the start shows at least this share of the pictures its rate asks for.
SHOWN = 0.9
# The live loads row is a report: it refuses only a gross break, a count above LOAD_GROSS times the most of the readings of its
# renderer since G10.1 landed (M-013, the planner's order of 11-27: the scene-load stalls are R-009's, assigned to G10.5, and a count
# that varied 6 to 27 on identical code is no baseline for a refusal by comparison). The readings are those of --history (the deciding
# runs of the landings that moved main) and LOAD_SEEN, the most seen in first plays and landings that were refused, which the history
# does not keep: renderer -> (missed, jumps). G10.5 adds HELD_LOADS_ROW beside it (any miss or jump fails, born in quarantine, M-015);
# the step that removes the live row once HELD_LOADS_ROW is live removes LOAD_SEEN and LOAD_GROSS with it.
LOAD_ROW = "loads"
HELD_LOADS_ROW = "loads, no miss or jump"
LOAD_GROSS = 2
LOAD_SEEN = {"vulkan": (27, 46), "d3d12": (47, 172)}
# The system's share (system_share) in a PC window whose every missed refresh is the system's: for each such refresh the jump into
# the late picture and the jump back, and one picture the screen then never showed. Such windows read before 11-30 had at most 1.5
# jumps and 0.25 doubled pictures a missed refresh.
SYSTEM_JUMPS, SYSTEM_DOUBLED = 2, 1
HISTORY_COLUMNS = ("time", "commit", "run", "load_missed", "load_jumps", "load_windows", "missed", "missed_system", "jumps")
# The three plays of a renderer whose first run had a FAIL row (--again): WORK/<folder>/<renderer>, in the order played; WORK/<renderer>
# then holds no run, and the plays are read as one run, the median of each row (median_run). The first play's folder is FIRST.
PLAY_FOLDERS = ("first", "second", "third")
FIRST = PLAY_FOLDERS[0]
# The order of a row's verdicts for the median: a failing one is above every other, a filed one (the lead moved, a report) above a pass.
VERDICT_RANK = {"pass": 0, "lead moved": 1, "recorded": 1, "FAIL": 2}
NOT_MEASURED = "not measured"
# The exit status when the measurement lock stayed held (the machine's, not the change's: the gate's kind env).
LOCK_HELD = 3
# The exit status when a renderer was not played because the machine stayed busy (the machine's too).
NOT_QUIET = 3
# A device run's row against a stored baseline (frametimeline.judge): a row of the report beyond the bound of its rate (the median of
# the baseline's runs plus their range) is a FAIL of this row only where BASELINE_REFUSES names it; any other is "recorded" with the rows
# named (M-011 made the shares a report; G10.4m sets the rows that refuse, from the plant runs; brief AD: the bars refuse).
BASELINE_ROW = "against the stored baseline"
# Which rows of the baseline refuse, by the display's rate (G10.4m; frametimeline.ROWS: a row is its figure of the run's report). The
# bound of a row is the median of the baseline's runs plus their range (max - min). A row refuses only where the planted 20 ms sleep
# lay beyond its bound in every plant run and no clean run of the same build was beyond it (decisions G10.4m): at 120 Hz the mean
# refreshes from a step to the screen (bar 1's depth); at 60 Hz none, because the clean runs spread wider than the sleep's effect there
# (a hiccup of one run is as large). The other rows are a report: a figure beyond its bound said, nothing refused.
# The jumps a minute are a report in this row (the planner's order of 11-27 after the first landing of G10.4m: the clean tablet at 120 Hz
# makes 60 to 142 jumps a minute and a late share of 17 to 21%, the fault G10.5 to G10.9 exist to remove, not a bound to tune around);
# they refuse only a gross break, BASELINE_GROSS: a figure above twice the highest clean run on record at the rate (120 Hz: 2 x 142
# = 284 a minute; 60 Hz: 2 x 28 = 56). This row and BASELINE_GROSS stay until HELD_BASELINE_ROW is live (M-015).
BASELINE_REFUSES = {"120": ("refreshes_mean",), "60": ()}
BASELINE_GROSS = {"120": {"jumps_per_minute": 284.0}, "60": {"jumps_per_minute": 56.0}}
# G10.5's row beside it, born in quarantine (M-015): at both rates the mean refreshes (the depth plant, --diagnostics pace-depth, asks
# every picture a refresh later) and the jumps a minute (the planted sleep, --diagnostics pace-fault) refuse by their bounds, and at
# 60 Hz, where the clean tablet makes none, the jumps are held to 0 whatever the stored bound (BASELINE_HELD, brief AD bar 2). No gross
# break. Brief AD's 0 jumps at 120 Hz is the owner's bar and a row of its own until G10.16 meets it (OWNER_120_ROW).
HELD_BASELINE_ROW = "against the stored baseline, both rates"
HELD_BASELINE_REFUSES = {"120": ("refreshes_mean", "jumps_per_minute"), "60": ("refreshes_mean", "jumps_per_minute")}
# Rows held to a bound of their own, by rate, whatever the stored baseline's runs spread over: the jumps a minute at 0 at 60 Hz.
BASELINE_HELD = {"60": {"jumps_per_minute": 0.0}}
# The owner's bars (G10.5m, the planner's order of 11-28): shown and judged in every device run at their rate, born in quarantine, each
# with the step that owes it in quarantine-owners.tsv. A bar met on five landings in a row makes its row live.
OWNER_60_ROW = "owner bar: two refreshes at 60 Hz"
OWNER_120_ROW = "owner bar: no jumps at 120 Hz"
SCREEN_ROW = "what the screen showed"
# What the platform offers the pacing (G10.3): the game's `[platform] <kind>: <value>` lines (perf_hint.cpp, display_clock.cpp,
# host_window_sdl.cpp, renderer_vk.cpp), printed in each run's header. A device run must hold one line of each PLATFORM_KINDS with a
# value ("not supported (<why>)" is one), the frame timeline's at the run's own rate; one missing is a FAIL of PLATFORM_ROW, which
# pace/tablet refuses by beside the baseline row. Other kinds (hint-calls) are printed and not required.
PLATFORM = re.compile(r"\[platform\] ([a-z-]+): ?(.*?)\s*$")
PLATFORM_KINDS = ("hint-features", "frame-timeline", "game-mode", "thermal-thresholds", "vulkan-images")
PLATFORM_ROW = "what the platform offers"
PLATFORM_RATE = re.compile(r"([0-9.]+) Hz:")


def windows_of(log_text, from_start=False):
    """The run's measured [pace] windows, each a dict of its numbers; with from_start every window, the boot's too."""
    after = False
    seen_after = 0
    out = []
    for line in log_text.splitlines():
        if FRAME_ZERO.search(line):
            after, seen_after = True, 0
            continue
        m = PACE.search(line)
        if not m or not (after or from_start):
            continue
        seen_after += 1
        if seen_after == 1 and not from_start:
            continue  # may have begun before frame 0
        out.append({k: float(v) for k, v in re.findall(r"([a-z_0-9]+)=([-0-9.]+)", m.group(1))})
    return out


def leads_of(log_text, flag=False):
    """The lead changes the game told after the harness's frame 0, each {before, after (refreshes), load (between the wipe closing and
    the scene ready; with FLAG the line's covered flag where it has one), misses (the game's missed refreshes in the [pace] window
    the line fell in, None with no window after it)}."""
    after, loading, out, waiting = False, False, [], []
    for line in log_text.splitlines():
        if FRAME_ZERO.search(line):
            after, loading, out, waiting = True, False, [], []
            continue
        if not after:
            continue
        if LOAD_OPENS.search(line):
            loading = True
        elif LOAD_ENDS.search(line):
            loading = False
        m = LEAD.search(line)
        if m:
            load = m.group(3) == "1" if flag and m.group(3) is not None else loading
            lead = {"before": int(m.group(1)), "after": int(m.group(2)), "load": load, "misses": None}
            out.append(lead)
            waiting.append(lead)
            continue
        m = PACE.search(line)
        if m:
            figures = {k: float(v) for k, v in re.findall(r"([a-z_0-9]+)=([-0-9.]+)", m.group(1))}
            for lead in waiting:
                lead["misses"] = figures.get("missed", 0.0) - figures.get("missed_system", 0.0)
            waiting = []
    return out


def lead_row(leads, covered=False):
    """The row of the display lead in play (brief AD: a lead change in play is itself a visible jump; one step up to stop repeated
    misses counts as one event and is reported). The live row LEAD_ROW (LEADS from leads_of without the flag): ONE lead change in
    play per run, up or down, is filed "lead moved" and refused nothing; two or more fail (M-012's stopgap: without the covered
    flag a step down under a closed loading wipe cannot be told from one in play). With COVERED, the row COVERED_LEAD_ROW of G10.5
    (LEADS from leads_of with the flag, born in quarantine): a step up is filed only where its window shows LEAD_MISSES of the
    game's missed refreshes, and every other change in play fails. Changes inside a load are counted beside and judged by the loads
    rows' own rule."""
    play = [l for l in leads if not l["load"]]
    at_load = len(leads) - len(play)
    name = COVERED_LEAD_ROW if covered else LEAD_ROW
    target = ("no change in play; one step up after %d misses, and one down after it, reported" % LEAD_MISSES if covered
              else "no change in play; one change reported")
    if not play:
        return (name, "no change%s" % (", %d at loads" % at_load if at_load else ""), target, "pass")
    ups = [l for l in play if l["after"] > l["before"]]
    downs = [l for l in play if l["after"] < l["before"]]
    text = ", ".join("%d->%d refreshes" % (l["before"], l["after"]) for l in play)
    value = "%s in play%s" % (text, ", %d at loads" % at_load if at_load else "")
    if covered:
        # The step down a clean spell makes after the step up (PresentDepth, G10.5m) comes after it, one at most.
        ok = (len(ups) == 1 and ups[0]["misses"] is not None and ups[0]["misses"] >= LEAD_MISSES and len(downs) <= 1
              and (not downs or play.index(downs[0]) > play.index(ups[0])))
    else:
        # M-012's stopgap, removed with this row once COVERED_LEAD_ROW is live: one change in a run, either way, is a report.
        ok = len(play) == 1
    return (name, value, target, "lead moved" if ok else "FAIL")


def pictures_asked(window, test):
    """The pictures a window's rate asks for with VSync on: the refresh, or the test's rate on whole refreshes
    (144 on 240 Hz: every second refresh, 120); None where nothing fixes it (VSync off, an unlimited rate)."""
    if setting(test, "GALAXY_VSYNC_INTERVAL", "1") == "0" or window.get("refresh_ms", 0.0) <= 0:
        return None
    refresh = 1000.0 / window["refresh_ms"]
    try:
        rate = float(setting(test, "GALAXY_MAX_FPS", "0"))
    except ValueError:
        return None
    if rate <= 0 or rate >= refresh * 0.99:
        rate = refresh
    else:
        rate = refresh / math.ceil(refresh / rate - 0.01)  # 239.97 Hz over 120: 2
    return rate * window.get("seconds", 0.0)


def shown_from_start(windows, test):
    """The pictures-shown row: every window from the start against what its rate asks for."""
    asked = [(w, pictures_asked(w, test)) for w in windows]
    asked = [(w, a) for w, a in asked if a]
    if not asked:
        return None
    shares = [w.get("pictures", 0.0) / a for w, a in asked]
    worst = min(range(len(shares)), key=lambda i: shares[i])
    missed = sum(w.get("missed", 0.0) for w in windows)
    return ("pictures shown, from the start", "fewest %.0f%% (window %d of %d, %d pictures); %d missed in all" % (
        100 * shares[worst], worst + 1, len(windows), asked[worst][0].get("pictures", 0.0), missed),
        "every window %d%% of its rate" % (100 * SHOWN), "pass" if shares[worst] >= SHOWN else "FAIL")


def system_share(windows):
    """(jumps, doubled pictures) of PC windows that are the system's (the owner's yes of 11-30: pace/pc refuses only what the check
    attributes to the game). The game attributes missed refreshes alone (pacing.h Summary::missed_system), so only a window whose
    missed refreshes are all the system's gives the system a share: up to SYSTEM_JUMPS jumps and SYSTEM_DOUBLED doubled pictures
    for each of them. A window with a miss of the game's, or with no miss, gives none; a count above the share stays the game's."""
    jumps = doubled = 0.0
    for w in windows:
        system = w.get("missed_system", 0.0)
        if system > 0 and w.get("missed", 0.0) == system:
            jumps += min(w.get("jumps", 0.0), SYSTEM_JUMPS * system)
            doubled += min(w.get("doubled", 0.0), SYSTEM_DOUBLED * system)
    return jumps, doubled


def combine(windows):
    """One run's windows as one: counts summed, shares and averages weighted, percentiles and longest the largest."""
    if not windows:
        return None
    s = lambda k: sum(w.get(k, 0.0) for w in windows)
    top = lambda k: max(w.get(k, 0.0) for w in windows)

    def weighted(k, weight):
        total = sum(weight(w) for w in windows)
        return sum(w.get(k, 0.0) * weight(w) for w in windows) / total if total > 0 else 0.0
    seconds = s("seconds")
    return {
        "windows": len(windows), "seconds": seconds, "steps": s("steps"),
        "steps_per_second": sum(w["steps"] - 1 for w in windows) / seconds if seconds > 0 else 0.0,
        "pictures": s("pictures"), "displayed": s("displayed"), "generated": s("generated"),
        "refresh_ms": windows[-1].get("refresh_ms", 0.0), "on_time": s("on_time"), "missed": s("missed"),
        "doubled": s("doubled"), "missed_system": s("missed_system"),
        "system_jumps": system_share(windows)[0], "system_doubled": system_share(windows)[1],
        # Lines of a build before the jump count (G10.1) carry no jumps: None, not 0.
        "jumps": s("jumps") if all("jumps" in w for w in windows) else None, "jump_max_us": top("jump_max_us"),
        "animation_within_1ms": weighted("animation_within_1ms", lambda w: w.get("displayed", 0.0)),
        "animation_p99_us": top("animation_p99_us"),
        "delay_avg_us": weighted("delay_avg_us", lambda w: w.get("displayed", 0.0)), "delay_p99_us": top("delay_p99_us"),
        "render_avg_us": weighted("render_avg_us", lambda w: w.get("pictures", 0.0) - w.get("generated", 0.0)),
        "render_p99_us": top("render_p99_us"),
        "generated_render_avg_us": weighted("generated_render_avg_us", lambda w: w.get("generated", 0.0)),
        "generated_render_p99_us": top("generated_render_p99_us"),
        "step_work_avg_us": weighted("step_work_avg_us", lambda w: w.get("steps", 0.0)),
        "step_work_p99_us": top("step_work_p99_us"), "step_work_max_us": top("step_work_max_us"),
    }


def setting(test, key, default=""):
    # A run folder's test.json holds the runner's record, the test under "test"; a test file holds it at the top.
    for a in test.get("settings", test.get("test", {}).get("settings", [])):
        k, _, v = a.partition("=")
        if k == key:
            return v
    return default


def load_figures(windows, device=False):
    """The load windows' (game's missed refreshes, game's jumps); jumps None where the lines carry none. On the PC the jumps that
    are the system's (system_share) are not counted."""
    missed = sum(w.get("missed", 0.0) - w.get("missed_system", 0.0) for w in windows)
    jumps = None
    if all("jumps" in w for w in windows):
        jumps = sum(w["jumps"] for w in windows) - (0.0 if device else system_share(windows)[0])
    return missed, jumps


def load_value(loads, device=False):
    missed, jumps = load_figures(loads, device)
    value = "%d missed, %s jumps in %d windows" % (missed, "?" if jumps is None else "%d" % jumps, len(loads))
    system = 0.0 if device else system_share(loads)[0]
    if system:
        value += " (%d more jumps the system's)" % system
    return missed, jumps, value


def load_row(run, history):
    """The live loads row LOAD_ROW: the load windows' game misses and jumps, a report that refuses a gross break (LOAD_GROSS, M-013)."""
    loads = run.get("load_windows", [])
    if not loads:
        return None
    missed, jumps, value = load_value(loads, run.get("device", False))
    most_missed, most_jumps = load_most(history, run["renderer"])
    if most_missed is None:
        return (LOAD_ROW, value, "no readings of main yet: recorded", "recorded")
    limit_missed = LOAD_GROSS * most_missed
    limit_jumps = None if most_jumps is None else LOAD_GROSS * most_jumps
    ok = missed <= limit_missed and (jumps is None or limit_jumps is None or jumps <= limit_jumps)
    target = "a report until %r is live; refused above %d missed" % (HELD_LOADS_ROW, limit_missed)
    if limit_jumps is not None:
        target += ", %d jumps" % limit_jumps
    target += " (%d times the most of the readings since G10.1)" % LOAD_GROSS
    return (LOAD_ROW, value, target, "recorded" if ok else "FAIL")


def held_loads_row(run):
    """G10.5's loads row HELD_LOADS_ROW (born in quarantine): any game miss or jump of the load windows (the boot's and the first
    after frame 0) fails, brief AD bar 1, the whole run. A load window whose line carries no jumps fails too: the row cannot see
    what it must refuse."""
    loads = run.get("load_windows", [])
    if not loads:
        return None
    missed, jumps, value = load_value(loads, run.get("device", False))
    return (HELD_LOADS_ROW, value, "no missed refresh, no jump", "pass" if missed == 0 and jumps == 0 else "FAIL")


def load_most(history, renderer):
    """The most missed refreshes and the most jumps of the load windows seen on a renderer since G10.1 landed: the readings of every
    run of that renderer in HISTORY and LOAD_SEEN's; (None, None) where there is none."""
    seen = LOAD_SEEN.get(renderer)
    missed = [seen[0]] if seen else []
    jumps = [seen[1]] if seen else []
    for key, readings in history.items():
        if key.rsplit("/", 1)[-1] == renderer:
            missed += [r["load_missed"] for r in readings]
            jumps += [r["load_jumps"] for r in readings]
    return (max(missed) if missed else None, max(jumps) if jumps else None)


def depth_of(log_text):
    """The Vulkan renderer's depth report (PRESENT_DEPTH) summed over the [present-timing] windows after frame 0: (steps up in play,
    late presents left out after a mode change or a stage load, seconds above two game steps); None where no line carries it."""
    after, sums = False, None
    for line in log_text.splitlines():
        if FRAME_ZERO.search(line):
            after = True
            continue
        m = PRESENT_DEPTH.search(line)
        if not m or not after:
            continue
        values = (int(m.group(1)), int(m.group(2)), float(m.group(3)))
        sums = values if sums is None else tuple(a + b for a, b in zip(sums, values))
    return sums


def interval_max_of(log_text):
    """The longest time between two pictures the screen showed, in ms, over every [present-timing] window of the run (the boot's
    and the loads' too); None where no line carries it."""
    longest = None
    for line in log_text.splitlines():
        m = PRESENT_INTERVAL.search(line)
        if m:
            longest = max(longest or 0.0, float(m.group(1)))
    return longest


def stall_row(longest):
    """STALL_ROW of a device run: the longest picture on the screen against a second."""
    target = "under %.0f ms" % STALL_MS
    if longest is None:
        return (STALL_ROW, "-", target, "not measured: no [present-timing] lines")
    return (STALL_ROW, "longest %.1f ms" % longest, target, "pass" if longest < STALL_MS else "FAIL")


def depth_row(depth):
    """DEPTH_ROW of a device run (G10.5): the renderer's own count of its steps up in play, the lates it left out after a mode change
    or a stage load, and the seconds deeper than two game steps (the fault state brief AD names). Recorded: the lead rows and the
    screen's rows judge what a player sees."""
    if depth is None:
        return (DEPTH_ROW, "-", "the renderer's steps, left-out lates and seconds above two steps",
                "not measured: the [present-timing] lines carry no depth")
    return (DEPTH_ROW, "%d steps up in play, %d lates left out after a mode change or stage load, %.1f s above two steps" % depth,
            "reported (one step up in play is one event)", "recorded")


def present_timing_of(log_text):
    """The game's own split of its late presents (row 3 of the frame timeline): (frames, late, available late, delayed late) over
    the [present-timing] windows after frame 0, the first after it left out as for the [pace] windows; None where there is none."""
    after, seen, sums = False, 0, None
    for line in log_text.splitlines():
        if FRAME_ZERO.search(line):
            after, seen = True, 0
            continue
        m = PRESENT_TIMING.search(line)
        if not m or not after:
            continue
        seen += 1
        if seen == 1:
            continue
        values = [int(v) for v in m.groups()]
        sums = values if sums is None else [a + b for a, b in zip(sums, values)]
    return tuple(sums) if sums else None


def platform_lines_of(log_text):
    """The game's [platform] lines in the order written, each (kind, value), a line written again with the same value once."""
    out = []
    for line in log_text.splitlines():
        m = PLATFORM.search(line)
        if m and (m.group(1), m.group(2)) not in out:
            out.append((m.group(1), m.group(2)))
    return out


def platform_row(lines, refresh_ms):
    """PLATFORM_ROW of a device run: a line of each PLATFORM_KINDS with a value; "not supported" counts only with its reason, and a
    frame timeline's figure only at the run's own rate (within 1.5 Hz of its refresh)."""
    hz = 1000.0 / refresh_ms if refresh_ms else 0.0
    have = set()
    for kind, value in lines:
        if not value or (value.startswith("not supported") and "(" not in value):
            continue
        if kind == "frame-timeline" and not value.startswith("not supported"):
            m = PLATFORM_RATE.match(value)
            if not m or not hz or abs(float(m.group(1)) - hz) > 1.5:
                continue
        have.add(kind)
    missing = [k for k in PLATFORM_KINDS if k not in have]
    value = "%d of %d%s" % (len(PLATFORM_KINDS) - len(missing), len(PLATFORM_KINDS),
                            "; missing: " + ", ".join(missing) if missing else "")
    return (PLATFORM_ROW, value, "a line of each kind with its value (the frame timeline's at %.0f Hz)" % hz,
            "FAIL" if missing else "pass")


def owner_row(run, refresh_ms):
    """The owner's bar of a device run's rate, or None at another rate. 60 Hz: no second at a depth above two game steps, by the
    renderer's depth report (three refreshes from step to screen; the platform's mean beside it). 120 Hz: no jump among the
    pictures SurfaceFlinger showed."""
    hz = 1000.0 / refresh_ms if refresh_ms else 0.0
    report = run.get("frametimeline") or {}
    if 55 <= hz <= 65:
        depth, mean = run.get("depth"), report.get("refreshes_mean")
        target = "0.0 s above two steps"
        if depth is None:
            return (OWNER_60_ROW, "-", target, "not measured: the [present-timing] lines carry no depth")
        value = "%.1f s above two steps%s" % (depth[2], "" if mean is None else ", mean %.2f refreshes" % mean)
        return (OWNER_60_ROW, value, target, "pass" if depth[2] == 0 else "FAIL")
    if 110 <= hz <= 130:
        jumps = (report.get("shown") or {}).get("jumps_per_minute")
        target = "0 jumps a minute on the screen"
        if jumps is None:
            return (OWNER_120_ROW, "-", target, "not measured: no present times of the screen")
        return (OWNER_120_ROW, "%.1f jumps a minute" % jumps, target, "pass" if jumps == 0 else "FAIL")
    return None


def share_text(n, frames):
    return "%d (%.3f%%)" % (n, 100.0 * n / frames) if frames else "%d" % n


def frametimeline_rows(run, base=None, base_name=""):
    """A device run's rows from the platform's records (frametimeline.py): refreshes from a frame's start to its scan-out, the
    misses by cause (Unknown judged), the game's own split beside them, the GPU's composition; with a stored baseline, the run
    against it."""
    report = run.get("frametimeline")
    if report is None:
        return [("frame timeline", "-", "the platform's records of the frames", "not measured: the run has no capture")]
    rows = []
    frames, judged = report["frames"], report["refresh_frames"]
    how = "%s, start %s" % (report["method"], report["start"])
    if judged:
        rows.append(("frame start to scan-out", "%s of %d (%s)" % (", ".join("%s: %.2f%%" % (b, 100.0 * report["refreshes"][b] / judged)
                                                                          for b in frametimeline.BINS), judged, how),
                     "refreshes, recorded", "recorded"))
    else:
        rows.append(("frame start to scan-out", "-", "refreshes, recorded",
                     "not measured: %s" % ("; ".join(n for n in report["notes"] if "row 1" in n) or "no frame with a start")))
    if not frames:
        rows.append(("misses by cause", "-", "every miss named", "not measured: %s" % ("; ".join(report["notes"]) or "no frames")))
    else:
        for cause in frametimeline.CAUSES:
            n = report["causes"][cause]
            if cause == "Unknown":
                rows.append(("miss: Unknown", share_text(n, frames), "at most %.2f%% of %d frames" % (
                    100 * frametimeline.UNKNOWN_SHARE, frames), "FAIL" if frametimeline.unknown_fails(report) else "pass"))
            else:
                rows.append(("miss: %s" % cause, share_text(n, frames), "named (%s)" % how, "recorded"))
        rows.append(("buffer stuffing", share_text(report["buffer_stuffing"], frames), "counted, not a miss", "recorded"))
    shown = report.get("shown")
    if shown:
        lost = "; %d gaps of late reads unmeasured" % shown["lost_reads"] if shown.get("lost_reads") else ""
        rows.append((SCREEN_ROW, "%d pairs of pictures: %d repeated, %d skipped, %d shifted; %.1f events and %.1f jumps a minute%s" % (
            shown["pairs"], shown["repeated"], shown["skipped"], shown["shifted"], shown["events_per_minute"] or 0.0,
            shown["jumps_per_minute"] or 0.0, lost), "from the present times SurfaceFlinger recorded, beside the late share",
            "recorded"))
    game = run.get("present_timing")
    if game is not None:
        rows.append(("misses by the game's lines", "%d late of %d: %d available late, %d delayed late" % (game[1], game[0], game[2], game[3]),
                     "beside the causes", "recorded"))
    if report["gpu_frames"]:
        rows.append(("composed by the GPU", "%s; latched unsignaled %s" % (
            share_text(report["gpu_composition"], report["gpu_frames"]),
            "-" if report["latched_unsignaled"] is None else "%d" % report["latched_unsignaled"]), "recorded", "recorded"))
    if base is not None:
        rows.append(baseline_row(report, base, base_name))
        rows.append(baseline_row(report, base, base_name, held=True))
    return rows


def baseline_row(report, base, base_name, held=False):
    """The row of a device run against the stored baseline: BASELINE_ROW (live: BASELINE_REFUSES, and BASELINE_GROSS's gross break
    of the jumps), or with HELD G10.5's HELD_BASELINE_ROW (born in quarantine: HELD_BASELINE_REFUSES at both rates, the rows of
    BASELINE_HELD held to their own bound at their rate, no gross break). A row beyond its bound that refuses nothing is said."""
    bounds = BASELINE_HELD.get(frametimeline.rate_of(report)) if held else None
    verdict, text = frametimeline.judge(report, base, bounds)
    target = "no row beyond its bound (the median of the runs in %s plus their range%s)" % (base_name, "; jumps a minute 0" if bounds else "")
    if verdict == "FAIL":
        beyond = frametimeline.rows_beyond(report, base, bounds)
        rate = frametimeline.rate_of(report)
        refusing = [row for row, _figure, _bound in beyond if row in (HELD_BASELINE_REFUSES if held else BASELINE_REFUSES).get(rate, ())]
        if not held:
            refusing += [row for row, figure, _bound in beyond
                         if row not in refusing and figure > BASELINE_GROSS.get(rate, {}).get(row, float("inf"))]
        if refusing:
            text += "; beyond the bound and refusing: " + ", ".join(refusing)
        else:
            target = "report only at this rate: the rows beyond their bounds in %s refuse nothing" % base_name
            text += "; beyond the bound, a report: " + ", ".join(row for row, _f, _b in beyond)
            verdict = "recorded"
    return (HELD_BASELINE_ROW if held else BASELINE_ROW, text or "-", target, verdict)


def judge(run, history=None, base=None, base_name=""):
    """The rows for one run: (measure, value, target, verdict)."""
    c, test, on_device = run["figures"], run["test"], run["device"]
    rows = []
    if c is None:
        return [("all", "no measured [pace] window", "", "FAIL")]
    vsync = setting(test, "GALAXY_VSYNC_INTERVAL", "1") != "0"
    refresh = c["refresh_ms"]
    covered = c["pictures"] > 0 and c["displayed"] >= COVERAGE * c["pictures"]
    uncovered = "not measured: the renderer reported %d of %d pictures shown" % (c["displayed"], c["pictures"])
    rate = c["steps_per_second"]
    rows.append(("game speed", "%.4f steps a second" % rate, "60.000 within 0.01%",
                 "pass" if abs(rate - 60.0) <= 0.006 else "FAIL"))
    # The system's share of the doubled pictures and the jumps (system_share): the PC's rows alone refuse without it.
    system_jumps, system_doubled = (0.0, 0.0) if on_device else (c["system_jumps"], c["system_doubled"])
    if vsync and not on_device:
        game = c["missed"] - c["missed_system"]
        rows.append(("even pictures", "%d missed (%d the system's), %d doubled%s, %d of %d on time" % (
            c["missed"], c["missed_system"], c["doubled"], " (%d the system's)" % system_doubled if system_doubled else "",
            c["on_time"], c["displayed"]), "no missed refresh of the game's, none doubled",
            ("pass" if game == 0 and c["doubled"] - system_doubled == 0 else "FAIL") if covered else uncovered))
    if c["jumps"] is None:
        rows.append(("jumps", "-", "no change over 1 ms between two pictures shown",
                     "not measured: the [pace] lines carry no jumps"))
    else:
        rows.append(("jumps", "%d%s, largest change %.2f ms" % (
            c["jumps"], " (%d the system's)" % system_jumps if system_jumps else "", c["jump_max_us"] / 1000.0),
            "no change over 1 ms between two pictures shown", ("pass" if c["jumps"] - system_jumps == 0 else "FAIL") if covered
            else uncovered))
    leads = run.get("leads", [])
    rows.append(lead_row(leads))
    rows.append(lead_row(run.get("covered_leads", leads), covered=True))
    # The old figure (within 1 ms of the run's median) is a report only since brief AD: the jumps and the lead judge what it did.
    rows.append(("animation error", "%.2f%% within 1 ms (p99 %.0f us)" % (100 * c["animation_within_1ms"],
                                                                       c["animation_p99_us"]),
                 "report only (the jumps and the lead judge)", "recorded" if covered else uncovered))
    work = c["step_work_p99_us"] / 1000.0
    delay = c["delay_p99_us"] / 1000.0
    if c["generated"] > 0:
        bound = STEP_MS + refresh + work
        target = "one step + one refresh + the step's work (%.2f ms)" % bound
    else:
        bound = work + refresh
        target = "the step's work + one refresh (%.2f ms)" % bound
    moved = any(not l["load"] for l in leads)
    if moved:
        # A run whose lead moved in play has two leads in its delay: steady delay is the lead row's to judge (brief AD bar 4).
        target += ", reported: the lead moved in play, the lead row judges"
    rows.append(("delay, in-between pictures %s" % ("on" if c["generated"] > 0 else "off"),
                 "p99 %.2f ms (average %.2f)" % (delay, c["delay_avg_us"] / 1000.0), target,
                 (("recorded" if moved else "pass" if delay <= bound else "FAIL") if covered and refresh > 0 else uncovered)))
    if not on_device:
        longest = c["step_work_max_us"] / 1000.0
        rows.append(("long step", "longest %.2f ms (p99 %.2f)" % (longest, work), "none over 18 ms",
                     "pass" if longest <= 18.0 else "FAIL"))
    else:
        hz = 1000.0 / refresh if refresh > 0 else 0.0
        if 110 <= hz <= 130:
            share = c["on_time"] / c["displayed"] if c["displayed"] else 0.0
            rows.append(("tablet at 120 Hz", "%.2f%% one refresh after the last" % (100 * share), "99 of 100",
                         ("pass" if share >= 0.99 else "FAIL") if covered else uncovered))
        elif 55 <= hz <= 65:
            ok = c["missed"] == 0 and c["doubled"] == 0 and delay <= 2 * refresh
            rows.append(("tablet at 60 Hz", "%d missed, %d doubled, delay p99 %.2f ms" % (c["missed"], c["doubled"], delay),
                         "every picture at its time; two refreshes from step to display", ("pass" if ok else "FAIL")
                         if covered else uncovered))
    shown = shown_from_start(run.get("all_windows", []), test)
    if shown is not None:
        rows.append(shown)
    loads = load_row(run, history or {})
    if loads is not None:
        rows.append(loads)
        rows.append(held_loads_row(run))
    if c["generated"] > 0:
        rows.append(("in-between picture's render work", "%.3f ms average, %.3f p99" % (
            c["generated_render_avg_us"] / 1000.0, c["generated_render_p99_us"] / 1000.0),
            "does not grow with the objects drawn", "compared across stages"))
    if on_device:
        rows.append(platform_row(run.get("platform", []), refresh))
        rows.append(depth_row(run.get("depth")))
        rows.append(stall_row(run.get("interval_max")))
        rows += frametimeline_rows(run, base, base_name)
        owed = owner_row(run, refresh)
        if owed is not None:
            rows.append(owed)
    return rows


def read_history(path):
    """{run: [reading]} of a history file (HISTORY_COLUMNS), oldest first; {} where there is none."""
    out = {}
    if not path or not pathlib.Path(path).is_file():
        return out
    for line in pathlib.Path(path).read_text(encoding="utf-8").splitlines()[1:]:
        cells = line.split("\t")
        if len(cells) != len(HISTORY_COLUMNS):
            continue
        row = dict(zip(HISTORY_COLUMNS, cells))
        try:
            reading = {"commit": row["commit"], "load_missed": float(row["load_missed"]),
                       "load_jumps": float(row["load_jumps"]) if row["load_jumps"] != "-" else 0.0}
        except ValueError:
            continue
        out.setdefault(row["run"], []).append(reading)
    return out


def reading_of(method="auto", start="step", processor="", baseline="", counters="", live_rows=()):
    """How the device runs' frame timelines are read (frametimeline.read) and judged: a stored baseline (pace/tablet's
    tests/pace/tablet-base.json) names its method and start, which then hold whatever was asked. Which rows are new, so quarantined
    (quarantine.py): the counters file `counters` and the rows `live_rows` that count as live in this run (a plant run's)."""
    base = None
    if baseline:
        base = json.loads(pathlib.Path(baseline).read_text(encoding="utf-8"))
        method, start = base["method"], base["start"]
    return {"method": method, "start": start, "processor": processor, "base": base,
            "base_name": pathlib.Path(baseline).name if baseline else "",
            "quarantine": quarantine.Quarantine(counters, live_rows)}


def read_runs(work, history=None, reading=None):
    """Every run under WORK (not the play folders, PLAY_FOLDERS), each with its figures and rows; a device run's capture is read to
    its frametimeline.json (`reading`, reading_of's)."""
    reading = reading or reading_of()
    work = pathlib.Path(work)
    runs = []
    for log in sorted(work.rglob("run.log")):
        folder = log.parent
        if folder.relative_to(work).parts[0] in PLAY_FOLDERS:
            continue
        test_file = folder / "test.json"
        test = json.loads(test_file.read_text(encoding="utf-8")) if test_file.is_file() else {}
        device = (folder / "exit-info.txt").is_file() or (folder / "diagnostics.txt").is_file()
        text = log.read_text(encoding="utf-8", errors="replace")
        measured, every = windows_of(text), windows_of(text, from_start=True)
        run = {"run": str(folder.relative_to(work)), "run_key": "%s/%s" % (folder.parent.name, folder.name), "test": test,
               "renderer": folder.name, "device": device, "figures": combine(measured), "all_windows": every,
               "leads": leads_of(text), "covered_leads": leads_of(text, flag=True), "platform": platform_lines_of(text),
               "load_windows": every[:len(every) - len(measured)]}
        missed, jumps = load_figures(run["load_windows"], device)
        run["loads"] = {"windows": len(run["load_windows"]), "missed": missed, "jumps": jumps}
        if device:
            figures = run["figures"] or {}
            run["frametimeline"] = frametimeline.read(folder, reading["method"], reading["start"], reading["processor"],
                                                      figures.get("refresh_ms") or None)
            run["present_timing"] = present_timing_of(text)
            run["depth"] = depth_of(text)
            run["interval_max"] = interval_max_of(text)
        run["rows"] = judge(run, history, reading["base"], reading["base_name"])
        run["rows"], run["quarantine"] = quarantine.apply_rows(run["rows"], reading["quarantine"])
        runs.append(run)
    return runs


def failed_rows(run):
    return [r for r in run["rows"] if r[3] == "FAIL"]


def median_verdict(verdicts):
    """One row's verdict over the plays (None: a play without the row, or not played): its median. A row that failed in a play stays
    FAIL unless two plays judged it and did not fail it (a play that could not measure it does not outvote a failure); then the
    higher of those (VERDICT_RANK). A row no play failed takes the verdict most plays gave."""
    clean = [v for v in verdicts if v is not None and v != "FAIL" and not v.startswith(NOT_MEASURED)]
    if "FAIL" in verdicts:
        return "FAIL" if len(clean) < 2 else max(clean, key=lambda v: VERDICT_RANK.get(v, 0))
    said = [v for v in verdicts if v is not None]
    return max(said, key=said.count)


def own_rows(run):
    """{row: (value, target, verdict)} of a run, a quarantined row with the verdict it would have given live. A run with measured
    windows passes the row "all", which only a run without them writes."""
    out = {} if run["figures"] is None else {"all": ("measured windows", "", "pass")}
    for measure, value, target, verdict in run["rows"]:
        said = run["quarantine"].get(measure)
        out[measure] = (value, target, said["verdict"] if said else verdict)
    return out


def middle(dicts):
    """Each key's median over the dicts that have a number for it (None where none has): the figures of the middle play."""
    out = {}
    for key in dicts[0] if dicts else ():
        values = sorted(d[key] for d in dicts if d.get(key) is not None)
        out[key] = values[(len(values) - 1) // 2] if values else None
    return out


def median_run(plays, reading):
    """One run judged on a renderer's plays (PLAY_FOLDERS' order, None where a play wrote no run), each row on its median; the
    figures and loads, which the history keeps (keep), are each the middle one. None, the plays decide nothing: a play is missing
    and no row failed in two."""
    present = [p for p in plays if p is not None]
    tables = [own_rows(p) if p is not None else {} for p in plays] + [{}] * (len(PLAY_FOLDERS) - len(plays))
    rows, refused_twice = [], False
    for name in dict.fromkeys(name for p in present for name, *_ in p["rows"]):
        verdicts = [t[name][2] if name in t else None for t in tables]
        refused_twice |= verdicts.count("FAIL") >= 2
        verdict = median_verdict(verdicts)
        value, target = next((t[name][0], t[name][1]) for t in tables if name in t and t[name][2] == verdict)
        if "FAIL" in verdicts:
            value += " [median of 3 plays: %s]" % ", ".join(v or "-" for v in verdicts)
        rows.append((name, value, target, verdict))
    if len(present) < len(PLAY_FOLDERS) and not refused_twice:
        return None
    measured = [p["figures"] for p in present if p["figures"] is not None]
    run = dict(next((p for p in present if p["figures"] is not None), present[0]))
    run["figures"] = middle(measured) if measured else None
    run["loads"] = middle([p["loads"] for p in present if p["figures"] is not None] or [present[0]["loads"]])
    run["rows"], run["quarantine"] = quarantine.apply_rows(rows, reading["quarantine"])
    run["plays"] = [{"play": n + 1, "rows": p["rows"]} for n, p in enumerate(plays) if p is not None]
    return run


def read_decided(work, history=None, reading=None):
    """The runs of WORK that decide: every run outside the play folders, and for each run played three times with none outside them
    one run judged on its plays (median_run; none where they decide nothing)."""
    reading = reading or reading_of()
    work = pathlib.Path(work)
    runs = read_runs(work, history, reading)
    here = {r["renderer"] for r in runs}
    plays = [{r["run"]: r for r in read_runs(work / folder, history, reading) if r["renderer"] not in here}
             for folder in PLAY_FOLDERS]
    for key in sorted(set().union(*plays)):
        decided = median_run([p.get(key) for p in plays], reading)
        if decided is not None:
            runs.append(decided)
    return runs


def digest(work, history_path=None, reading=None):
    work = pathlib.Path(work)
    runs = read_decided(work, read_history(history_path), reading)
    failed = not runs
    for run in runs:
        settings = run["test"].get("settings", run["test"].get("test", {}).get("settings", []))
        print("%s (%s)" % (run["run"], ", ".join(settings) or "default settings"))
        for kind, value in run.get("platform", []):
            print("  platform %s: %s" % (kind, value))
        for measure, value, target, verdict in run["rows"]:
            print("  %-34s %-46s %-50s %s" % (measure, value, target, verdict))
            failed |= verdict == "FAIL"
            said = run["quarantine"].get(measure)
            if said and said["verdict"] == "FAIL":
                print("    quarantined row %s would have failed and refuses nothing" % measure)
    for n, folder in enumerate(PLAY_FOLDERS):
        for run in read_runs(work / folder, read_history(history_path), reading):
            bad = failed_rows(run)
            if bad:
                print("played again: play %d of 3, %s, failed: %s" % (n + 1, run["run"], "; ".join("%s %s" % (r[0], r[1]) for r in bad)))
    (work / "pace.json").write_text(json.dumps([{k: v for k, v in r.items() if k not in ("test", "all_windows", "load_windows")}
                                                for r in runs], indent=1), encoding="utf-8")
    return 1 if failed else 0


def keep(work, history_path, commit, counters=""):
    """Each run's figures of WORK/pace.json added to the history (HISTORY_COLUMNS); with `counters`, the passes of the quarantined rows
    (quarantine.keep: one pass for this main commit where every run of the row passed)."""
    runs = json.loads((pathlib.Path(work) / "pace.json").read_text(encoding="utf-8"))
    if counters:
        for line in quarantine.keep(counters, "row", quarantine.outcomes_of_runs(runs), commit[:9]):
            print("pace.py: quarantine: " + line)
    path = pathlib.Path(history_path)
    new = not path.is_file()
    now = datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S")
    with open(path, "a", encoding="utf-8", newline="\n") as f:
        if new:
            f.write("\t".join(HISTORY_COLUMNS) + "\n")
        for run in runs:
            c, loads = run.get("figures") or {}, run.get("loads") or {}
            if not c or not loads.get("windows"):
                continue
            cells = (now, commit[:9], run["run_key"], "%d" % loads["missed"],
                     "-" if loads.get("jumps") is None else "%d" % loads["jumps"], "%d" % loads["windows"],
                     "%d" % c.get("missed", 0), "%d" % c.get("missed_system", 0),
                     "-" if c.get("jumps") is None else "%d" % c["jumps"])
            f.write("\t".join(cells) + "\n")
    print("pace.py: the readings of %s kept in %s" % (commit[:9], path))
    return 0


def take_lock(path, who, wait_minutes=0.0):
    """The measurement lock, as measure.py takes it: a folder made at once or not at all, its holder.txt naming this process
    (`since T pid N`, tools/gate/lockholder.py), so that a killed run's lock is taken over. A lock whose holder's process has ended
    is taken over; one a living process holds, or one that names none (taken by hand), is waited for."""
    lock = pathlib.Path(path)
    until = time.time() + 60.0 * wait_minutes
    while True:
        try:
            lock.mkdir()
            break
        except FileExistsError:
            if lock.is_dir() and measure_wait.holder_of(lock) is None:
                try:
                    old = (lock / "holder.txt").read_text(encoding="utf-8", errors="replace").strip()
                except OSError:
                    old = ""
                shutil.rmtree(lock, ignore_errors=True)
                if not lock.exists():
                    print("pace.py: the measurement lock %s was held by pid %s, which has ended: taken over (%s)" % (
                        lock, lockholder.parse(old)[0], old), flush=True)
                    continue
            if time.time() < until:
                time.sleep(10)
                continue
            holder = lock / "holder.txt"
            print("pace.py: the measurement lock %s is held: %s" % (
                lock, holder.read_text(encoding="utf-8", errors="replace").strip() if holder.exists() else "unknown"), file=sys.stderr)
            sys.exit(LOCK_HELD)
    (lock / "holder.txt").write_text("%s %s %s\n" % (who, datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"),
                                                     lockholder.named()), encoding="utf-8")


def harness_calls(suite):
    """The harness runs that play --suite, each [target, --test NAME ...]. luma_test.py reads a list of tests only from a file
    named suite.json (its tests the folders beside it) and a test from its folder. So a test folder and a suite.json go as they
    are; another list (harness 1 and its tests, beside them: gate.json, tablet.json, short.json) is one run of the suite.json
    beside it, with --test for each of its tests that suite lists (one start, one install on a device), then one run of each
    other test's own folder, in the list's order. A list that cannot be read, or a test whose test.json is not there, stops
    pace.py before it takes the measurement lock."""
    path = pathlib.Path(suite)
    if path.is_dir() or path.name == "suite.json":
        return [[str(path)]]
    try:
        listed = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError) as error:
        raise SystemExit("pace.py: --suite %s is not a test folder, a suite.json or a list of tests: %s" % (path, error))
    tests = listed.get("tests") if isinstance(listed, dict) else None
    if (not isinstance(listed, dict) or listed.get("harness") != 1 or not isinstance(tests, list) or not tests
            or not all(isinstance(t, str) and t for t in tests)):
        raise SystemExit("pace.py: --suite %s: a list of tests is {\"harness\": 1, \"tests\": [names]}" % path)
    missing = [t for t in tests if not (path.parent / t / "test.json").is_file()]
    if missing:
        raise SystemExit("pace.py: --suite %s: no test.json for %s beside it" % (path, ", ".join(missing)))
    whole = path.parent / "suite.json"
    try:
        known = json.loads(whole.read_text(encoding="utf-8")).get("tests", []) if whole.is_file() else []
    except (OSError, ValueError, AttributeError):
        known = []
    listed_there = [t for t in tests if t in known]
    calls = [[str(whole)] + [w for t in listed_there for w in ("--test", t)]] if listed_there else []
    return calls + [[str(path.parent / t)] for t in tests if t not in listed_there]


def harness_lock(work, renderer, again=0, call=0):
    """The run lock the harness is given for a run (luma_test.py refuses a run without one): beside the renderer's folder, which
    --again moves to a play folder, one of its own for each harness run of the suite (call) and for each play after the first
    (`again`: 1 the second, as measure.py's harness-<run>-again.lock; 2 the third)."""
    play = "" if not again else "-again%s" % (int(again) if int(again) > 1 else "")
    return pathlib.Path(work) / ("harness-%s%s%s.lock" % (renderer, "-%d" % (call + 1) if call else "", play))


def harness_command(args, renderer, work, call, index=0, again=0):
    """The command of one harness run (harness_calls' `call`) on a renderer, into work/<renderer>."""
    diagnostics = [d for d in (args.diagnostics or "").split(",") if d]
    if args.device and "timeline" not in diagnostics:
        diagnostics.append("timeline")  # a device run's step moments, the frame timeline's frame starts (frametimeline.py)
    return ([sys.executable, "-X", "utf8", "-I", str(TREE / "tools/lumacore/luma_test.py"), "run", call[0]] + call[1:] +
            ["--bin", args.bin, "--work", str(pathlib.Path(work) / renderer), "--who", "pace", "--renderer", renderer,
             "--lock", str(harness_lock(work, renderer, again, index))] +
            (["--diagnostics", ",".join(diagnostics)] if diagnostics else []))


def play(args, renderer, work, again=0):
    """The harness runs of the suite on a renderer (or the device), into work/<renderer>: 0, or the first harness exit that
    was not 0."""
    code = 0
    for index, call in enumerate(harness_calls(args.suite)):
        one = play_one(args, harness_command(args, renderer, work, call, index, again))
        code = code or one
    return code


def play_one(args, command):
    env = dict(os.environ)
    if args.paks:
        env["LUMA_TEST_PAKS"] = args.paks
    if args.device:
        env[frametimeline.CAPTURE_ENV] = "1"  # the harness takes the platform's records of the frames (frametimeline.Capture)
    if args.device and args.apk:
        # The test app installed with the pak inside the device's lock and removed after (measure.py's tablet run).
        sys.path.insert(0, str(TREE / "tools" / "measure"))
        import measure
        tablet = argparse.Namespace(device=args.device, device_lock=args.device_lock, device_wait=args.device_wait,
                                    commit="pace", apk=args.apk, pak=args.pak)
        code, why = measure.on_tablet(tablet, command, env)
        if code is None:
            print("pace.py: the device's run did not start: %s" % why, flush=True)
            return 3
        return code
    if args.device:
        command = command + ["--device", args.device] + (["--device-lock", args.device_lock] if args.device_lock else [])
    return subprocess.run(command, env=env, check=False).returncode


def run(args):
    work = pathlib.Path(args.work)
    harness_calls(args.suite)  # a suite the harness cannot read stops here, before the lock and before any wait
    work.mkdir(parents=True, exist_ok=True)
    reading = reading_of(getattr(args, "method", "auto"), getattr(args, "start", "step"), getattr(args, "trace_processor", ""),
                         getattr(args, "baseline", ""), getattr(args, "quarantine", ""), getattr(args, "live_row", ()))  # a baseline that cannot be read stops pace.py before the lock
    take_lock(args.lock, "pace.py %s" % work, args.lock_wait)
    codes, busy, played_again = {}, {}, []
    history = read_history(args.history)

    def play_quiet(renderer, again=0):
        # With --quiet-minutes a PC run first waits for a quiet machine (tools/measure/quiet.py: no compiler, build tool or other copy
        # of the game). A machine still busy after the wait plays nothing more (pacing beside another game is not the change's: a
        # run measure.py finds not quiet is not measured either); the run's code is None and pace-run.json names what kept it busy. Once
        # one wait has run out, the renderers after it do not wait again.
        if not args.device and args.quiet_minutes is not None:
            quiet_now, why = (False, next(iter(busy.values()))) if busy else machine_quiet(args.quiet_minutes)
            if not quiet_now:
                busy[renderer] = why
                print("pace.py: %s not played: the machine was not quiet: %s" % (renderer, why), flush=True)
                return None
        return play(args, renderer, work, again)
    try:
        renderers = ["vulkan"] if args.device else args.renderers.split(",")
        for renderer in renderers:
            for folder in PLAY_FOLDERS:     # an earlier run's plays in this work folder are not this run's
                shutil.rmtree(work / folder / renderer, ignore_errors=True)
            codes[renderer] = play_quiet(renderer)
            if args.again and codes[renderer] is not None and any(failed_rows(r) for r in read_runs(work / renderer, history, reading)):
                print("pace.py: %s had a FAIL row: played twice more, each row judged on the median of the three plays" % renderer,
                      flush=True)
                keep_play(work, renderer, 0)
                played_again.append(renderer)
                for n in (1, 2):
                    code = play_quiet(renderer, again=n)
                    if code is None:
                        codes[renderer] = None
                        break
                    codes[renderer] = codes[renderer] or code
                    keep_play(work, renderer, n)
    finally:
        shutil.rmtree(args.lock, ignore_errors=True)
        (work / "pace-run.json").write_text(json.dumps({"harness_exit": codes, "not_quiet": busy}, indent=1), encoding="utf-8")
    code = digest(work, args.history, reading)
    decided = read_decided(work, history, reading)
    for renderer, why in busy.items():
        print("%s: not played, the machine was not quiet: %s" % (renderer, why))
    for renderer in played_again:
        if not any(r["renderer"] == renderer for r in decided):
            print("%s: not judged, fewer than three plays gave a run and no row failed in two" % renderer)
            code = 1
    if busy and not any(failed_rows(r) for r in decided):
        return NOT_QUIET
    return code


def keep_play(work, renderer, n):
    """Moves what the n-th play (from 0) of a renderer wrote to its play folder; nothing where it wrote no folder."""
    if (work / renderer).is_dir():
        (work / PLAY_FOLDERS[n]).mkdir(exist_ok=True)
        shutil.move(str(work / renderer), str(work / PLAY_FOLDERS[n] / renderer))


def machine_quiet(minutes):
    """(True, "") when nothing makes the machine busy (quiet.wait_quiet, waiting up to `minutes`), else (False, what ran)."""
    sys.path.insert(0, str(TREE / "tools" / "measure"))
    import quiet
    return quiet.wait_quiet(minutes=minutes, say=lambda text: print(text.replace("measure.py", "pace.py"), flush=True))


def parser():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = p.add_subparsers(dest="command", required=True)
    r = sub.add_parser("run")
    r.add_argument("--bin", required=True)
    r.add_argument("--work", required=True)
    r.add_argument("--renderers", default="d3d12,vulkan,d3d11")
    r.add_argument("--suite", default=str(TREE / "tests/pace/suite.json"),
                   help="a test folder, a suite.json, or another list of tests beside them (tests/pace/gate.json): harness_calls")
    r.add_argument("--device", default="")
    r.add_argument("--device-lock", default="")
    r.add_argument("--device-wait", type=float, default=20.0, help="minutes to wait for a held device lock (with --apk)")
    r.add_argument("--apk", default="", help="with --device: the test app to install for the run, with --pak")
    r.add_argument("--pak", default="")
    r.add_argument("--lock", default="D:/NebulaWork/plan/measure.lock")
    r.add_argument("--lock-wait", type=float, default=0.0, help="minutes to wait for a held measurement lock")
    r.add_argument("--quiet-minutes", type=float, default=None,
                   help="a PC run's wait for a quiet machine (no compiler, build tool or other game copy); still busy after it, the run "
                        "is not played (pace-run.json says what kept it busy). Not given: no wait, every run plays")
    r.add_argument("--paks", default=os.environ.get("LUMA_TEST_PAKS", ""))
    r.add_argument("--diagnostics", default="", help="the game's --diagnostics for every run (pace-fault: the planted stutter)")
    r.add_argument("--history", default="", help="main's readings the load row is judged against (pace.py keep writes them)")
    r.add_argument("--quarantine", default="", help="the counters file of the new rows (quarantine.py)")
    r.add_argument("--live-row", action="append", default=[], help="a row that is live in this run whatever its count (a plant run's)")
    r.add_argument("--again", action="store_true",
                   help="a renderer whose first run has a FAIL row is played twice more; each row is judged on the median of the three")
    d = sub.add_parser("digest")
    d.add_argument("work")
    d.add_argument("--history", default="")
    d.add_argument("--quarantine", default="")
    d.add_argument("--live-row", action="append", default=[])
    for q in (r, d):
        # A device run's frame timeline (frametimeline.py): how it is read, and the stored baseline it is judged against.
        q.add_argument("--method", choices=frametimeline.METHODS, default="auto",
                       help="the frame timeline's source: auto (the decision rule), frametimeline or latency")
        q.add_argument("--start", choices=frametimeline.STARTS, default="step",
                       help="a frame's start: the game's step moment or the Choreographer vsync of the frame")
        q.add_argument("--trace-processor", default=os.environ.get(frametimeline.PROCESSOR_ENV, ""),
                       help="Perfetto's trace_processor_shell (else %s); none: the trace is not read" % frametimeline.PROCESSOR_ENV)
        q.add_argument("--baseline", default="", help="a stored baseline (tests/pace/tablet-base.json): its method and start hold, "
                                                      "and each device run is judged against it")
    k = sub.add_parser("keep")
    k.add_argument("work")
    k.add_argument("--history", required=True)
    k.add_argument("--commit", required=True)
    k.add_argument("--quarantine", default="", help="the counters file of the new rows (quarantine.py)")
    return p


def main():
    p = parser()
    args = p.parse_args()
    if args.command == "run":
        if args.apk and not (args.device and args.pak):
            p.error("--apk needs --device and --pak")
        sys.exit(run(args))
    if args.command == "keep":
        sys.exit(keep(args.work, args.history, args.commit, args.quarantine))
    sys.exit(digest(args.work, args.history, reading_of(args.method, args.start, args.trace_processor, args.baseline,
                                                        args.quarantine, args.live_row)))


if __name__ == "__main__":
    main()
