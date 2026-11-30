"""pace_test.py: tools/gate/pace.py on run logs whose verdicts are known: the windows it uses, how it combines them,
each 4.3 verdict and each bar of brief AD (the game's misses, the jumps, the loads against main's readings), pass and FAIL;
the [platform] lines of what the platform offers (G10.3: the header, and a device run's row when one is missing);
the history it keeps; the gate's suite tests/pace/gate.json (G10.1); run's harness locks and quiet wait (a fake harness); a
renderer whose first play failed judged on three plays, each row on the median (the owner's yes of 11-30); and the
measurement lock (mend M-045): its holder named by process, a killed run's lock taken over, a living or a hand holder kept."""
import contextlib
import io
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import types

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import pace  # noqa: E402
import lockholder  # noqa: E402

LINE = ("[pace] seconds=9.983333 steps=600 steps_per_second=60.0000 pictures={pictures} displayed={displayed} "
        "generated={generated} refresh_ms={refresh} on_time={on_time} missed={missed} doubled=0 "
        "missed_system={system} jumps={jumps} jump_max_us={jump_max} animation_within_1ms={within} animation_p99_us=80.0 delay_avg_us=20000.0 delay_p99_us={delay} "
        "render_avg_us=3000.0 render_p99_us=4000.0 generated_render_avg_us=500.0 generated_render_p99_us=700.0 "
        "step_work_avg_us=3000.0 step_work_p99_us=4000.0 step_work_max_us={longest}")


def line(**k):
    v = dict(pictures=1200, displayed=1200, generated=600, refresh=8.333, on_time=1199, missed=0, within=1.0,
             delay=25000.0, longest=5000.0, system=0, jumps=0, jump_max=120.0)
    v.update(k)
    return LINE.format(**v)


def old_line(**k):
    """A line of a build before the jump count (G10.1): no missed_system, jumps or jump_max_us."""
    return re.sub(r" missed_system=\S+ jumps=\S+ jump_max_us=\S+", "", line(**k))


def write_run(work, name, lines, settings):
    folder = work / name / "d3d12"
    folder.mkdir(parents=True)
    (folder / "run.log").write_text("\n".join(lines) + "\n", encoding="utf-8")
    (folder / "test.json").write_text(json.dumps({"name": name, "settings": settings}), encoding="utf-8")


def verdicts(work):
    return {r["run"].split("\\")[0].split("/")[0]: {m: v for m, _, _, v in r["rows"]}
            for r in json.loads((work / "pace.json").read_text(encoding="utf-8"))}


def judged(work):
    """verdicts, with a quarantined row's own verdict (what it would have said live) in place of its report-only verdict."""
    return {r["run"].split("\\")[0].split("/")[0]: {m: (r.get("quarantine") or {}).get(m, {}).get("verdict", v) for m, _, _, v in r["rows"]}
            for r in json.loads((work / "pace.json").read_text(encoding="utf-8"))}


def lock_cases(check):
    """measure.lock (mend M-045): pace.py's holder line names its process, a lock whose holder ended is taken over, and one held by
    a living process or by hand is not. The planted fault: a pace.py that was killed while it held the lock."""
    gate_dir = pathlib.Path(__file__).resolve().parents[1]
    with tempfile.TemporaryDirectory() as tmp:
        lock = pathlib.Path(tmp) / "measure.lock"
        holder = lock / "holder.txt"

        def taken(who):
            try:
                with contextlib.redirect_stdout(io.StringIO()) as said, contextlib.redirect_stderr(io.StringIO()):
                    pace.take_lock(lock, who)
            except SystemExit as stop:
                return stop.code, ""
            return 0, said.getvalue()
        code, _ = taken("pace.py here")
        pid, since = lockholder.parse(holder.read_text(encoding="utf-8"))
        check(code == 0 and pid == os.getpid() and holder.read_text(encoding="utf-8").startswith("pace.py here "),
              "the holder line names this process: %r" % holder.read_text(encoding="utf-8"))
        check(os.name != "nt" or since == lockholder.process_started(os.getpid()), "and when it started: %s" % since)
        check(taken("pace.py second")[0] == pace.LOCK_HELD, "a lock a living process holds is not taken")
        shutil.rmtree(lock)
        # The planted fault: a pace.py killed while it holds the lock.
        program = ("import sys, time; sys.path.insert(0, %r); import pace; pace.take_lock(%r, 'pace.py killed'); "
                   "print('held', flush=True); time.sleep(120)" % (str(gate_dir), str(lock)))
        child = subprocess.Popen([sys.executable, "-X", "utf8", "-I", "-c", program], stdout=subprocess.PIPE, text=True)
        try:
            check(child.stdout.readline().strip() == "held" and taken("pace.py beside")[0] == pace.LOCK_HELD,
                  "the other process holds it while it runs")
        finally:
            child.kill()
            child.wait()
        left = holder.read_text(encoding="utf-8") if holder.exists() else ""
        code, said = taken("pace.py after")     # `child` still holds the ended process's handle: its number is not given away
        check(code == 0 and "pace.py after" in holder.read_text(encoding="utf-8") and "taken over" in said and str(child.pid) in left,
              "a killed run's lock is taken over (left %r, exit %s, said %r)" % (left, code, said))
        child.stdout.close()
        # A line with no pid is a lock taken by hand; a folder with no holder line yet is another's that is being taken.
        for text in ("pace.py D:/work/plant 2026-11-30 04:08:33", None):
            shutil.rmtree(lock, ignore_errors=True)
            lock.mkdir()
            if text is not None:
                holder.write_text(text + "\n", encoding="utf-8")
            check(taken("pace.py other")[0] == pace.LOCK_HELD and lock.is_dir(), "a lock that names no process holds: %r" % text)


ZERO = "extension: harness: frame 0 is game frame 900"
CLEAN = (line(), ZERO, line(), line(), line())
STUTTER = (line(), ZERO, line(), line(missed=4, jumps=16, jump_max=12510.0), line())


def played(check, root, name, plays, quiet_answers=()):
    """pace.run with --again on gate.json with a fake harness. `plays`: {renderer: [what each of its plays writes]}, each the run's
    log lines, or None for a play that writes no run (the harness's exit 1); the last entry is every later play's, and a renderer
    not named plays clean. Returns (exit, the renderers played in order, {renderer: {row: verdict}}, WORK)."""
    work = root / name
    commands = []

    def harness(command, env=None, check=False):
        folder = pathlib.Path(command[command.index("--work") + 1])
        renderer = folder.name
        n = commands.count(renderer)
        commands.append(renderer)
        script = plays.get(renderer) or [CLEAN]
        lines = script[min(n, len(script) - 1)]
        if lines is None:
            return types.SimpleNamespace(returncode=1)
        run_folder = folder / "runs" / "match-30" / "pace-match-30" / renderer
        run_folder.mkdir(parents=True)
        (run_folder / "run.log").write_text("\n".join(lines) + "\n", encoding="utf-8")
        (run_folder / "test.json").write_text(json.dumps({"settings": ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]}),
                                              encoding="utf-8")
        return types.SimpleNamespace(returncode=0)

    saved = (pace.subprocess, pace.machine_quiet)
    answers = iter(quiet_answers)
    try:
        pace.subprocess = types.SimpleNamespace(run=harness)
        pace.machine_quiet = lambda minutes: next(answers, (True, ""))
        suite = pathlib.Path(__file__).resolve().parents[3] / "tests" / "pace" / "gate.json"
        args = types.SimpleNamespace(bin="B", work=str(work), suite=str(suite), renderers="d3d12,vulkan", device="", apk="",
                                     diagnostics="", paks="", lock=str(root / "measure.lock"), lock_wait=0.0, quiet_minutes=30.0,
                                     history="", again=True)
        with contextlib.redirect_stdout(io.StringIO()):
            code = pace.run(args)
    finally:
        pace.subprocess, pace.machine_quiet = saved
    runs = json.loads((work / "pace.json").read_text(encoding="utf-8"))
    rows = {r["renderer"]: {m: (r.get("quarantine") or {}).get(m, {}).get("verdict", v) for m, _, _, v in r["rows"]} for r in runs}
    check(len(runs) == len(rows), "%s: one run for each renderer in pace.json" % name)
    return code, commands, rows, work


