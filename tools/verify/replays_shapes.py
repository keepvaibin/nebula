"""replays_shapes.py: the same play on six screen shapes gives the same step hash at every step (G5.4, G5.5, P-191 (b)).

With --switch off (the game as players run it) actors are clipped by the run volume, the size of ReferenceVolume, the same on every
screen (P-191 (b), P-243): what runs and what is judged seen never follows the window's shape, so the hashes agree as with it on.

With the switch on (the test hook GALAXY_TEST_RUN_ALL=1: FRAME-MODEL 2.18) every actor runs every step and a rule that asks "is it
seen" asks the reference volume, the same on every screen; nothing the game does follows the window's shape. This check plays each
stop the same way at the shapes of SHAPES (4:3, 16:9, 21:9, 48:9, the tablet's 2800x1752 and a tall phone's 9:20, each at a small
size of that shape) and compares the hash of every world step from 0 to LAST_STEP with the 16:9 play's, step by step.

A play is the tour's stop as tools/gate/replays_rates.py plays it at a rate of 1 (its input in world steps, no pictures, the hash on
from step 0, the end at the frame that holds the hash of step LAST_STEP), with the switch on and the shape's window.

A stop is
  pass  every play reached its end and every world step from 0 to LAST_STEP has the 16:9 play's hash;
  fail  a hash differs (the shape and the first step that differs are named), or a play has no hash for a step, or a play failed;
  tool  the runner broke, or a play left no result;
  env   the PC was not fit.

    python -X utf8 -I tools/verify/replays_shapes.py run --bin BIN --work WORK [--pak PAK] [--renderer d3d12] [--switch on|off]
                                                          [--stops "Stage N" ...]
    python -X utf8 -I tools/verify/replays_shapes.py write OUT [--switch on|off] [--stops "Stage N" ...]    the suite only

`run` ends with one `KIND <kind> <check> <test> :: <message>` line for each stop that is not a pass and then `VERDICT pass`, `VERDICT
fail` or `VERDICT not-judged` (exit 0, 1, 2), and writes result.json, verdict.json and result.txt in WORK.
"""
import argparse
import copy
import json
import pathlib
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parent.parent
sys.path.insert(0, str(TREE / "tools" / "gate"))
sys.path.insert(0, str(HERE))
import gate_tour  # noqa: E402
import kinds  # noqa: E402
import replays_rates  # noqa: E402
import step_hash  # noqa: E402

CHECK = "replays/shapes"
SUITE = "shapes"
# (name, window): a small window of each shape, the first the reference the others are compared with.
SHAPES = (("16x9", (640, 360)), ("4x3", (480, 360)), ("21x9", (840, 360)), ("48x9", (1920, 360)), ("tablet", (700, 438)),
          ("phone", (360, 800)))
SWITCH = "GALAXY_TEST_RUN_ALL=1"
RATE = 1000
LAST_STEP = replays_rates.LAST_STEP
# Stops with the actors G5 changes: Octoombas (TakoHei) and the egg planets' Goombas, the beach's ocean bowl, the bee kingdom's
# Goombas and view groups, and the reverse kingdom, whose camera meets a wall from step 0 (a wall ball sized by the window differs
# there at once). Any stop of the tour list can be named with --stops.
DEFAULT_STOPS = ["EggStarGalaxy 1", "HeavenlyBeachGalaxy 1", "HoneyBeeKingdomGalaxy 1", "ReverseKingdomGalaxy 1"]


def shape_test(test, shape, window, steps, switch=True):
    """One play of a stop: the tour test with `steps` at a rate of 1, the switch on (or off), in `window`, named for the shape."""
    name = "%s-%s" % (test["name"], shape)
    out = copy.deepcopy(test)
    how = "with every actor running" if switch else "with the run volume"
    out.update({"name": name, "about": "%s, %s, in a %dx%d window" % ((test["about"], how) + window),
                "steps": steps, "rate": RATE, "window": list(window)})
    out["settings"] = [s for s in out.get("settings", []) if not s.startswith("GALAXY_TEST_RUN_ALL=")] + ([SWITCH] if switch else [])
    return name, out


def shapes_tour(out, stops=None, switch=True):
    """The stops (DEFAULT_STOPS or `stops`) written as a suite under `out`, each at every shape of SHAPES with the same plan.
    Returns suite.json's path; the plays of a stop are named `<stop's test>-<shape>`."""
    out = pathlib.Path(out)
    want = {tuple(s.split()) for s in (stops or DEFAULT_STOPS)}
    found = [(i, stage, scenario) for i, stage, scenario in gate_tour.stops() if (stage, str(scenario)) in want]
    if len(found) != len(want):
        raise ValueError("not in the tour list: %s" % sorted(" ".join(w) for w in want - {(s, str(n)) for _, s, n in found}))
    names = []
    for index, stage, scenario in found:
        test = gate_tour.test_for(index, stage, scenario)[1]
        steps = replays_rates.world_steps(test, RATE)
        for shape, window in SHAPES:
            name, played = shape_test(test, shape, window, steps, switch)
            (out / name).mkdir(parents=True, exist_ok=True)
            (out / name / "test.json").write_text(json.dumps(played, indent=2) + "\n", encoding="utf-8")
            names.append(name)
    suite = out / "suite.json"
    suite.write_text(json.dumps({"harness": 1, "tests": names}, indent=2) + "\n", encoding="utf-8")
    return suite


def stop_names(names):
    out = []
    for n in names:
        stop = n.rsplit("-", 1)[0]
        if stop not in out:
            out.append(stop)
    return out


