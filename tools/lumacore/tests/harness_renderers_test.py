"""harness_renderers_test.py: a test's "renderers" when a run asks for one renderer (luma_test.py run --renderer), without
a game.

python -X utf8 -I tools/lumacore/tests/harness_renderers_test.py

A test that names its renderers runs only on those, as mod_tests.py keeps a mod test: asked for d3d12, a test naming
["vulkan"] is left out (no result, a line that says so), one naming all three runs, and one naming none runs (its
default ["d3d12"] is not a list it named, so the asked renderer is not held to it: the gate runs every engine test on
each renderer). Asked for vulkan, the Vulkan test runs. Without --renderer each test runs on its own list.
Exit 0 when every case holds.
"""
import argparse
import io
import json
import pathlib
import sys
import tempfile
from contextlib import redirect_stdout

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
    tmp = pathlib.Path(tmp)
    suite = tmp / "suite"
    body = {"harness": 1, "about": "a", "proves": ["services.net.local"], "steps": [{"at": 1, "end": True}],
            "expect": [{"fact": "f", "is": True}]}
    tests = {"vulkan-only": ["vulkan"], "all-three": ["d3d12", "vulkan", "d3d11"], "none-named": None}
    for name, renderers in tests.items():
        (suite / name).mkdir(parents=True)
        t = dict(body, name=name)
        if renderers:
            t["renderers"] = renderers
        (suite / name / "test.json").write_text(json.dumps(t), encoding="utf-8")
    (suite / "suite.json").write_text(json.dumps({"harness": 1, "tests": list(tests)}), encoding="utf-8")
    bin_folder = tmp / "bin"
    bin_folder.mkdir()

    real = {k: getattr(luma_test, k) for k in ("run_one", "evaluate")}
    played = []

    def fake_run_one(test, renderer, a, run_folder, previous):
        played.append((test["name"], renderer))
        return {"code": 0, "seconds": 1.0, "frozen": {}, "mods": [], "exe": "x", "starts": 1, "unwatched": None}

    def fake_evaluate(test, renderer, run_folder, ran):
        return "pass", "", [], []

    def run(renderer, work):
        del played[:]
        args = argparse.Namespace(target=str(suite / "suite.json"), test=[], work=str(work), lock=str(tmp / "run.lock"),
                                  limit_scale=1.0, device=None, device_lock=None, gpu=None, bin=str(bin_folder),
                                  renderer=renderer, commit="0123456789ab", module="hooks", who="test")
        out = io.StringIO()
        luma_test.run_one, luma_test.evaluate = fake_run_one, fake_evaluate
        try:
            with redirect_stdout(out):
                code = luma_test.run_tests(args)
        finally:
            luma_test.run_one, luma_test.evaluate = real["run_one"], real["evaluate"]
        return code, sorted(played), out.getvalue()

    code, got, said = run("d3d12", tmp / "w1")
    check(code == 0, "asked for d3d12: exit 0 (%s)" % code)
    check(got == [("all-three", "d3d12"), ("none-named", "d3d12")], "asked for d3d12, the Vulkan test is left out: %s" % got)
    check("vulkan-only left out on d3d12: it names vulkan" in said, "the left-out test is named: %r" % said)
    check(not (tmp / "w1" / "runs" / "suite" / "vulkan-only").exists(), "and it has no result")

    code, got, said = run("vulkan", tmp / "w2")
    check(got == [("all-three", "vulkan"), ("none-named", "vulkan"), ("vulkan-only", "vulkan")],
          "asked for vulkan, every test runs: %s" % got)

    code, got, said = run(None, tmp / "w3")
    check(got == [("all-three", "d3d11"), ("all-three", "d3d12"), ("all-three", "vulkan"), ("none-named", "d3d12"),
                  ("vulkan-only", "vulkan")], "no renderer asked: each test on its own list: %s" % got)

for f in failures:
    print("FAIL", f)
print("harness_renderers_test: %s" % ("pass" if not failures else "%d failed" % len(failures)))
sys.exit(1 if failures else 0)