def median_cases(check):
    """The owner's yes of 11-30 to the planner's rule: pace/pc is judged on the middle of three plays, with an early stop. A first
    play that passes is the only one; a renderer whose first play fails is played twice more and each row takes the median of the
    three. The planted faults: a stutter in every play is refused; a stutter in one play of three passes."""
    def json_of(work, name):
        return json.loads((work / name).read_text(encoding="utf-8"))

    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        code, commands, rows, work = played(check, root, "clean", {})
        check(code == 0 and commands == ["d3d12", "vulkan"], "a passing first play adds no play: exit %d, %s" % (code, commands))
        check(not any((work / f).exists() for f in ("first", "second", "third")), "and keeps no play folder")
        code, commands, rows, _ = played(check, root, "every", {"d3d12": [STUTTER]})
        check(code == 1 and commands == ["d3d12"] * 3 + ["vulkan"] and rows.get("d3d12", {}).get("jumps") == "FAIL"
              and rows.get("d3d12", {}).get("even pictures") == "FAIL" and rows["vulkan"]["jumps"] == "pass",
              "a stutter in every play is refused after three plays: exit %d, %s, %s" % (code, commands, rows))
        code, commands, rows, work = played(check, root, "one", {"d3d12": [STUTTER, CLEAN, CLEAN]})
        check(code == 0 and commands == ["d3d12"] * 3 + ["vulkan"] and rows.get("d3d12", {}).get("jumps") == "pass"
              and rows.get("d3d12", {}).get("even pictures") == "pass", "a stutter in one play of three passes: exit %d, %s, %s" % (
                  code, commands, rows.get("d3d12")))
        value = [v for r in json_of(work, "pace.json") if r["renderer"] == "d3d12" for m, v, _, _ in r["rows"] if m == "jumps"]
        check(value and "median of 3 plays: FAIL, pass, pass" in value[0], "the row says what each play said: %s" % value)
        said = io.StringIO()
        with contextlib.redirect_stdout(said):
            digested = pace.digest(work)
        check(digested == 0 and "play 1 of 3" in said.getvalue() and "jumps 16" in said.getvalue(),
              "digest of the saved folder judges the same and names the play that failed: %d %r" % (digested, said.getvalue()[-400:]))
        for at in ((0, 1), (0, 2)):
            script = [STUTTER if n in at else CLEAN for n in range(3)]
            code, commands, rows, _ = played(check, root, "two-%d%d" % at, {"vulkan": script})
            check(code == 1 and commands == ["d3d12"] + ["vulkan"] * 3 and rows.get("vulkan", {}).get("jumps") == "FAIL",
                  "a stutter in plays %s of three is refused: exit %d, %s" % (at, code, rows.get("vulkan")))
        # Each row takes its own median: three different rows, each failing in one play, pass.
        code, _, rows, _ = played(check, root, "each-once", {"d3d12": [
            (line(), ZERO, line(), line(jumps=3, jump_max=4000.0), line()),
            (line(), ZERO, line(), line(missed=1), line()),
            (line(), ZERO, line(), line(longest=25000.0), line())]})
        check(code == 0 and [rows.get("d3d12", {}).get(m) for m in ("jumps", "even pictures", "long step")] == ["pass"] * 3,
              "three rows that each fail once pass: exit %d, %s" % (code, rows.get("d3d12")))
        # A play that could not judge a row does not outvote a failure: the row needs two plays that judged it and did not fail it.
        unmeasured = (line(), ZERO, old_line(), old_line(), old_line())
        code, _, rows, _ = played(check, root, "unmeasured", {"d3d12": [STUTTER, unmeasured, CLEAN]})
        check(code == 1 and rows.get("d3d12", {}).get("jumps") == "FAIL",
              "a failed row, one play that could not judge it and one pass: refused: exit %d, %s" % (code, rows.get("d3d12")))
        # A first play with no measured window, then two good ones: the median passes. Two with none: refused.
        code, _, rows, _ = played(check, root, "no-window", {"d3d12": [(ZERO,), CLEAN, CLEAN]})
        check(code == 0 and rows.get("d3d12", {}).get("jumps") == "pass" and rows.get("d3d12", {}).get("all") == "pass",
              "one play of three with no window passes: exit %d, %s" % (code, rows.get("d3d12")))
        code, _, rows, _ = played(check, root, "no-windows", {"d3d12": [(ZERO,), CLEAN, (ZERO,)]})
        check(code == 1 and rows.get("d3d12", {}).get("all") == "FAIL",
              "two plays of three with no window are refused: exit %d, %s" % (code, rows.get("d3d12")))
        # A play the busy machine kept away, or one that wrote no run: three are needed, unless two already fail one row.
        busy = (False, "still busy after 30 minutes: Nebula.exe (pid 9)")
        code, _, rows, work = played(check, root, "busy-third", {"d3d12": [STUTTER, CLEAN]}, [(True, ""), (True, ""), busy])
        said = json_of(work, "pace-run.json")
        check(code == pace.NOT_QUIET and "d3d12" not in rows and "d3d12" in said["not_quiet"],
              "a third play the busy machine kept away: not judged: exit %d, %s, %s" % (code, list(rows), said))
        code, _, rows, _ = played(check, root, "busy-decided", {"d3d12": [STUTTER, STUTTER]}, [(True, ""), (True, ""), busy])
        check(code == 1 and rows.get("d3d12", {}).get("jumps") == "FAIL",
              "two plays that fail a row decide it though the third was not played: exit %d, %s" % (code, rows.get("d3d12")))
        for name, script in (("no-second", [STUTTER, None, CLEAN]), ("no-third", [STUTTER, CLEAN, None])):
            code, commands, rows, work = played(check, root, name, {"d3d12": script})
            said = json_of(work, "pace-run.json")
            check(code == 1 and "d3d12" not in rows and said["harness_exit"]["d3d12"] == 1 and commands.count("d3d12") == 3,
                  "%s: a play with no run is no pass: exit %d, %s, %s, %s" % (name, code, list(rows), said, commands))
        # The history keeps the middle load figures of the three plays: one play's outlier does not widen the loads row's bound.
        loads = lambda n: (line(missed=n), ZERO, line(), line(), line())
        stuttering = (line(missed=90), ZERO, line(), line(jumps=3, jump_max=4000.0), line())
        code, _, _, work = played(check, root, "history", {"d3d12": [stuttering, loads(5), loads(7)]})
        history = root / "history.tsv"
        with contextlib.redirect_stdout(io.StringIO()):
            pace.keep(work, str(history), "abcdef0123456")
        kept = {k: [r["load_missed"] for r in v] for k, v in pace.read_history(str(history)).items()}
        check(code == 0 and kept.get("pace-match-30/d3d12") == [7.0], "the median play's loads are kept: exit %d, %s" % (code, kept))
        # A quarantined row passes or fails on the median too (its pass is what quarantine.keep counts).
        said = {r["renderer"]: r["quarantine"].get(pace.HELD_LOADS_ROW, {}).get("verdict") for r in json_of(work, "pace.json")}
        check(said == {"d3d12": "FAIL", "vulkan": "pass"}, "the quarantined loads row, failed in three plays, stays failed: %s" % said)
        # A work folder used again holds no play of the run before.
        played(check, root, "used-again", {"d3d12": [STUTTER]})
        for renderer in ("d3d12", "vulkan"):
            shutil.rmtree(root / "used-again" / renderer, ignore_errors=True)
        code, _, rows, work = played(check, root, "used-again", {})
        check(code == 0 and rows.get("d3d12", {}).get("jumps") == "pass" and not (work / "third" / "d3d12").exists(),
              "the plays of an earlier run in the folder are removed: exit %d, %s" % (code, rows.get("d3d12")))


