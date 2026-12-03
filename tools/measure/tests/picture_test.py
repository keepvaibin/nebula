"""picture_test.py: the tablet's render thread is judged per picture drawn (mend M-026), with planted run folders and a fake
tablet: no game, no machine. Since the game draws more in-between pictures per game step on purpose, the processor time per
step rises while each picture costs the same.

python -X utf8 -I tools/measure/tests/picture_test.py

  figures                 pictures_per_step and cpu_render_picture_ms from the [pace] lines (the median over the windows)
  history                 a tablet line keeps both beside the history; the history's own columns and width are as before, so a
                          reader from before the mend still reads every line; a PC line keeps neither
  keep                    a landing's pending file carries both into the history
  before five runs        fewer than five trusted runs per picture: judged per step, per picture shown
  from five runs          more pictures at the same cost each: holds; a dearer picture: worse, also when the step's total is not
  counting                outlier, worse and retired runs do not count; a restart of the baseline goes back to per step
  no figure               a run without the pictures' count is judged per step
  PC                      a PC run is judged per step however many lines there are
  the whole measure       five landings kept, then more pictures pass and a dearer picture is WORSE (measured twice)
  the gate's words        pictures per step and render time per picture stand beside the totals
Exit 0 when every case holds.
"""
import argparse
import contextlib
import io
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parent / "gate"))
import band  # noqa: E402
import measure as m  # noqa: E402

failures = []
checks = [0]
PICTURE = "cpu_render_picture_ms"


def check(ok, what):
    checks[0] += 1
    if not ok:
        failures.append(what)


def log_text(pictures=900, render_us=3000, extra_windows=()):
    """A run.log: windows of 600 steps with `pictures` pictures each and `render_us` of the render thread's time a step."""
    line = ("[pace] seconds=10 steps=600 pictures=%d refresh_ms=8.333 missed=0 step_work_max_us=5000 render_avg_us=1000 "
            "cpu_work_us_per_step=7000.0 cpu_game_us_per_step=3000.0 cpu_render_us_per_step=%.1f\n")
    windows = [(pictures, render_us)] * 4 + list(extra_windows)
    return ('[gpu] adapter="Tablet card" vram-mb=1\n[Renderer] internal resolution 1280x720 -> 2800x1752\n'
            "harness: frame 0 is game frame 10\n" + "".join(line % w for w in windows))


def plant(folder, **what):
    folder.mkdir(parents=True)
    (folder / "run.log").write_text(log_text(**what), encoding="utf-8")
    (folder / "test.json").write_text(json.dumps({"name": "measure-route", "stage": {"name": "S", "scenario": 1}}),
                                      encoding="utf-8")
    return folder


def temp():
    return pathlib.Path(tempfile.mkdtemp())


CONTEXT = {"computer": "SERIAL", "gpu": "Tablet card", "scene": "S:1", "size": "2800x1752"}
COUNT = [0]


def run_row(device="tablet", **what):
    """(figures, history row) of a planted run."""
    COUNT[0] += 1
    folder = plant(temp() / ("run%d" % COUNT[0]), **what)
    f = m.figures(folder)
    return f, m.history_row(f, "%09d" % COUNT[0], device, "vulkan", "120", folder, context=CONTEXT)


def history_of(n, device="tablet", marks="trusted", **what):
    """A history file of n lines of one build, every figure marked `marks`."""
    path = temp() / "measure-history.tsv"
    for _ in range(n):
        f, row = run_row(device, **what)
        row["marks"] = band.format_marks({k: marks for k in f})
        band.add_row(path, row)
    return path


def judged(history, device="tablet", **what):
    f, row = run_row(device, **what)
    return {v["figure"]: v for v in m.judge_figures(row, f, band.read_history(history))}


def worse(verdicts):
    return sorted(n for n, v in verdicts.items() if v["verdict"] == "worse")


# figures: 900 pictures in 600 steps, 3 ms a step: 1.5 pictures a step, 2 ms a picture.
f, row = run_row()
check(abs(f.get("pictures_per_step", 0) - 1.5) < 1e-9, "pictures per step: %s" % f.get("pictures_per_step"))
check(abs(f.get(PICTURE, 0) - 2.0) < 1e-9, "render time a picture: %s" % f.get(PICTURE))
f, row = run_row(extra_windows=[(1200, 6000)])
check(abs(f.get(PICTURE, 0) - 2.0) < 1e-9, "the median over the windows: one dear window does not move it: %s" % f.get(PICTURE))
f, row = run_row(pictures=0)
check(PICTURE not in f, "no picture counted: no figure, never 0: %s" % f.get(PICTURE))

# history: beside the history file, the file itself as before.
history = history_of(2)
rows = band.read_history(history)
check([r.get(PICTURE) for r in rows] == ["2.000", "2.000"] and rows[0].get("pictures_per_step") == "1.500",
      "a tablet line keeps both: %s" % [(r.get(PICTURE), r.get("pictures_per_step")) for r in rows])