def same_through(reference, tested, shape, last):
    """(same, text): every step from 0 to `last` is in both {step: (hash, actors)} and the same."""
    for step in range(last + 1):
        for which, steps in ((SHAPES[0][0], reference), (shape, tested)):
            if step not in steps:
                return False, "the %s play wrote no hash for step %d" % (which, step)
        if reference[step] != tested[step]:
            return False, "%s differs from %s from step %d (hash %s, %d actors / %s, %d actors)" % (
                (shape, SHAPES[0][0], step) + reference[step] + tested[step])
    return True, "the same over %d steps" % (last + 1)


def judge_stop(stop, results, work, renderer, last=LAST_STEP):
    """(kind, message) of one stop from its plays' results {play: (kind, message)} and their hashes."""
    plays = ["%s-%s" % (stop, shape) for shape, _ in SHAPES]
    bad = [(p, results.get(p, ("tool", "no result"))) for p in plays if results.get(p, ("tool",))[0] != "pass"]
    if bad:
        return kinds.worst([b[1][0] for b in bad]), "; ".join("%s: %s" % (p, b[1] or b[0]) for p, b in bad)
    hashes = [step_hash.plain_steps(step_hash.read_facts(pathlib.Path(work) / "runs" / SUITE / p / renderer)[0]) for p in plays]
    faults = []
    for (shape, _), steps in zip(SHAPES[1:], hashes[1:]):
        same, text = same_through(hashes[0], steps, shape, last)
        if not same:
            faults.append(text)
    return ("pass", "") if not faults else ("fail", "; ".join(faults))


def write_run(work, rows, started, commit, plays):
    """result.json, verdict.json and result.txt in WORK, as replays_rates.write_run writes them; (verdict, the summary lines)."""
    verdict = kinds.verdict_of([r["records"] for r in rows])
    lines = kinds.kind_lines(rows)
    seconds = round(time.time() - started, 1)
    body = {"check": CHECK, "verdict": verdict, "passed": verdict == "pass", "started": time.strftime("%Y-%m-%dT%H:%M:%S",
            time.localtime(started)), "seconds": seconds, "commit": commit, "notes": [], "checks": rows, "plays": list(plays)}
    work = pathlib.Path(work)
    (work / "result.json").write_text(json.dumps(body, indent=2) + "\n", encoding="utf-8")
    flat = [dict(check=r["check"], **rec) for r in rows for rec in r["records"]]
    (work / "verdict.json").write_text(json.dumps({"verdict": verdict, "exit": kinds.EXIT_OF[verdict], "lines": lines, "results": flat,
                                                   "notes": [], "checks": [{"check": r["check"], "state": r["state"],
                                                                            "detail": r["detail"]} for r in rows]}, indent=2) + "\n",
                                      encoding="utf-8")
    head = ["%s: %s (%.0f s)" % (CHECK, verdict.upper(), seconds)] + ["  %-20s %-7s %s" % (r["check"], r["state"], r["detail"]) for r in rows]
    (work / "result.txt").write_text("\n".join(head + lines + [kinds.verdict_line(verdict)]) + "\n", encoding="utf-8")
    return verdict, head + lines


def run_all(a, say=print, play=None):
    play = play or __import__("subprocess").run
    started = time.time()
    work = pathlib.Path(a.work)
    work.mkdir(parents=True, exist_ok=True)
    suite = shapes_tour(work / SUITE, a.stops, a.switch == "on")
    names = json.loads(suite.read_text(encoding="utf-8"))["tests"]
    say("replays_shapes.py: %d stops at %s, the switch %s, on %s, run in %s" % (
        len(stop_names(names)), ", ".join(s for s, _ in SHAPES), a.switch, a.renderer, work))
    done = play(replays_rates.command(suite, a.bin, a.pak, work, a.who, a.renderer, a.commit or replays_rates.head_commit(TREE)))
    plays, _, problem = kinds.read_cases(work, SUITE, names, a.renderer, lambda verdict: "tool")
    results = {stop: judge_stop(stop, plays, work, a.renderer) for stop in stop_names(names)}
    whole = None
    if done.returncode == replays_rates.ENV_EXIT and not any(kinds.result_path(work, SUITE, n, a.renderer).is_file() for n in names):
        whole = ("env", "the runner could not start: the machine was not fit (exit %d)" % replays_rates.ENV_EXIT)
    rows = replays_rates.rows_of(results, problem, whole)
    for row in rows:
        row["check"] = CHECK
    shown = [{"test": s, "kind": k, "message": m} for s, (k, m) in results.items()]
    verdict, lines = write_run(work, rows, started, a.commit, shown)
    for stop, (kind, message) in results.items():
        say("  %-36s %-5s %s" % (stop, kind, message))
    for line in lines:
        say(line)
    say(kinds.verdict_line(verdict))
    return kinds.EXIT_OF[verdict]


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="command", required=True)
    r = sub.add_parser("run")
    r.add_argument("--bin", required=True)
    r.add_argument("--work", required=True)
    r.add_argument("--pak", default=None)
    r.add_argument("--renderer", default="d3d12", choices=replays_rates.RENDERERS)
    r.add_argument("--who", default="replays-shapes")
    r.add_argument("--commit", default="")
    r.add_argument("--switch", default="on", choices=("on", "off"), help="G5's test switch (every actor runs); off: the game as played")
    r.add_argument("--stops", nargs="*", default=[], help='these tour stops, "Stage N" each (default: DEFAULT_STOPS)')
    w = sub.add_parser("write")
    w.add_argument("out")
    w.add_argument("--stops", nargs="*", default=[])
    w.add_argument("--switch", default="on", choices=("on", "off"))
    a = p.parse_args(argv)
    if a.command == "write":
        print(shapes_tour(a.out, a.stops, a.switch == "on"))
        return 0
    return run_all(a)


if __name__ == "__main__":
    sys.exit(main())