def system_cases(check):
    """The owner's yes of 11-30: pace/pc refuses only what the check attributes to the game. In a window whose missed refreshes are
    all the system's, up to two jumps and one doubled picture for each are the system's too: reported, never refusing. The planted
    fault: a late frame of the game's own (its present called late) is refused, alone and beside the system's."""
    def window(system=0, ours=0, jumps=0, doubled=0):
        said = line(missed=system + ours, system=system, jumps=jumps, jump_max=12502.6 if jumps else 120.0)
        return said.replace(" doubled=0 ", " doubled=%d " % doubled)

    settings = ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]
    cases = {
        "system": [window(system=4, jumps=4, doubled=1), window()],     # the window of G7.5b's refused play of 11-30
        "system-most": [window(system=4, jumps=8, doubled=4)],
        "ours": [window(ours=1, jumps=2)],                              # the planted late frame
        "ours-quiet": [window(ours=1)],
        "ours-beside": [window(system=4, ours=1, jumps=6)],             # in one window with the system's
        "ours-after": [window(system=4, jumps=6), window(ours=1, jumps=2)],
        "over-jumps": [window(system=1, jumps=3)],
        "over-doubled": [window(system=1, jumps=2, doubled=2)],
        "no-miss": [window(jumps=1)],
        "no-miss-doubled": [window(doubled=1)],
        "elsewhere": [window(system=4), window(jumps=2)],               # the system's miss in another window excuses nothing
    }
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        for name, windows in cases.items():
            write_run(work, name, [line(), ZERO, line()] + windows, settings)
        with contextlib.redirect_stdout(io.StringIO()):
            pace.digest(work)
        v = verdicts(work)
        got = {name: (v[name]["even pictures"], v[name]["jumps"]) for name in cases}
        want = {"system": ("pass", "pass"), "system-most": ("pass", "pass"), "ours": ("FAIL", "FAIL"),
                "ours-quiet": ("FAIL", "pass"), "ours-beside": ("FAIL", "FAIL"), "ours-after": ("FAIL", "FAIL"),
                "over-jumps": ("pass", "FAIL"), "over-doubled": ("FAIL", "pass"), "no-miss": ("pass", "FAIL"),
                "no-miss-doubled": ("FAIL", "pass"), "elsewhere": ("pass", "FAIL")}
        for name in cases:
            check(got[name] == want[name], "%s (even pictures, jumps): %s, wanted %s" % (name, got[name], want[name]))
        said = {r["run"].split("\\")[0].split("/")[0]: {m: value for m, value, _, _ in r["rows"]}
                for r in json.loads((work / "pace.json").read_text(encoding="utf-8"))}
        check("4 missed (4 the system's), 1 doubled (1 the system's)" in said["system"]["even pictures"]
              and said["system"]["jumps"].startswith("4 (4 the system's), largest change 12.50 ms"),
              "the system's are reported: %s | %s" % (said["system"]["even pictures"], said["system"]["jumps"]))
        check(said["ours-after"]["jumps"].startswith("8 (6 the system's)"), "and counted apart: %s" % said["ours-after"]["jumps"])
        # The load windows' jumps the same way: the system's are not counted against main's readings, and are said.
        loads = pace.load_value(pace.windows_of(window(system=4, jumps=6) + "\n" + ZERO + "\n" + line() + "\n", from_start=True)[:1])
        check(loads[:2] == (0, 0) and "6 more jumps the system's" in loads[2], "the loads' system jumps: %s" % (loads,))
        loads = pace.load_value(pace.windows_of(window(ours=1, jumps=2) + "\n" + ZERO + "\n" + line() + "\n", from_start=True)[:1])
        check(loads[:2] == (1, 2), "a late frame of the game's in a load window counts: %s" % (loads,))
        # A device run keeps every jump: pace/tablet's rows are not changed.
        device = pace.windows_of(window(system=4, jumps=6) + "\n", from_start=True)
        check(pace.load_figures(device, True) == (0, 6), "a device's load jumps: %s" % (pace.load_figures(device, True),))


