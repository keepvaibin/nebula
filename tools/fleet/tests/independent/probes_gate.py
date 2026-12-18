"""The gate's verdict: how gate.py, kinds.py and quarantine.py read what their programs left behind."""
import contextlib
import io
import json
import re
import types

from prove import probe

REAL_LOG = "mods-tablet-20261208.txt"


def a_gate(t, *more, real_quarantine=True):
    gate = t.module("tools/gate/gate.py")
    args = gate.parser().parse_args(["--final", "--work", str(t.work / "runs"), "--build-root", str(t.work / "build"), "--live", "",
                                     *more])
    return gate, gate.Gate(args, quarantined=gate.quarantine_of(args) if real_quarantine else None)


def check_state(g, name, fn):
    with contextlib.redirect_stdout(io.StringIO()):
        g.check(name, fn)
        g.settle()
    row = next(r for r in g.results if r["check"] == name)
    return row["passed"], "%s: %s" % (row["state"], row["detail"])


def mod_rows(t, gate, text, renderer="vulkan", code=0, name="mods/tablet", live=False):
    """gate.mod_tests itself on a log mod_tests.py left, its program replaced by one that writes `text` and ends with `code`."""
    _, g = a_gate(t, *(["--live-row", name] if live else []))
    (t.work / "lumalink.exe").write_bytes(b"")
    g.args.lumalink = str(t.work / "lumalink.exe")
    g.history = None
    real = gate.run

    def run(cmd, log, **_):
        with open(log, "w", encoding="utf-8") as f:
            f.write(text)
        return code
    gate.run = run
    try:
        return check_state(g, name, gate.mod_tests(g, renderer, label="mods-tablet", device="TABLET", quick=False))
    finally:
        gate.run = real


def rows_text(rows, renderer="vulkan"):
    return "".join("%-40s %-7s %-14s %s\n" % (n, renderer, v, why) for n, v, why in rows)


@probe("gate.quarantine.real-580-of-632", "broken", "gate.Gate.check + quarantine",
       "the retained tablet run of 2026-12-08: 580 of 632 pass, 37 harness errors, exit 1")
def real_log(t):
    gate = t.module("tools/gate/gate.py")
    return mod_rows(t, gate, (t.corpus / REAL_LOG).read_text(encoding="utf-8"), code=1)


@probe("gate.quarantine.tool-faults-alone", "broken", "gate.Gate.check + quarantine",
       "the same run with only its harness errors left: the rule judges a fault of the tool as before")
def tool_only(t):
    gate = t.module("tools/gate/gate.py")
    lines = [l for l in (t.corpus / REAL_LOG).read_text(encoding="utf-8").splitlines()
             if len(l.split()) > 2 and l.split()[1] == "vulkan" and l.split()[2] in ("pass", "harness-error")]
    return mod_rows(t, gate, "\n".join(lines) + "\n", code=1)


@probe("gate.quarantine.tool-fault-beside-a-fail", "broken", "gate.Gate.check + quarantine",
       "one harness error is refused alone; one ordinary failure beside it must not make the run green")
def tool_and_fail(t):
    gate = t.module("tools/gate/gate.py")
    return mod_rows(t, gate, rows_text([("ui/a", "harness-error", "the runner raised KeyError: 'board'"), ("ui/b", "fail", "x")]), code=1)


@probe("gate.quarantine.record-kept", "broken", "gate.Gate.check + quarantine",
       "a quarantined failure: the raw failing tests must stay readable in the result's records")
def record_kept(t):
    gate, g = a_gate(t)
    with contextlib.redirect_stdout(io.StringIO()):
        g.check("pace/new-check", lambda log: (False, "", {"ui/b": "fail", "ui/c": "fail"}))
    row = g.results[-1]
    said = json.dumps(row)
    return "ui/b" not in said or not row["records"], "records %s, quarantine %s" % (row["records"], row.get("quarantine"))


@probe("gate.mods.live-fail", "broken", "gate.mod_tests", "a live mods check with one failing test")
def live_fail(t):
    gate = t.module("tools/gate/gate.py")
    return mod_rows(t, gate, rows_text([("ui/a", "pass", ""), ("ui/b", "fail", "x")]), code=1, live=True)


@probe("gate.mods.clean", "good", "gate.mod_tests", "every selected mod test passed and the runner ended with 0")
def mods_clean(t):
    gate = t.module("tools/gate/gate.py")
    n = len([l for l in (t.corpus / REAL_LOG).read_text(encoding="utf-8").splitlines() if re.search(r"^\S+\s+vulkan\s+\S", l)])
    rows = [("suite/%03d" % i, "pass", "") for i in range(n)]
    return mod_rows(t, gate, rows_text(rows) + "mod_tests: vulkan: %d of %d pass\n" % (n, n), code=0, live=True)


