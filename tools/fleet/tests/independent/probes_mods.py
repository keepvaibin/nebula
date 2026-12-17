"""The mod runner (tools/lumacore/mod_tests.py): its own main(), on a small tests/mods made here, with a stand-in for luma_test.py that
answers what each probe says. Nothing is built and no game starts."""
import contextlib
import io
import json
import os
import pathlib
import sys

from prove import probe

# Takes the arguments mod_tests.py gives luma_test.py and leaves what NEBULA_PROVE_RUNNER (a JSON file) says: {"suite/test": {"verdict":
# ..} or "none"}, "exit": the code it ends with. A test it does not name passes. It files a run under the test's declared name, as
# luma_test.py does.
RUNNER = '''import json, os, pathlib, sys
args = sys.argv[1:]
said = json.loads(pathlib.Path(os.environ["NEBULA_PROVE_RUNNER"]).read_text())
suite = pathlib.Path(args[1]).parent
value = lambda name: args[args.index(name) + 1]
second = "second" in pathlib.Path(value("--work")).parts
code = 0
for test in [args[i + 1] for i, a in enumerate(args) if a == "--test"]:
    answer = said.get("%s/%s%s" % (suite.name, test, "#2" if second else ""), {"verdict": "pass"})
    if answer == "none":
        code = 3
        continue
    name = json.loads((suite / test / "test.json").read_text()).get("name", test)
    folder = pathlib.Path(value("--work")) / "runs" / suite.name / name / value("--renderer")
    folder.mkdir(parents=True, exist_ok=True)
    result = dict({k: None for k in said["keys"]}, **{"test": name, "renderer": value("--renderer"), "commit": value("--commit"), "verdict": "pass", "reason": "", "seconds": 1.0,
                   "checks": [{"check": "c", "result": "pass"}]})
    result.update(answer if isinstance(answer, dict) else {})
    (folder / "result.json").write_text(answer if isinstance(answer, str) else json.dumps(result))
    (folder / "facts.jsonl").write_text('{"key": "a", "value": 1}\\n')
    code = code or (0 if result["verdict"] == "pass" else 1)
sys.exit(said.get("exit", code))
'''