def main():
    failures = []

    def check(ok, what):
        if not ok:
            failures.append(what)

    # The windows: none before frame 0, and not the first after it.
    log = "\n".join([line(missed=9), "[    1.0] extension: harness: frame 0 is game frame 900", line(missed=8),
                     line(), line()])
    w = pace.windows_of(log)
    check(len(w) == 2 and all(x["missed"] == 0 for x in w), "windows: after frame 0, the first after it left out")
    c = pace.combine(w)
    check(c["pictures"] == 2400 and abs(c["steps_per_second"] - 1198 / (2 * 9.983333)) < 1e-9, "combined counts and rate")
    # A line with a field this reader does not know (cpu_us_per_step, the processor time per step: tools/measure reads it) is read
    # as before: the same windows and combined figures, and the field's own value in the window.
    zero = "[    1.0] extension: harness: frame 0 is game frame 900"
    with_cpu = pace.windows_of("\n".join([zero, line()] + [line() + " cpu_us_per_step=3350.5"] * 2))
    check(len(with_cpu) == 2 and with_cpu[0]["cpu_us_per_step"] == 3350.5 and pace.combine(with_cpu) == pace.combine(
        pace.windows_of("\n".join([zero, line(), line(), line()]))), "a [pace] line with cpu_us_per_step is read as one without it")

    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        zero = "extension: harness: frame 0 is game frame 900"
        good = [zero, line(), line(), line()]
        write_run(work, "good", good, ["GALAXY_MAX_FPS=120", "GALAXY_VSYNC_INTERVAL=1"])
        write_run(work, "missed", [zero, line(), line(missed=1, on_time=1197), line()],
                  ["GALAXY_MAX_FPS=120", "GALAXY_VSYNC_INTERVAL=1"])
        write_run(work, "smeared", [zero, line(), line(within=0.97), line()], ["GALAXY_MAX_FPS=120"])
        # Delay bound with in-between pictures: 16.67 + 8.33 + 4.0 = 29.0 ms.
        write_run(work, "slow", [zero, line(), line(delay=30000.0), line()], ["GALAXY_MAX_FPS=120"])
        write_run(work, "long", [zero, line(), line(longest=19000.0), line()], ["GALAXY_MAX_FPS=120"])
        write_run(work, "unreported", [zero, line(), line(displayed=600, missed=0), line(displayed=600)],
                  ["GALAXY_MAX_FPS=120"])
        write_run(work, "empty", [zero, line()], ["GALAXY_MAX_FPS=120"])
        # R-009: a boot window before frame 0 with 36 pictures of 1200 (a lead held high) fails from the start; the
        # boot's usual few short of the rate pass; 144 on 120 Hz asks 120.
        write_run(work, "held", [line(pictures=36, displayed=36), zero, line(), line(), line()],
                  ["GALAXY_MAX_FPS=120", "GALAXY_VSYNC_INTERVAL=1"])
        write_run(work, "boot", [line(pictures=1140, displayed=1140, missed=30), zero, line(), line(), line()],
                  ["GALAXY_MAX_FPS=144", "GALAXY_VSYNC_INTERVAL=1"])
        code = pace.digest(work)
        v = verdicts(work)
        check(code == 1, "a FAIL among the runs: exit 1")
        check(all(x == "pass" for k, x in judged(work)["good"].items() if not k.startswith("in-between") and k not in ("loads", "animation error")),
              "good: every row passes (a quarantined row by its own verdict)")
        check(all(v["good"][k].startswith("quarantined: report only") for k in (pace.COVERED_LEAD_ROW, pace.HELD_LOADS_ROW)),
              "good: G10.5's new rows are quarantined")
        check(v["good"]["animation error"] == "recorded", "good: the animation error is a report")
        check(v["good"]["loads"] == "recorded", "no reading of main's: the loads are recorded, not judged")
        check(v["missed"]["even pictures"] == "FAIL", "a missed refresh fails even pictures")
        check(v["smeared"]["animation error"] == "recorded" and v["smeared"]["jumps"] == "pass",
              "97% within 1 ms is reported (brief AD: the old figure refuses nothing); the jumps judge")
        check(v["slow"]["delay, in-between pictures on"] == "FAIL", "30 ms over a 29 ms bound fails")
        check(v["good"]["delay, in-between pictures on"] == "pass", "25 ms within 29 ms passes")
        check(v["long"]["long step"] == "FAIL", "a 19 ms step fails")
        check(v["unreported"]["even pictures"].startswith("not measured"), "half the pictures reported: not judged")
        check(v["empty"] == {"all": "FAIL"}, "a run with no measured window fails")
        shown = "pictures shown, from the start"
        check(v["held"][shown] == "FAIL", "36 pictures in a boot window fail from the start")
        check(v["held"]["even pictures"] == "pass", "the measured windows alone would have passed it")
        check(v["boot"][shown] == "pass" and v["good"][shown] == "pass", "95% of the rate in the boot window passes")

    # Bar 1: a miss whose present call came in time is the system's (reported, not refused); the game's fail. Bar 2: a jump fails.
    # A build before the jump count: not measured.
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        zero = "extension: harness: frame 0 is game frame 900"
        settings = ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]
        write_run(work, "system", [zero, line(), line(missed=2, system=2, on_time=1197), line()], settings)
        write_run(work, "game", [zero, line(), line(missed=2, system=1, on_time=1197), line()], settings)
        write_run(work, "jumped", [zero, line(), line(jumps=3, jump_max=4200.0), line()], settings)
        write_run(work, "old", [zero, old_line(), old_line(), old_line()], settings)
        pace.digest(work)
        v = verdicts(work)
        check(v["system"]["even pictures"] == "pass", "two misses, both the system's: even pictures pass")
        check(v["game"]["even pictures"] == "FAIL", "one of two misses the game's: even pictures fail")
        check(v["jumped"]["jumps"] == "FAIL" and v["system"]["jumps"] == "pass", "three jumps fail; none pass")
        check(v["old"]["jumps"].startswith("not measured"), "lines with no jumps: not measured, never a pass")
        runs = json.loads((work / "pace.json").read_text(encoding="utf-8"))
        jumped = [r for r in runs if r["run_key"] == "jumped/d3d12"]
        check(len(jumped) == 1 and any("4.20 ms" in value for m, value, _, _ in jumped[0]["rows"] if m == "jumps"),
              "the largest change in ms")

    # The loads (the windows before play): the live row a report (M-013), refused only above twice the most of the readings of the
    # renderer; kept by pace.py keep; G10.5's row beside it, HELD_LOADS_ROW, fails any miss or jump and is quarantined until it has
    # passed on main 5 times (M-015). A first run kept beside the deciding one (--again) is not read.
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        zero = "extension: harness: frame 0 is game frame 900"
        settings = ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]
        boot = [line(missed=5, system=1, jumps=2), zero, line(missed=1), line(), line()]  # loads: 4 + 1 game misses, 2 jumps
        main_work = root / "main"
        write_run(main_work, "pace-match-30", boot, settings)
        history = root / "pace-history.tsv"
        check(pace.digest(main_work, str(history)) == 0, "main's run: no FAIL with no history")
        check(pace.keep(main_work, str(history), "0123456789abc") == 0 and history.is_file(), "keep writes the history")
        kept = pace.read_history(str(history))
        check(kept == {"pace-match-30/d3d12": [{"commit": "012345678", "load_missed": 5.0, "load_jumps": 2.0}]},
              "the history holds main's load figures by run: %r" % kept)
        same, worse = root / "same", root / "worse"
        write_run(same, "pace-match-30", boot, settings)
        write_run(worse, "pace-match-30", [line(missed=7, jumps=2), zero, line(missed=1), line(), line()], settings)
        write_run(worse / pace.FIRST, "pace-match-30", [zero, line(), line(jumps=9), line()], settings)
        pace.digest(same, str(history))
        pace.digest(worse, str(history))
        check(verdicts(same)["pace-match-30"]["loads"] == "recorded", "as many load misses and jumps as main: recorded")
        check(verdicts(worse)["pace-match-30"]["loads"] == "recorded", "8 load misses against main's 5: recorded, a report")
        check(len(json.loads((worse / "pace.json").read_text(encoding="utf-8"))) == 1, "the first run (WORK/first) is not read")
        held = pace.HELD_LOADS_ROW
        check(judged(same)["pace-match-30"][held] == "FAIL", "G10.5's loads row: any load miss fails")
        check(verdicts(same)["pace-match-30"][held].startswith("quarantined: report only (0 of 5"),
              "G10.5's loads row is born in quarantine: %s" % verdicts(same)["pace-match-30"][held])
        live = root / "live"
        write_run(live, "pace-match-30", boot, settings)
        check(pace.digest(live, str(history), pace.reading_of(live_rows=(held,))) == 1 and verdicts(live)["pace-match-30"][held] == "FAIL",
              "with --live-row (a plant run) the held loads row refuses the load misses")
        cases = {
            "clean": [line(), zero, line(), line(), line()],
            "system": [line(missed=3, system=3), zero, line(), line(), line()],
            "one-miss": [line(missed=1), zero, line(), line(), line()],
            "one-jump": [line(jumps=1, jump_max=1500.0), zero, line(), line(), line()],
            "after-zero": [line(), zero, line(jumps=1, jump_max=1500.0), line(), line()],
            "old": [old_line(), zero, line(), line(), line()],
        }
        some = root / "some"
        for name, lines in cases.items():
            write_run(some, name, lines, settings)
        pace.digest(some, str(history))
        v = judged(some)
        check(v["clean"][held] == "pass" and v["system"][held] == "pass", "no game miss and no jump in the loads: pass (the system's misses beside)")
        check(v["one-miss"][held] == "FAIL" and v["one-jump"][held] == "FAIL", "one game miss or one jump in a load window: FAIL")
        check(v["after-zero"][held] == "FAIL", "a jump in the first window after frame 0 (a load's, the stage's start): FAIL")
        check(v["old"][held] == "FAIL", "a load window whose line carries no jumps cannot pass")

    # The loads row is a report until G10.5 (M-013, the planner's order of 11-27): it prints "recorded" and refuses only a gross break,
    # a count above twice the most of the renderer's readings since G10.1 landed, misses and jumps separately. The real figures:
    # Vulkan's load windows gave 6, 11, 24, 27 missed on identical code (G10.3 6, G10.1 11, G10.2 24, G10.4 27), Direct3D 12's 44 to 47.
    with tempfile.TemporaryDirectory() as tmp:
        root = pathlib.Path(tmp)
        zero = "extension: harness: frame 0 is game frame 900"
        settings = ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]
        history = root / "pace-history.tsv"
        check(pace.LOAD_GROSS == 2, "the gross break is twice the most")

        def keep_history(run, readings):
            rows = ["\t".join(pace.HISTORY_COLUMNS)] + ["\t".join(["2026-11-26 12:19:08", "7ca0d4e54", run, str(m), str(j), "2", "0", "0", "0"])
                                                      for m, j in readings]
            history.write_text("\n".join(rows) + "\n", encoding="utf-8")

        def loads_of(n, missed, jumps, readings, renderer="d3d12", seen=False):
            keep_history("pace-match-30/" + renderer, readings)
            work = root / ("run%d" % n)
            folder = work / "pace-match-30" / renderer
            folder.mkdir(parents=True)
            (folder / "run.log").write_text("\n".join([line(missed=missed, jumps=jumps), zero, line(), line(), line()]) + "\n", encoding="utf-8")
            (folder / "test.json").write_text(json.dumps({"name": "pace-match-30", "settings": settings}), encoding="utf-8")
            saved = dict(pace.LOAD_SEEN)
            try:
                if not seen:
                    pace.LOAD_SEEN.clear()
                code = pace.digest(work, str(history))
            finally:
                pace.LOAD_SEEN.clear()
                pace.LOAD_SEEN.update(saved)
            check(code == (1 if any(v == "FAIL" for v in verdicts(work)["pace-match-30"].values()) else 0),
                  "digest's exit status follows the FAIL rows")
            return verdicts(work)["pace-match-30"]["loads"]

        vk = [(6, 46), (11, 46), (24, 44), (27, 44)]
        check(loads_of(1, 54, 44, vk, "vulkan") == "recorded", "Vulkan, readings 6, 11, 24, 27: 54 missed (twice the most) is recorded")
        check(loads_of(2, 55, 44, vk, "vulkan") == "FAIL", "Vulkan: 55 missed, above twice the most: FAIL")
        check(loads_of(3, 22, 44, [(11, 46)], "vulkan") == "recorded" and loads_of(19, 23, 44, [(11, 46)], "vulkan") == "FAIL",
              "one reading of 11: 22 missed is recorded, 23 FAIL")
        check(loads_of(4, 27, 92, vk, "vulkan") == "recorded", "Vulkan: 92 jumps (twice the most, 46) is recorded")
        check(loads_of(5, 27, 93, vk, "vulkan") == "FAIL", "Vulkan: 93 jumps, above twice the most: FAIL")
        dx = [(44, 162), (46, 169), (47, 159)]
        check(loads_of(6, 94, 162, dx) == "recorded", "Direct3D 12, readings 44, 46, 47: 94 missed is recorded")
        check(loads_of(7, 95, 162, dx) == "FAIL", "Direct3D 12: 95 missed: FAIL")
        check(loads_of(8, 45, 338, dx) == "recorded" and loads_of(9, 45, 339, dx) == "FAIL", "Direct3D 12: 338 jumps recorded, 339 FAIL")
        check(loads_of(10, 5000, 5000, [], "d3d12") == "recorded", "no readings of the renderer: recorded, never refused")
        check(loads_of(11, 5000, 5000, [(3, 10)], "metal") == "FAIL", "a renderer's own readings count: 3 missed, 10 jumps: 5000 FAIL")
        check(loads_of(12, 30, 20, [(3, 10)], "metal") == "FAIL" and loads_of(13, 6, 20, [(3, 10)], "metal") == "recorded",
              "metal: 30 missed above 6 fails, 6 missed and 20 jumps (twice the most) is recorded")
        check(loads_of(14, 54, 44, [(6, 46)], "vulkan", seen=True) == "recorded" and loads_of(15, 55, 44, [(6, 46)], "vulkan", seen=True) == "FAIL",
              "the most seen before the history (LOAD_SEEN: Vulkan 27) counts when the history holds less")
        check(pace.LOAD_SEEN == {"vulkan": (27, 46), "d3d12": (47, 172)}, "LOAD_SEEN holds the most seen since G10.1: %r" % pace.LOAD_SEEN)
        check(loads_of(16, 94, 344, [(44, 162)], seen=True) == "recorded" and loads_of(17, 95, 344, [(44, 162)], seen=True) == "FAIL"
              and loads_of(18, 94, 345, [(44, 162)], seen=True) == "FAIL", "Direct3D 12 with the seen most (47 missed, 172 jumps): 94 and 344 pass, above FAIL")

    # The display lead in play (M-009, brief AD): a change of the lead in play is itself a jump. The real logs of G10.2's landing
    # (gate run 20261126-153832): Direct3D 12 stepped the lead 1->2 in the first play and 2->1 in the second, 88.55% and 89.94% of
    # the animation within 1 ms, delay p99 23.22 and 23.40 ms against 22.52. The old figure no longer refuses; the lead does.
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        zero = "extension: harness: frame 0 is game frame 900"
        settings = ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]
        up, down = "[display-lead] 1->2 refreshes at qpc 1", "[display-lead] 2->1 refreshes at qpc 2"
        smeared = line(within=0.8855, delay=23220.0, generated=1800, refresh=4.167)
        plain = line(generated=1800, refresh=4.167, delay=20000.0)
        wipe, destroyed, ready = ("context: star pointer mode -1 held under the wipe", "game: scene: [destroy Scene: Game]",
                                  "game: scene: [scene ready]")
        cases = {
            "still": [zero, plain, plain, plain],
            "up": [zero, plain, up, smeared, plain],
            "twice": [zero, plain, up, down, smeared, plain],
            "twiceup": [zero, plain, up, "[display-lead] 2->3 refreshes at qpc 3", smeared, plain],
            "down": [zero, plain, down, smeared, plain],
            "downup": [zero, plain, down, up, smeared, plain],
            "twodown": [zero, plain, down, "[display-lead] 3->2 refreshes at qpc 3", smeared, plain],
            "realdown": [zero, plain, "[display-lead] 2->1 refreshes at qpc 11247074565219", smeared, plain],
            "boot": [up, plain, zero, plain, plain, plain],
            "load": [zero, plain, wipe, destroyed, up, down, ready, plain, plain],
            "afterload": [zero, plain, wipe, destroyed, ready, up, smeared, plain],
        }
        for name, lines in cases.items():
            write_run(work, name, lines, settings)
        pace.digest(work)
        v = verdicts(work)
        lead = "display lead in play"
        check(v["still"].get(lead) == "pass", "no lead line: pass")
        check(v["up"].get(lead) == "lead moved", "one step up in play: filed 'lead moved', refused nothing: %s" % v["up"].get(lead))
        check(v["twice"].get(lead) == "FAIL", "a step up and a step down in play: FAIL")
        check(v["twiceup"].get(lead) == "FAIL", "two steps up in play: FAIL")
        # M-012: until G10.5 (no covered flag on the line yet) ONE lead change in a run, up or down, is filed "lead moved"; two fail.
        check(v["down"].get(lead) == "lead moved", "one step down in play: filed 'lead moved', refused nothing: %s" % v["down"].get(lead))
        check(v["realdown"].get(lead) == "lead moved", "the real Vulkan line of 20261126-233516 (2->1): filed 'lead moved': %s" % v["realdown"].get(lead))
        check(v["downup"].get(lead) == "FAIL", "a step down and a step up in play: FAIL")
        check(v["twodown"].get(lead) == "FAIL", "two steps down in play: FAIL")
        check(v["boot"].get(lead) == "pass", "a lead line before frame 0 (the boot) is not play's")
        check(v["load"].get(lead) == "pass", "lead changes between the wipe closing and the scene ready are a load's")
        check(v["afterload"].get(lead) == "lead moved", "a step after the scene ready is play's")
        for name in ("up", "twice", "down"):
            check(v[name]["animation error"] == "recorded" and v[name]["delay, in-between pictures on"] == "recorded",
                  "%s: the animation figure and the delay are reports when the lead moved in play" % name)
        check(v["still"]["delay, in-between pictures on"] == "pass", "no lead change: the delay is judged as before")
        # What stays refused: a delay over its bound with the lead still, a missed refresh, a jump, beside a moved lead.
        write_run(work, "slow-still", [zero, plain, line(delay=40000.0, generated=1800, refresh=4.167), plain], settings)
        write_run(work, "up-missed", [zero, plain, up, line(missed=1, on_time=1197, generated=1800, refresh=4.167), plain], settings)
        write_run(work, "up-jumped", [zero, plain, up, line(jumps=2, jump_max=3000.0, generated=1800, refresh=4.167), plain], settings)
        pace.digest(work)
        v = verdicts(work)
        check(v["slow-still"]["delay, in-between pictures on"] == "FAIL", "a delay over its bound with the lead still: FAIL")
        check(v["up-missed"]["even pictures"] == "FAIL" and v["up-missed"].get(lead) == "lead moved", "bar 1 still refuses beside a moved lead")
        check(v["up-jumped"]["jumps"] == "FAIL", "bar 2 still refuses beside a moved lead")
        runs = json.loads((work / "pace.json").read_text(encoding="utf-8"))
        got = {r["run_key"]: r.get("leads") for r in runs}
        check(got["up/d3d12"] == [{"before": 1, "after": 2, "load": False, "misses": 0.0}], "the lead and its window's misses are kept: %r" % got["up/d3d12"])
        check(got["load/d3d12"] == [{"before": 1, "after": 2, "load": True, "misses": 0.0}, {"before": 2, "after": 1, "load": True, "misses": 0.0}],
              "leads in a load are kept, marked: %r" % got["load/d3d12"])
        # G10.5's row beside it, COVERED_LEAD_ROW (born in quarantine, M-015): a step up counts only after repeated misses in its window;
        # every other change in play fails; the line's covered flag says whose a change is (1: a load's, 0: play's), and a line
        # without it is a load's between the wipe closing and the scene ready. The live row reads the lines as before.
        missed2 = line(missed=2, on_time=1198, generated=1800, refresh=4.167)
        write_run(work, "none-missed", [zero, plain, up, missed2, plain], settings)
        flagged = {
            "up0": [zero, plain, "[display-lead] 1->2 refreshes at qpc 1 covered=0", missed2, plain],
            "down0": [zero, plain, "[display-lead] 2->1 refreshes at qpc 2 covered=0", missed2, plain],
            "updown0": [zero, plain, "[display-lead] 1->2 refreshes at qpc 1 covered=0", missed2, plain,
                        "[display-lead] 2->1 refreshes at qpc 9 covered=0", plain],
            "downup0": [zero, plain, "[display-lead] 2->1 refreshes at qpc 1 covered=0", plain,
                        "[display-lead] 1->2 refreshes at qpc 9 covered=0", missed2, plain],
            "realdown1": [zero, plain, "[display-lead] 2->1 refreshes at qpc 11247074565219 covered=1", smeared, plain],
            "up1": [zero, plain, "[display-lead] 2->3 refreshes at qpc 4 covered=1", smeared, plain],
            "flag-in-load": [zero, plain, wipe, destroyed, "[display-lead] 2->1 refreshes at qpc 5 covered=0", ready, plain, plain],
        }
        for name, lines in flagged.items():
            write_run(work, name, lines, settings)
        pace.digest(work)
        v, said = judged(work), verdicts(work)
        covered = pace.COVERED_LEAD_ROW
        check(said["up"].get(covered, "").startswith("quarantined: report only (0 of 5"), "the covered lead row is born in quarantine")
        check(v["up"].get(covered) == "FAIL", "covered row: a step up with no misses fails")
        check(v["none-missed"].get(covered) == "lead moved", "covered row: a step up in a window of two missed refreshes is reported")
        check(v["twice"].get(covered) == "FAIL" and v["down"].get(covered) == "FAIL" and v["still"].get(covered) == "pass",
              "covered row: steps down and a second step fail")
        check(v["load"].get(covered) == "pass" and v["boot"].get(covered) == "pass", "covered row: lines without the flag in a load or the boot")
        check(v["up0"].get(covered) == "lead moved" and v["down0"].get(covered) == "FAIL", "covered=0: play's, judged")
        check(v["updown0"].get(covered) == "lead moved" and v["downup0"].get(covered) == "FAIL",
              "covered row: the clean spell's step down after a step up is reported (G10.5m), a step down before it fails")
        check(v["realdown1"].get(covered) == "pass" and v["up1"].get(covered) == "pass",
              "covered=1: a load's, outside the load lines too (the real Vulkan 2->1 line with the flag)")
        check(v["flag-in-load"].get(covered) == "FAIL" and v["flag-in-load"].get(lead) == "pass",
              "covered=0 between the wipe and the scene ready: play's for the covered row, a load's for the live row")
        check(v["realdown1"].get(lead) == "lead moved", "the live row reads the flagged line as before: one change filed")
        runs = json.loads((work / "pace.json").read_text(encoding="utf-8"))
        got = {r["run_key"]: r.get("covered_leads") for r in runs}
        check(got["realdown1/d3d12"][0]["load"] is True and got["flag-in-load/d3d12"][0]["load"] is False, "the flag marks the lead's owner")

    # What the platform offers (G10.3): a device run prints the game's [platform] lines in its header and holds one line of each kind
    # with a value, the frame timeline's at the run's own rate; a line missing, a "not supported" with no reason, or a frame timeline
    # of another rate only is a FAIL of the row. A PC run has no such row.
    offers = ["[platform] hint-features: not supported (the system has no APerformanceHint_isFeatureSupported, API 36)",
              "[platform] hint-calls: present: APerformanceHint_setThreads; absent: APerformanceHint_isFeatureSupported",
              "[platform] frame-timeline: 120.0 Hz: expected present less frame time 2.00 refreshes (2.00 to 2.00 over 32 callbacks; "
              "preferred timeline 1 of 3)",
              "[platform] game-mode: standard; sustained performance: not supported",
              "[platform] thermal-thresholds: light=0.700 moderate=0.850 severe=1.000",
              "[platform] vulkan-images: surface minimum 4, maximum 64; asked 5, made 5 (PRESENT_MODE_FIFO)"]
    with tempfile.TemporaryDirectory() as tmp:
        work = pathlib.Path(tmp)
        zero = "extension: harness: frame 0 is game frame 900"
        settings = ["GALAXY_MAX_FPS=120", "GALAXY_VSYNC_INTERVAL=1"]

        def device_run(name, lines):
            write_run(work, name, lines + [zero, line(), line(), line()], settings)
            (work / name / "d3d12" / "exit-info.txt").write_text("exit 0\n", encoding="utf-8")

        device_run("all", offers + offers[2:3])  # a line written again is printed once
        device_run("nothermal", [o for o in offers if "thermal-thresholds" not in o])
        device_run("noreason", offers[1:] + ["[platform] hint-features: not supported"])
        device_run("otherrate", [o.replace("120.0 Hz", "60.0 Hz") for o in offers])
        device_run("unsupported", [o for o in offers if "frame-timeline" not in o] +
                   ["[platform] frame-timeline: not supported (the system has no AChoreographer_postVsyncCallback with its frame "
                    "timelines, API 33)"])
        write_run(work, "pc", offers + [zero, line(), line(), line()], settings)
        printed = io.StringIO()
        with contextlib.redirect_stdout(printed):
            pace.digest(work)
        blocks = {}
        for text in printed.getvalue().splitlines():
            if not text.startswith("  "):
                blocks[text.split("\\")[0].split("/")[0]] = current = []
            else:
                current.append(text)
        v = verdicts(work)
        row = pace.PLATFORM_ROW
        check(v["all"].get(row) == "pass", "every line, the frame timeline at 120 Hz: pass (%s)" % v["all"].get(row))
        check(v["nothermal"].get(row) == "FAIL", "the thermal thresholds' line missing: FAIL")
        check(v["noreason"].get(row) == "FAIL", "'not supported' with no reason is no value: FAIL")
        check(v["otherrate"].get(row) == "FAIL", "a frame timeline at 60 Hz only, in a run at 120 Hz: FAIL")
        check(v["unsupported"].get(row) == "pass", "a frame timeline not supported, with its reason: pass")
        check(row not in v["pc"], "a PC run has no row of what the platform offers")
        runs = {r["run_key"]: r for r in json.loads((work / "pace.json").read_text(encoding="utf-8"))}
        missing = [value for m, value, _, _ in runs["nothermal/d3d12"]["rows"] if m == row]
        check(missing == ["4 of 5; missing: thermal-thresholds"], "the row names the missing kind: %s" % missing)
        header = [p for p in blocks.get("all", []) if p.startswith("  platform ")]
        check(header == ["  platform " + o[len("[platform] "):] for o in offers],
              "the header prints the run's lines in their order, a line written again once: %s" % header)
        check(len([p for p in blocks.get("pc", []) if p.startswith("  platform ")]) == len(offers), "a PC run's header prints its lines too")

    # The gate's suite: one test, the match cut to 30 s of play, shown, at the display's rate with VSync on.
    tree = pathlib.Path(__file__).resolve().parents[3]
    suite = json.loads((tree / "tests/pace/gate.json").read_text(encoding="utf-8"))
    match = json.loads((tree / "tests/pace/match/test.json").read_text(encoding="utf-8"))
    cut = json.loads((tree / "tests/pace" / suite["tests"][0] / "test.json").read_text(encoding="utf-8"))
    check(suite["tests"] == ["match-30"], "tests/pace/gate.json plays match-30 alone")
    check(cut["visible"] is True and cut["time"] == "real" and cut["settings"] == match["settings"] and cut["stage"] == match["stage"],
          "match-30 is the match: shown, real time, its settings and stage")
    check(cut["steps"][-1] == {"at": 1800, "end": True} and cut["steps"][:-1] == [s for s in match["steps"] if s["at"] < 1800],
          "match-30 is the match's steps up to 30 s after frame 0")

    # The harness reads a list of tests only from a file named suite.json: pace.py turns another list into runs it reads (the landing
    # of 11-26 09:51 gave it tests/pace/gate.json, read as a test folder). A list that cannot be played stops pace.py at once.
    pace_dir = tree / "tests" / "pace"
    check(pace.harness_calls(str(pace_dir / "gate.json")) == [[str(pace_dir / "match-30")]], "gate.json: match-30 from its own folder")
    check(pace.harness_calls(str(pace_dir / "tablet.json")) == [[str(pace_dir / "suite.json"), "--test", "rate-60", "--test", "rate-120"]],
          "tablet.json: one run of suite.json with --test for its two tests")
    check(pace.harness_calls(str(pace_dir / "short.json")) == [[str(pace_dir / "suite.json"), "--test", "rate-120"]], "short.json")
    check(pace.harness_calls(str(pace_dir / "suite.json")) == [[str(pace_dir / "suite.json")]], "suite.json as it is")
    check(pace.harness_calls(str(pace_dir / "match")) == [[str(pace_dir / "match")]], "a test folder as it is")
    with tempfile.TemporaryDirectory() as tmp:
        bad = pathlib.Path(tmp)
        (bad / "list.json").write_text(json.dumps({"harness": 1, "tests": ["nowhere"]}), encoding="utf-8")
        (bad / "odd.json").write_text(json.dumps({"tests": "match"}), encoding="utf-8")
        for name, what in (("list.json", "no test.json"), ("odd.json", "a list of tests is"), ("gone.json", "is not a test folder")):
            try:
                pace.harness_calls(str(bad / name))
                check(False, "%s: refused" % name)
            except SystemExit as said:
                check(what in str(said), "%s: %s" % (name, said))

    # pace.py run: the harness gets a run lock of its own for each run (it refuses a run without one: "give --lock or
    # LUMA_TEST_LOCK"), the run played again another. A machine still busy after the quiet wait plays nothing more: the
    # renderers are named in pace-run.json, the exit is NOT_QUIET (the machine's), and a FAIL that was played stays a FAIL.
    def run_args(work, **k):
        a = dict(bin="B", work=str(work), suite=str(tree / "tests/pace/gate.json"), renderers="d3d12,vulkan", device="", apk="", diagnostics="", paks="",
                 lock=str(work.parent / "measure.lock"), lock_wait=0.0, quiet_minutes=None, history="", again=False)
        a.update(k)
        return types.SimpleNamespace(**a)

    def fake_harness(commands, failing=()):
        def run(command, env=None, check=False):
            commands.append(command)
            folder = pathlib.Path(command[command.index("--work") + 1])
            bad = folder.name in failing and not any(c[command.index("--work") + 1] == str(folder) for c in commands[:-1])
            run_folder = folder / "match-30" / folder.name
            run_folder.mkdir(parents=True)
            (run_folder / "run.log").write_text("\n".join(["extension: harness: frame 0 is game frame 900", line(),
                                                           line(jumps=3 if bad else 0), line()]) + "\n", encoding="utf-8")
            (run_folder / "test.json").write_text(json.dumps({"settings": ["GALAXY_MAX_FPS=0", "GALAXY_VSYNC_INTERVAL=1"]}),
                                                  encoding="utf-8")
            return types.SimpleNamespace(returncode=0)
        return types.SimpleNamespace(run=run)

    saved = (pace.subprocess, pace.machine_quiet)
    try:
        with tempfile.TemporaryDirectory() as tmp:
            work = pathlib.Path(tmp) / "w"
            commands = []
            pace.subprocess = fake_harness(commands, failing=("vulkan",))
            code = pace.run(run_args(work, again=True))
            locks = [c[c.index("--lock") + 1] if "--lock" in c else None for c in commands]
            check(code == 0 and len(commands) == 4, "d3d12 once, vulkan three times (a FAIL, played twice more): exit %d, %d runs" % (
                code, len(commands)))
            check(locks == [str(work / "harness-d3d12.lock"), str(work / "harness-vulkan.lock"), str(work / "harness-vulkan-again.lock"),
                            str(work / "harness-vulkan-again2.lock")],
                  "each run has its own harness lock in WORK: %s" % locks)
            check(not pathlib.Path(tmp, "measure.lock").exists(), "the measurement lock is given back")

            looks = []
            pace.machine_quiet = lambda minutes: looks.append(minutes) or (False, "still busy after 30 minutes: Nebula.exe (pid 9)")
            busy_work, commands = pathlib.Path(tmp) / "busy", []
            pace.subprocess = fake_harness(commands)
            code = pace.run(run_args(busy_work, quiet_minutes=30.0, again=True))
            said = json.loads((busy_work / "pace-run.json").read_text(encoding="utf-8"))
            check(code == pace.NOT_QUIET and commands == [] and looks == [30.0],
                  "a busy machine: nothing played, one wait, exit NOT_QUIET (exit %d, %d runs, waits %s)" % (code, len(commands), looks))
            check(sorted(said["not_quiet"]) == ["d3d12", "vulkan"] and said["harness_exit"] == {"d3d12": None, "vulkan": None},
                  "pace-run.json names both renderers as not played: %s" % said)

            answers = iter([(True, ""), (False, "still busy after 30 minutes: Nebula.exe (pid 9)")])
            pace.machine_quiet = lambda minutes: next(answers)
            fail_work, commands = pathlib.Path(tmp) / "fail", []
            pace.subprocess = fake_harness(commands, failing=("d3d12",))
            code = pace.run(run_args(fail_work, quiet_minutes=30.0))
            said = json.loads((fail_work / "pace-run.json").read_text(encoding="utf-8"))
            check(code == 1 and len(commands) == 1 and list(said["not_quiet"]) == ["vulkan"],
                  "d3d12 played on a quiet machine with a FAIL, vulkan not played: exit 1 (exit %d, %d runs, %s)" % (
                      code, len(commands), said))
    finally:
        pace.subprocess, pace.machine_quiet = saved

    # G10.4m: the rows of the stored baseline refuse by rate (BASELINE_REFUSES), and a device run prints what the screen showed.
    ft = pace.frametimeline
    check(sorted(pace.BASELINE_REFUSES) == ["120", "60"] and pace.BASELINE_REFUSES["60"] == ()
          and pace.BASELINE_REFUSES["120"] == ("refreshes_mean",)
          and all(row in ft.ROWS for rows in pace.BASELINE_REFUSES.values() for row in rows),
          "the shipped rows of the baseline: at 120 Hz the mean refreshes and the jumps, at 60 Hz none: %s" % (pace.BASELINE_REFUSES,))
    stored = {"method": "latency", "start": "step", "rates": {
        "120": {"bounds": {"late_share": 0.2, "refreshes_mean": 4.2, "jumps_per_minute": 160.0, "events_per_minute": 557.0}},
        "60": {"bounds": {"late_share": 0.0, "refreshes_mean": 3.07, "jumps_per_minute": 0.0, "events_per_minute": 5.3}}}}

    def device_rows(hz, late, mean, events, jumps):
        report = {"method": "latency", "start": "step", "refresh_ms": 1000.0 / hz, "frames": 100, "refresh_frames": 100, "misses": 0,
                  "refreshes": {b: 0 for b in ft.BINS}, "causes": {c: 0 for c in ft.CAUSES}, "buffer_stuffing": 0, "gpu_frames": 0,
                  "late_share": late, "three_refresh_share": 0.9, "unnamed_share": late, "refreshes_mean": mean, "notes": [],
                  "shown": {"pairs": 90, "repeated": 5, "skipped": 1, "shifted": 0, "events_per_minute": events, "jumps_per_minute": jumps}}
        return {m: (v, verdict) for m, v, _t, verdict in pace.frametimeline_rows({"frametimeline": report, "present_timing": None}, stored, "base.json")}
    clean = device_rows(120, 0.1, 4.0, 300.0, 100.0)
    check(clean[pace.BASELINE_ROW][1] == "pass" and pace.SCREEN_ROW in clean and clean[pace.SCREEN_ROW][1] == "recorded",
          "a clean 120 Hz run: the baseline row passes, the screen row is printed: %s" % (clean[pace.BASELINE_ROW],))
    sleepy = device_rows(120, 0.1, 4.8, 1200.0, 450.0)
    check(sleepy[pace.BASELINE_ROW][1] == "FAIL" and "refusing: refreshes_mean, jumps_per_minute" in sleepy[pace.BASELINE_ROW][0],
          "the sleep's run at 120 Hz (mean refreshes 4.8, 450 jumps a minute): refused by those rows only: %s" % (sleepy[pace.BASELINE_ROW],))
    noisy = device_rows(120, 0.1, 4.0, 420.0, 186.0)  # the clean tablet's 185.6 jumps a minute: beyond the bound 160, a report until G10.5
    check(noisy[pace.BASELINE_ROW][1] == "recorded" and "a report: jumps_per_minute" in noisy[pace.BASELINE_ROW][0],
          "a clean 120 Hz run with 186 jumps a minute: a report, not refused: %s" % (noisy[pace.BASELINE_ROW],))
    sleepy60 = device_rows(60, 0.003, 3.1, 25.0, 6.0)
    check(sleepy60[pace.BASELINE_ROW][1] == "recorded" and "a report: late_share, refreshes_mean, events_per_minute, jumps_per_minute" in sleepy60[pace.BASELINE_ROW][0],
          "the same run at 60 Hz: beyond its bounds and a report, nothing refused: %s" % (sleepy60[pace.BASELINE_ROW],))

    # G10.5's row beside it, HELD_BASELINE_ROW (born in quarantine, M-015; the live row above and BASELINE_GROSS stay until it is live):
    # at 120 and 60 Hz the mean refreshes and the jumps a minute refuse by their bounds, and at 60 Hz the jumps are held to 0
    # (BASELINE_HELD) whatever the stored bound. It refuses the planted sleep at 60 Hz (by the jumps) and the depth plant (by the mean
    # refreshes). The 0 jumps at 120 Hz is the owner's bar, a row of its own (G10.5m).
    held = pace.HELD_BASELINE_ROW
    check(pace.HELD_BASELINE_REFUSES == {"120": ("refreshes_mean", "jumps_per_minute"), "60": ("refreshes_mean", "jumps_per_minute")}
          and all(row in ft.ROWS for rows in pace.HELD_BASELINE_REFUSES.values() for row in rows)
          and pace.BASELINE_HELD == {"60": {"jumps_per_minute": 0.0}},
          "the held row: the mean refreshes and the jumps at both rates, the jumps held to 0 at 60 Hz: %s" % (pace.HELD_BASELINE_REFUSES,))
    check(clean[held][1] == "pass" and "(bound 160.0)" in clean[held][0],
          "the clean 120 Hz run with 100 jumps a minute: within the stored 160, the held row passes: %s" % (clean[held],))
    over = device_rows(120, 0.1, 4.0, 300.0, 170.0)
    check(over[held][1] == "FAIL" and "refusing: jumps_per_minute" in over[held][0] and over[pace.BASELINE_ROW][1] == "recorded",
          "170 jumps a minute at 120 Hz against the stored 160: refused by the held row, a report in the live one: %s" % (over[held],))
    one = device_rows(60, 0.0, 3.0, 5.0, 0.5)  # one jump in a two-minute run
    check(one[held][1] == "FAIL" and "(bound 0.0)" in one[held][0], "one jump in a run at 60 Hz: refused by the held 0: %s" % (one[held],))
    # The owner's bars (G10.5m): a row for each rate, judged from the renderer's depth report at 60 Hz and the screen's jumps at 120.
    def owed(hz, depth=None, jumps=None):
        run = {"depth": depth, "frametimeline": {"refreshes_mean": 2.15, "shown": {} if jumps is None else {"jumps_per_minute": jumps}}}
        return pace.owner_row(run, 1000.0 / hz)
    check(owed(60, (0, 0, 0.0))[::3] == (pace.OWNER_60_ROW, "pass") and owed(60, (1, 4, 50.0))[3] == "FAIL"
          and "50.0 s above two steps, mean 2.15 refreshes" in owed(60, (1, 4, 50.0))[1] and owed(60)[3].startswith("not measured"),
          "the owner's 60 Hz bar: no second above two steps")
    check(owed(120, jumps=0.0)[::3] == (pace.OWNER_120_ROW, "pass") and owed(120, jumps=0.75)[3] == "FAIL"
          and owed(120)[3].startswith("not measured"), "the owner's 120 Hz bar: no jump on the screen")
    check(owed(90, (0, 0, 0.0), 0.0) is None and pace.owner_row({}, 0.0) is None, "no owner's bar at another rate")
    check(sleepy60[held][1] == "FAIL" and "refusing: refreshes_mean, jumps_per_minute" in sleepy60[held][0]
          and "late_share" not in sleepy60[held][0].split("refusing:")[1],
          "the sleep's run at 60 Hz: refused by the held row (the late share beyond its bound refuses nothing): %s" % (sleepy60[held],))
    depth60 = device_rows(60, 0.0, 3.6, 5.0, 0.0)  # the depth plant: every picture a refresh later
    check(depth60[held][1] == "FAIL" and "refusing: refreshes_mean" in depth60[held][0] and depth60[pace.BASELINE_ROW][1] == "recorded",
          "a run at 60 Hz one refresh deeper (mean 3.6 against 3.07): refused by the held row, a report in the live one: %s" % (depth60[held],))
    late60 = device_rows(60, 0.003, 3.0, 25.0, 0.0)
    check(late60[held][1] == "recorded" and "a report: late_share, events_per_minute" in late60[held][0],
          "at 60 Hz the late share and the events beyond their bounds, no jump: a report: %s" % (late60[held],))
    gross = device_rows(120, 0.1, 4.0, 420.0, 300.0)
    check(gross[pace.BASELINE_ROW][1] == "FAIL" and gross[held][1] == "FAIL", "300 jumps a minute: both rows refuse")
    # The renderer's depth report (renderer_vk.cpp, G10.5): summed after frame 0 and recorded.
    depth_log = "\n".join(["[present-timing] 120 frames: x; depth: steps in play 0, late after a mode change or stage load 3, seconds above two steps 0.0",
                           "extension: harness: frame 0 is game frame 900",
                           "[present-timing] 1200 frames: x; depth: steps in play 1, late after a mode change or stage load 2, seconds above two steps 0.0",
                           "[present-timing] 1200 frames: x; depth: steps in play 0, late after a mode change or stage load 0, seconds above two steps 2.5"])
    check(pace.depth_of(depth_log) == (1, 2, 2.5), "the depth figures after frame 0 are summed: %r" % (pace.depth_of(depth_log),))
    check(pace.depth_of("[present-timing] 1 frames: 0 late") is None and pace.depth_row(None)[3].startswith("not measured"),
          "no depth report: not measured")
    check(pace.depth_row((1, 2, 2.5))[3] == "recorded", "the depth row is a report")
    # No picture held over a second (11-29, T-001): the game's own present times, every window from the start; a planted
    # 1.2 s hold in a load's window refuses, 117 ms passes, no lines is not measured.
    held_log = "\n".join(["[present-timing] 1167 frames: x; actual-hz 116.60, interval-max 16.67 ms, duplicate-times 0",
                          "extension: harness: frame 0 is game frame 900",
                          "[present-timing] 1070 frames: x; actual-hz 107.18, interval-max 116.67 ms, duplicate-times 0"])
    check(pace.interval_max_of(held_log) == 116.67 and pace.stall_row(116.67)[3] == "pass", "117 ms on the screen passes")
    planted = held_log.replace("interval-max 16.67 ms", "interval-max 1200.00 ms")
    check(pace.interval_max_of(planted) == 1200.0 and pace.stall_row(pace.interval_max_of(planted))[3] == "FAIL",
          "a picture held 1.2 s, in the boot's window too, refuses")
    check(pace.interval_max_of("[present-timing] 1 frames: 0 late") is None and pace.stall_row(None)[3].startswith("not measured"),
          "no present times: not measured")

    lock_cases(check)
    median_cases(check)
    system_cases(check)

    if failures:
        print("pace_test.py: FAILED:\n  " + "\n  ".join(failures))
        return 1
    print("pace_test.py: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