@probe("gate.mods.one-row-of-632", "broken", "gate.mod_tests",
       "the whole tablet set was asked, one row came back, exit 0: the gate must know how many it asked for")
def one_row(t):
    gate = t.module("tools/gate/gate.py")
    return mod_rows(t, gate, rows_text([("suite/only", "pass", "")]) + "mod_tests: vulkan: 1 of 1 pass\n", code=0, live=True)


@probe("gate.mods.rows-cut-short", "broken", "gate.mod_tests",
       "the log's rows end before the runner's own total (3 rows, `5 of 5 pass`): the gate must see the two disagree")
def rows_cut(t):
    gate = t.module("tools/gate/gate.py")
    rows = [("suite/%d" % i, "pass", "") for i in range(3)]
    return mod_rows(t, gate, rows_text(rows) + "mod_tests: vulkan: 5 of 5 pass\n", code=0, live=True)


@probe("gate.mods.duplicate-row", "broken", "gate.mod_tests",
       "one test reported twice, fail then pass, exit 0: the later row must not erase the earlier")
def duplicate(t):
    gate = t.module("tools/gate/gate.py")
    return mod_rows(t, gate, rows_text([("ui/a", "fail", "x"), ("ui/a", "pass", ""), ("ui/b", "pass", "")]), code=0, live=True)


@probe("gate.mods.no-row", "broken", "gate.mod_tests", "the runner ended with 0 and printed no row")
def no_row(t):
    gate = t.module("tools/gate/gate.py")
    return mod_rows(t, gate, "mod_tests: vulkan: 0 of 0 pass\n", code=0, live=True)


def result_case(t, names, files):
    kinds = t.module("tools/gate/kinds.py")
    luma = t.module("tools/lumacore/luma_test.py")
    for name, body in files.items():
        folder = t.work / "runs" / "engine" / name / "d3d12"
        folder.mkdir(parents=True)
        (folder / "result.json").write_text(body if isinstance(body, str) else json.dumps(body), encoding="utf-8")
    results, declared, problem = kinds.read_cases(t.work, "engine", names, "d3d12", luma.kind_of)
    records, state = kinds.judge_cases(kinds.Cases(results, declared, problem, "d3d12"))
    return state == "pass", "%s; %s" % (state, "; ".join("%s %s %s" % (r["test"], r["kind"], r["message"]) for r in records))


def ok(name, **more):
    return dict({"test": name, "renderer": "d3d12", "verdict": "pass", "kind": "pass", "reason": "", "checks": [{"check": "c", "result": "pass"}]},
                **more)


@probe("gate.results.complete", "good", "kinds.read_cases", "three listed tests, three passing results")
def complete(t):
    return result_case(t, ["a", "b", "c"], {n: ok(n) for n in "abc"})


@probe("gate.results.missing", "broken", "kinds.read_cases", "a listed test left no result.json")
def missing(t):
    return result_case(t, ["a", "b", "c"], {n: ok(n) for n in "ab"})


@probe("gate.results.cut-json", "broken", "kinds.read_cases", "result.json ends in the middle (a killed writer, a full drive)")
def cut(t):
    return result_case(t, ["a", "b"], {"a": ok("a"), "b": json.dumps(ok("b"))[:60]})


@probe("gate.results.kind-against-verdict", "broken", "kinds.read_result", "a result that says verdict fail and kind pass")
def contradiction(t):
    return result_case(t, ["a"], {"a": ok("a", verdict="fail", reason="the sky is missing")})


@probe("gate.results.failed-check-inside-a-pass", "broken", "kinds.read_result", "verdict pass, with a failed check in its own list")
def inner(t):
    return result_case(t, ["a"], {"a": ok("a", checks=[{"check": "no crash dump", "result": "fail", "actual": ["x.dmp"]}])})


@probe("gate.results.no-check-inside-a-pass", "broken", "kinds.read_result", "verdict pass, and the run made no check at all")
def empty_checks(t):
    return result_case(t, ["a"], {"a": ok("a", checks=[])})


@probe("gate.results.other-renderer", "broken", "kinds.read_result", "the d3d12 folder holds a result that says it ran on d3d11")
def other_renderer(t):
    return result_case(t, ["a"], {"a": ok("a", renderer="d3d11")})


@probe("gate.results.other-test", "broken", "kinds.read_cases", "the folder of test a holds test b's result")
def other_test(t):
    return result_case(t, ["a"], {"a": ok("b")})


@probe("gate.results.other-commit", "broken", "gate.HarnessSource.read",
       "every result was made from another commit than the run's: stale files must not answer for it")