class Bench:
    """A small tests/mods with three tests, and main() run on it as often as asked in one work folder (as the gate and a person do)."""

    def __init__(self, t, tests=None):
        self.t, self.module = t, t.module("tools/lumacore/mod_tests.py")
        self.tests = t.work / "src" / "mods"
        self.built = []
        tests = tests or {"ui": {"a": {}, "b": {}}, "draw": {"c": {}}}
        for suite, names in tests.items():
            for name, body in names.items():
                folder = self.tests / suite / name
                folder.mkdir(parents=True)
                body = dict(body)
                expected = body.pop("expected", None)
                (folder / "test.json").write_text(json.dumps(dict({"harness": 1, "name": name}, **body)))
                if expected is not None:
                    (folder / "expected.json").write_text(json.dumps(expected))
            (self.tests / suite / "suite.json").write_text(json.dumps({"harness": 1, "tests": list(names)}))
        (t.work / "src" / "examples").mkdir()
        kit = t.work / "kit"
        (kit / "tests" / "game" / "kit" / "k").mkdir(parents=True)
        (kit / "tests" / "game" / "kit" / "k" / "test.json").write_text('{"harness": 1, "name": "k"}')
        (kit / "tests" / "game" / "kit" / "suite.json").write_text('{"harness": 1, "tests": ["k"]}')
        (kit / "lumakit").mkdir()
        self.bin, self.kit = t.work / "bin", kit
        (self.bin / "luma").mkdir(parents=True)
        (self.bin / "luma" / "luma_types.json").write_text("{}")
        self.lumalink = t.work / "lumalink.exe"
        self.lumalink.write_bytes(b"x")
        self.runner = t.work / "runner.py"
        self.runner.write_text(RUNNER)
        self.work = t.work / "work"

    def mod(self, suite, name, build=None):
        """A mod with a source folder, which test `name` lists."""
        folder = self.tests / suite / "mods" / "m"
        (folder / "source").mkdir(parents=True, exist_ok=True)
        (folder / "source" / "m.cpp").write_text("x")
        (folder / "luma.json").write_text('{"id": "m"}')
        path = self.tests / suite / name / "test.json"
        path.write_text(json.dumps(dict(json.loads(path.read_text()), mods=["../mods/m"])))

    def run(self, said=None, only=(), build=None, renderer="d3d12"):
        """(exit code, the rows {name: verdict}, every line) of one run."""
        module, answers = self.module, self.t.work / "said.json"
        answers.write_text(json.dumps(dict(said or {}, keys=list(module.harness_self.RESULT_KEYS))))
        kept = {k: getattr(module, k) for k in ("TESTS", "EXAMPLES", "RUNNER", "build_one")}
        environment, argv = dict(os.environ), sys.argv
        os.environ.update(LUMALINK=str(self.lumalink), LUMALINK_TREE=str(self.kit), NEBULA_PROVE_RUNNER=str(answers))
        os.environ.pop("LUMA_TEST_WAIT_WHILE", None)
        module.TESTS, module.EXAMPLES, module.RUNNER = self.tests, self.t.work / "src" / "examples", self.runner
        module.build_one = lambda *a, **k: (a[1], build(a[1]) if build else None)
        sys.argv = ["mod_tests.py", "--renderer", renderer, "--bin", str(self.bin), "--work", str(self.work), "--commit", "0123456789",
                    "--jobs", "1", "--parallel", "1"] + [x for o in only for x in ("--only", o)]
        out = io.StringIO()
        out.reconfigure = lambda **_: None
        try:
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
                try:
                    code = module.main()
                except SystemExit as error:
                    code = error.code if isinstance(error.code, int) else 1
                except Exception as error:  # noqa: BLE001 - as Python ends the program: its text and exit 1
                    print("%s: %s" % (type(error).__name__, error))
                    code = 1
        finally:
            sys.argv = argv
            os.environ.clear()
            os.environ.update(environment)
            for k, v in kept.items():
                setattr(module, k, v)
        lines = out.getvalue().splitlines()
        rows = {l.split()[0]: l.split()[2] for l in lines if len(l.split()) > 2 and l.split()[1] == renderer}
        return code, rows, lines


def green(answer, want=None):
    """(whether the run reads as green, a line on it). `want`: a name the output must say something of for the run to be honest."""
    code, rows, lines = answer
    said = "exit %s, rows %s" % (code, rows)
    if want is not None and any(want in l for l in lines):
        return False, said + "; the output names " + want
    return code == 0, said


@probe("mods.clean", "good", "mod_tests.main", "four tests, four passes")
def clean(t):
    code, rows, _ = Bench(t).run()
    return code == 0 and len(rows) == 4, "exit %s, rows %s" % (code, rows)


@probe("mods.one-fails", "broken", "mod_tests.main", "one test of four fails")
def fails(t):
    return green(Bench(t).run({"ui/b": {"verdict": "fail", "reason": "x"}}))


@probe("mods.no-result", "broken", "mod_tests.main", "the runner leaves no result for one test")
def none(t):
    return green(Bench(t).run({"ui/b": "none"}))


@probe("mods.cut-result", "broken", "mod_tests.main", "one result.json ends in the middle")
def cut(t):
    return green(Bench(t).run({"ui/b": '{"verdict": "pa'}))


@probe("mods.runner-died-after-its-result", "broken", "mod_tests.run_units",
       "every result says pass and the runner itself ended with an access violation: its exit code must be read")
def died(t):
    return green(Bench(t).run({"exit": 0xC0000005 - (1 << 32)}))


@probe("mods.only-misspelt", "broken", "mod_tests.plan_origin", "--only ui/a --only ui/bb: the second names no test")
def misspelt(t):
    return green(Bench(t).run(only=["ui/a", "ui/bb"]), want="ui/bb")


@probe("mods.only-misspelt-alone", "broken", "mod_tests.plan_origin", "--only ui/bb alone")
def misspelt_alone(t):
    return green(Bench(t).run(only=["ui/bb"]))


@probe("mods.only-other-renderer", "broken", "mod_tests.plan_origin",
       "--only ui/a --only ui/b on d3d12, and ui/b lists vulkan only: that it did not run must be said")