lines = history.read_text(encoding="utf-8").splitlines()
check(lines[0] == "\t".join(band.COLUMNS) and all(len(l.split("\t")) == len(band.COLUMNS) for l in lines) and len(lines) == 3,
      "the history's columns and width are as before: %s" % lines[:1])
check(not set(band.PICTURE_VALUES) & set(band.COLUMNS), "the picture values are no columns of the history file")
pc = history_of(2, "pc")
check([r.get(PICTURE) for r in band.read_history(pc)] == [None, None] and sorted(p.name for p in pc.parent.iterdir()) ==
      ["measure-history.tsv"], "a PC line keeps neither: %s" % sorted(p.name for p in pc.parent.iterdir()))
band.write_all(history, band.read_history(history))
check([r.get(PICTURE) for r in band.read_history(history)] == ["2.000", "2.000"], "a rewrite of the history keeps both")

# keep: a landing's pending lines.
pending = history_of(1, render_us=3300)
kept_into = history_of(1)
added, already = band.keep(pending, kept_into)
check(added == 1 and [r.get(PICTURE) for r in band.read_history(kept_into)] == ["2.000", "2.200"],
      "keep carries both: %d %s" % (added, [r.get(PICTURE) for r in band.read_history(kept_into)]))
added, already = band.keep(pending, kept_into)
check(added == 0 and already == 1 and len(band.read_history(kept_into)) == 2, "kept once only: %d %d" % (added, already))

# before five runs: per step. 4 trusted runs per picture and one older line without any (what the live history holds).
four = history_of(4)
lines = band.read_history(history_of(1))
old = {c: lines[0][c] for c in band.COLUMNS}
old["marks"] = ";".join(p for p in old["marks"].split(";") if "picture" not in p)
band.add_row(four, old)
v = judged(four, pictures=1200, render_us=4000)
check(v["cpu_render_ms"]["judged"] is True and v["cpu_render_ms"]["verdict"] == "worse" and v.get(PICTURE, {}).get("judged") is False
      and v.get(PICTURE, {}).get("verdict") == "not judged", "four runs per picture: still per step: %s %s" % (
          v["cpu_render_ms"]["verdict"], v.get(PICTURE)))

# from five runs: per picture. More pictures at the same cost each (the per-step judge refused this).
five = history_of(5)
v = judged(five, pictures=1200, render_us=4000)
check(v["cpu_render_ms"]["judged"] is False and v["cpu_render_ms"]["verdict"] == "not judged" and v["cpu_render_ms"]["anchor"] is None
      and v["cpu_render_ms"]["value"] == 4.0 and v.get(PICTURE, {}).get("judged") is True and
      v.get(PICTURE, {}).get("verdict") == "holds" and "cpu_render_ms" not in worse(v) and PICTURE not in worse(v),
      "more pictures, the same cost each: holds: %s %s" % (v["cpu_render_ms"], v.get(PICTURE)))
v = judged(five, pictures=900, render_us=3750)
check(worse(v) == [PICTURE], "a dearer picture: worse per picture: %s" % worse(v))
v = judged(five, pictures=720, render_us=3000)
check(worse(v) == [PICTURE] and v["cpu_render_ms"]["value"] == 3.0,
      "a dearer picture with the step's total unchanged (fewer pictures): worse: %s" % worse(v))
check(v["cpu_work_ms"]["judged"] is True and v["cpu_game_ms"]["judged"] is True and v["render_ms"]["judged"] is True,
      "the other figures are judged as before")
v = judged(history_of(5), pictures=900, render_us=3000)
check(v.get("pictures_per_step", {}).get("judged") is False and v.get("pictures_per_step", {}).get("value") == 1.5,
      "pictures per step is shown, never judged: %s" % v.get("pictures_per_step"))
v = judged(history_of(5), pictures=900, render_us=3750)
check(v.get(PICTURE, {}).get("median") == 2.0 and abs(v.get(PICTURE, {}).get("band", 0) - 0.1) < 1e-9,
      "the band is the other figures' rule (5 %% of the median here): %s" % v.get(PICTURE))

# counting: only trusted runs, and a restart of the baseline starts the count again.
for mark in ("outlier", "worse", "retired"):
    path = history_of(4)
    f, row = run_row()
    row["marks"] = band.format_marks({k: mark for k in f})
    band.add_row(path, row)
    v = judged(path, pictures=1200, render_us=4000)
    check(v["cpu_render_ms"]["judged"] is True and v.get(PICTURE, {}).get("judged") is False, "a %s run does not count" % mark)
restarted = history_of(5)
last = band.read_history(restarted)[-1]["commit"]
band.accept(restarted, last)
v = judged(restarted, pictures=1200, render_us=4000)
check(v["cpu_render_ms"]["judged"] is True and v.get(PICTURE, {}).get("judged") is False,
      "after a restart of the baseline: per step again until five runs: %s" % v.get(PICTURE))