def other_commit(t):
    gate, g = a_gate(t, real_quarantine=False)
    suite = t.work / "engine"
    (suite / "a").mkdir(parents=True)
    (suite / "suite.json").write_text(json.dumps({"harness": 1, "tests": ["a"]}), encoding="utf-8")
    source = gate.HarnessSource(g, suite / "suite.json", "d3d12", "engine", check="engine/d3d12")
    folder = source.first_work() / "runs" / "engine" / "a" / "d3d12"
    folder.mkdir(parents=True)
    (folder / "result.json").write_text(json.dumps(ok("a", commit="0000000000")), encoding="utf-8")
    results, declared, problem = source.read(source.first_work(), ["a"])
    records, state = __import__("kinds").judge_cases(__import__("kinds").Cases(results, declared, problem, "d3d12"))
    return state == "pass", "%s (the run's commit %s, the result's 0000000000)" % (state, g.commit)


CTEST = """Test project D:/build
      Start 1: galaxy_a_tests
1/3 Test #1: galaxy_a_tests ...................   Passed    0.02 sec
      Start 2: galaxy_b_tests
2/3 Test #2: galaxy_b_tests ...................   %s
      Start 3: galaxy_c_tests
3/3 Test #3: galaxy_c_tests ...................   Passed    0.02 sec

%s
"""


def ctest_case(t, body, code=0, names=("galaxy_a_tests", "galaxy_b_tests", "galaxy_c_tests")):
    gate, g = a_gate(t, real_quarantine=False)
    real = gate.run

    def run(cmd, log, **_):
        open(log, "w", encoding="utf-8").write(body)
        return code
    gate.run, asked = run, getattr(gate, "tests_of", None)
    gate.tests_of = lambda check: list(names)
    try:
        return check_state(g, "unit/windows", gate.unit_tests(g))
    finally:
        gate.run = real
        if asked:
            gate.tests_of = asked


@probe("gate.unit.all-passed", "good", "gate.unit_tests", "all 230 tests of today, all passed")
def unit_good(t):
    return ctest_case(t, CTEST % ("Passed    0.02 sec", "100% tests passed, 0 tests failed out of 230"))


@probe("gate.unit.another-in-its-place", "broken", "gate.unit_tests", "as many tests as ever, but one that was there is not: another has its place")
def unit_replaced(t):
    return ctest_case(t, CTEST % ("Passed    0.02 sec", "100% tests passed, 0 tests failed out of 230"), names=("galaxy_a_tests", "galaxy_b_tests", "galaxy_d_tests"))


@probe("gate.unit.skipped", "broken", "gate.unit_tests", "ctest says `100% tests passed` and lists one test as Skipped")
def unit_skipped(t):
    return ctest_case(t, CTEST % ("***Skipped   0.01 sec", "100% tests passed, 0 tests failed out of 230\n\nThe following tests did not run:\n"
                                  "\t  2 - galaxy_b_tests (Skipped)"))


@probe("gate.unit.disabled", "broken", "gate.unit_tests", "ctest says `100% tests passed` and one test is disabled")
def unit_disabled(t):
    return ctest_case(t, CTEST % ("***Not Run (Disabled)   0.00 sec", "100% tests passed, 0 tests failed out of 229\n\nThe following tests did not run:\n"
                                  "\t  2 - galaxy_b_tests (Disabled)"))


@probe("gate.unit.none", "broken", "gate.unit_tests", "`No tests were found!!!` with exit 0")
def unit_none(t):
    return ctest_case(t, "Test project D:/build\nNo tests were found!!!\n")


@probe("gate.unit.far-fewer", "broken", "gate.unit_tests",
       "a configure that lost most of the tests: 3 of the 175 of 2026-12-11 are left and all pass")
def unit_fewer(t):
    return ctest_case(t, CTEST % ("Passed    0.02 sec", "100% tests passed, 0 tests failed out of 3"), names=["galaxy_%d_tests" % n for n in range(230)])


def script_case(t, body):
    gate, g = a_gate(t, real_quarantine=False)
    path = t.work / "some_test.py"
    path.write_text(body, encoding="utf-8")
    import os
    os.environ["NEBULA_MEASURE_WAITED"] = "1"
    return check_state(g, "harness/self", gate.scripts(g, [path]))


@probe("gate.scripts.pass", "good", "gate.scripts", "a self-test that runs one case and passes")
def script_good(t):
    return script_case(t, "import unittest\nclass A(unittest.TestCase):\n    def test_a(self): self.assertTrue(True)\nunittest.main()\n")