def other_renderer(t):
    bench = Bench(t, {"ui": {"a": {}, "b": {"renderers": ["vulkan"]}}})
    return green(bench.run(only=["ui/a", "ui/b"]), want="ui/b")


@probe("mods.stale-declared-name", "broken", "mod_tests.plan_origin + read_result",
       "a test whose declared name is not its folder's: passed once, then the runner dies before it in the same --work")
def stale(t):
    bench = Bench(t, {"ui": {"a": {}, "b": {"name": "other-name"}}})
    first = bench.run()
    assert first[0] == 0, first
    return green(bench.run({"ui/b": "none"}))


@probe("mods.stale-same-name", "broken", "mod_tests.plan_origin", "the same where both names agree")
def stale_same(t):
    bench = Bench(t)
    assert bench.run()[0] == 0
    return green(bench.run({"ui/b": "none"}))


@probe("mods.stale-held-open", "broken", "mod_tests.plan_origin",
       "the last run's result.json is held open by another program, so it cannot be removed, and the runner dies before the test")
def stale_open(t):
    bench = Bench(t)
    assert bench.run()[0] == 0
    path = bench.work / "d3d12" / "runs" / "ui" / "b" / "d3d12" / "result.json"
    with open(path, "rb"):
        return green(bench.run({"ui/b": "none"}))


@probe("mods.copy-lost-a-suite", "broken", "mod_tests.prepare",
       "the copied tree of an earlier run lost one suite's folder (an interrupted clean) and its stamp still matches")
def copy_lost(t):
    bench = Bench(t)
    assert bench.run()[0] == 0
    import shutil
    shutil.rmtree(bench.work / "tree" / "tests" / "mods" / "ui")
    return green(bench.run(), want="ui/a")


@probe("mods.build-failed", "broken", "mod_tests.prepare", "a mod that a test lists does not build")
def build_failed(t):
    bench = Bench(t)
    bench.mod("ui", "b")
    return green(bench.run(build=lambda mod: "error C2065" if mod.name == "m" else None))


@probe("mods.build-failed-once", "good", "mod_tests.prepare",
       "a mod's build fails once (the compiler was killed), and the same command is asked again with nothing changed")
def build_failed_once(t):
    bench = Bench(t)
    bench.mod("ui", "b")
    assert bench.run(build=lambda mod: "the compiler was killed")[0] != 0
    code, rows, _ = bench.run(build=lambda mod: None)
    return code == 0, "exit %s, rows %s" % (code, rows)


TWICE = {"ui": {"a": {}, "b": {"expected": {"verdict": "pass", "twice_same_facts": True}}}}


@probe("mods.twice", "good", "mod_tests.judge", "a test played twice for equal facts, both passed with the same facts")
def twice(t):
    code, rows, lines = Bench(t, TWICE).run()
    return code == 0, "exit %s, rows %s%s" % (code, rows, "" if code == 0 else "; ".join(l for l in lines if "ui/b" in l))


@probe("mods.second-run-failed", "broken", "mod_tests.judge",
       "a test played twice for equal facts: the second play itself failed, with the same facts")
def second_failed(t):
    bench = Bench(t, TWICE)
    return green(bench.run({"ui/b#2": {"verdict": "crash", "reason": "a dump was written"}}))


@probe("mods.source-changed", "unrelated", "mod_tests.prepare",
       "a mod's source changes between two runs in one work folder: the answer must come from a new build, not the old one")
def source_changed(t):
    bench = Bench(t)
    bench.mod("ui", "b")
    assert bench.run(build=lambda mod: None)[0] == 0
    (bench.tests / "ui" / "mods" / "m" / "source" / "m.cpp").write_text("y")
    code, rows, _ = bench.run(build=lambda mod: "error C2065")
    return code == 0, "exit %s, rows %s" % (code, rows)


@probe("mods.order", "unrelated", "mod_tests.main", "the order of --only moves no verdict")
def order(t):
    one = Bench(t).run({"ui/b": {"verdict": "fail"}}, only=["ui/a", "ui/b"])[:2]
    t.work = t.work / "again"
    t.work.mkdir()
    two = Bench(t).run({"ui/b": {"verdict": "fail"}}, only=["ui/b", "ui/a"])[:2]
    return one != two, "%s / %s" % (one, two)