# no figure: a run whose lines count no picture is judged per step.
v = judged(history_of(5), pictures=0, render_us=4000)
check(v["cpu_render_ms"]["judged"] is True and v["cpu_render_ms"]["verdict"] == "worse" and
      v.get(PICTURE, {}).get("judged") is False and v.get(PICTURE, {}).get("verdict") == "not measured",
      "no pictures counted: per step: %s %s" % (v["cpu_render_ms"]["verdict"], v.get(PICTURE)))

# PC: never per picture.
v = judged(history_of(6, "pc"), "pc", pictures=1200, render_us=4000)
check(v["cpu_render_ms"]["judged"] is True and v["cpu_render_ms"]["verdict"] == "worse" and PICTURE not in v,
      "a PC run is judged per step: %s" % v.get(PICTURE))
check(PICTURE not in band.JUDGED and PICTURE not in band.PAIR_LEAST, "the pair is as before")


# The whole measure, through the tablet's runner, with pending files kept as the gate keeps them.
class Tablet:
    def answers(self):
        return True

    def shell(self, command):
        return 0, "0\n"


class Gate:
    def take_device_lock_wait(self, path, who, minutes):
        pathlib.Path(path).mkdir()
        return None


def measure(history, commit, **what):
    def harness(command, env=None, check=False):
        if "prepare" not in command and "remove" not in command:
            plant(pathlib.Path(command[command.index("--work") + 1]) / "runs" / "measure-route" / "vulkan", **what)
        return type("D", (), {"returncode": 0})()
    work = temp()
    args = argparse.Namespace(runs="tablet", bin="B", android_bin="AB", apk="T.apk", pak="G.pak", device="SERIAL",
                              device_lock=str(temp() / "tablet.lock"), device_wait=1.0, paks="", commit=commit,
                              history=str(history), pending=str(work / "measure-tablet.tsv"))
    with contextlib.redirect_stdout(io.StringIO()) as out:
        code, said = m.measure_runs(args, work, harness, Tablet(), Gate(), None)
    result = json.loads((work / "result.json").read_text(encoding="utf-8"))
    if code == 0:
        with contextlib.redirect_stdout(io.StringIO()):
            m.keep_command(argparse.Namespace(pending_file=args.pending, history=str(history)))
    return code, said, result, out.getvalue()


whole = temp() / "measure-history.tsv"
for n in range(5):
    code, said, result, out = measure(whole, "%09d" % (100 + n))
    check(code == 0, "landing %d: %s" % (n, said))
code, said, result, out = measure(whole, "000000200", pictures=1200, render_us=4000)
figures = result["runs"]["tablet"]["figures"]
check(code == 0 and figures.get(PICTURE, {}).get("judged") is True and figures["cpu_render_ms"]["judged"] is False,
      "the sixth landing draws more pictures: it passes, judged per picture: %s %s" % (said, figures.get(PICTURE)))
check("judged per picture" in out, "the measure says how it judged: %s" % out)
code, said, result, out = measure(whole, "000000201", pictures=900, render_us=3750)
check(code == 1 and said == ["tablet WORSE: %s" % PICTURE] and "worse twice: %s 2.5" % PICTURE in
      result["runs"]["tablet"]["reason"], "a dearer picture is refused, measured twice: %s %s %s" % (
          code, said, result["runs"]["tablet"]["reason"]))
young = temp() / "measure-history.tsv"
code, said, result, out = measure(young, "000000300")
check(code == 0 and "per step until 5" in out, "a young history says it judges per step: %s" % out)

# the gate's words.
import gate  # noqa: E402
code, said, result, out = measure(whole, "000000202", pictures=1200, render_us=4000)
words = gate.measure_figures_text("ok", result["runs"]["tablet"]["figures"])
check("pictures_per_step 2" in words and "%s 2 (median 2)" % PICTURE in words and "cpu_render_ms 4 (shown)" in words,
      "judged per picture, the gate says the totals beside it: %s" % words)
code, said, result, out = measure(young, "000000301")
words = gate.measure_figures_text("ok", result["runs"]["tablet"]["figures"])
check("pictures_per_step 1.5 (shown)" in words and "%s 2 (shown)" % PICTURE in words and "cpu_render_ms 3" in words,
      "judged per step, the gate says the picture figures: %s" % words)

# run() empties an old pending file: the picture figures beside it go too.
stale = history_of(1)
getattr(m, "empty_pending", lambda path: None)(stale)
check(band.read_history(stale) == [] and sorted(p.name for p in stale.parent.iterdir()) == [stale.name],
      "an emptied pending file keeps nothing beside it: %s" % sorted(p.name for p in stale.parent.iterdir()))

for failure in failures:
    print("FAIL " + failure)
print("picture_test: %d of %d checks hold" % (checks[0] - len(failures), checks[0]))
sys.exit(1 if failures else 0)