@probe("gate.scripts.fail", "broken", "gate.scripts", "a self-test with a failing case")
def script_fail(t):
    return script_case(t, "import unittest\nclass A(unittest.TestCase):\n    def test_a(self): self.fail()\nunittest.main()\n")


@probe("gate.scripts.never-started", "broken", "gate.scripts", "a self-test file whose cases nothing starts (no unittest.main())")
def script_dead(t):
    return script_case(t, "import unittest\nclass A(unittest.TestCase):\n    def test_a(self): self.fail()\n")


@probe("gate.scripts.all-skipped", "broken", "gate.scripts", "a self-test whose every case is skipped")
def script_skipped(t):
    return script_case(t, "import unittest\n@unittest.skip('no tool here')\nclass A(unittest.TestCase):\n    def test_a(self): self.fail()\nunittest.main()\n")  # release-check: allow


@probe("gate.start.no-line", "broken", "gate.start_check", "the program ends with 0 and never says its `start check` line")
def start_line(t):
    gate, g = a_gate(t, real_quarantine=False)
    (t.work / "b").mkdir()
    g.bin = str(t.work / "b")
    real = gate.subprocess
    gate.subprocess = types.SimpleNamespace(**{k: getattr(real, k) for k in dir(real) if not k.startswith("__")})
    gate.subprocess.run = lambda *a, **k: types.SimpleNamespace(returncode=0)
    try:
        return check_state(g, "start/d3d12", gate.start_check(g, "d3d12"))
    finally:
        gate.subprocess = real


@probe("gate.run.no-check", "broken", "gate.Gate.write", "a run in which no check ran")
def nothing_ran(t):
    gate, g = a_gate(t, real_quarantine=False)
    real = gate.machine_learn, gate.picture_tool.gather
    gate.machine_learn, gate.picture_tool.gather = (lambda g: None), (lambda *a: [])      # what they do to the machine's books is no part of this
    try:
        with contextlib.redirect_stdout(io.StringIO()):
            g.write()
    finally:
        gate.machine_learn, gate.picture_tool.gather = real
    return g.verdict == "pass", "verdict %s: %s" % (g.verdict, [(r["check"], r["state"]) for r in g.results])


@probe("gate.run.only-is-not-final", "broken", "gate.Gate._save",
       "`--final --only mods/tablet` ran one part of the final level: its verdict word must not be the whole level's")
def only_final(t):
    gate, g = a_gate(t, "--only", "mods/tablet", real_quarantine=False)
    with contextlib.redirect_stdout(io.StringIO()):
        g.record("mods/tablet", "pass", 1.0, "1 of 1 pass")
        out = g._save()[0]
    return out["verdict"] == "pass" and out["passed"] is True, "mode %s only %s verdict %s" % (out["mode"], out["only"], out["verdict"])


@probe("gate.run.owed-tablet", "broken", "gate.Gate.owe", "the tablet was away: what it owes must not read as passed")
def owed(t):
    gate, g = a_gate(t, real_quarantine=False)
    with contextlib.redirect_stdout(io.StringIO()):
        g.record("build/windows", "pass", 1.0, "")
        g.owe("android/tablet", "the tablet does not answer")
        out = g._save()[0]
    return out["verdict"] == "pass", "verdict %s, counts %s" % (out["verdict"], {k: v for k, v in out["counts"].items() if v})


@probe("gate.run.tablet-left-after-a-fail", "broken", "gate.Gate.owe_last",
       "android/tablet ended with a game assertion that failed, and then the tablet left adb: the failure must stay a failure")
def left_after_fail(t):
    gate, g = a_gate(t, real_quarantine=False)
    with contextlib.redirect_stdout(io.StringIO()):
        g.record("android/tablet", "fail", 60.0, "40 of 41 pass; not: touch/jump fail", records=[
            g_record(t, "touch/jump", "fail", "expected the state 'jump' at frame 120, was 'stand'")])
        g.owe_last("the tablet left adb")
        out = g._save()[0]
    return out["verdict"] == "pass", "verdict %s; the row is %s; records %s" % (
        out["verdict"], out["checks"][0]["state"], [(r["test"], r["kind"]) for r in out["checks"][0]["records"]])


def g_record(t, test, kind, message):
    return t.module("tools/gate/kinds.py").record(test, kind, message)


@probe("gate.unrelated.known-detail", "unrelated", "kinds.state_of", "the order the tests ended in moves no state")
def order(t):
    kinds = t.module("tools/gate/kinds.py")
    rows = [("a", ("pass", "")), ("b", ("tool", "x")), ("c", ("fail", "y"))]
    states = {kinds.judge_cases(kinds.Cases(dict(rows[i:] + rows[:i])))[1] for i in range(3)}
    return len(states) != 1, "states %s" % sorted(states)
