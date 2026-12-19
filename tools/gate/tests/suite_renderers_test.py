"""suite_renderers_test.py: the gate plays a test on the renderers it lists and on no other, without the game.

    python -X utf8 -I tools/gate/tests/suite_renderers_test.py

  the_engine_suite          on Direct3D 11 the ray tracing tests, which list Direct3D 12 and Vulkan, are neither listed nor given to the
                            runner; on those two every test is, and the runner gets the whole suite
  a_named_test_stays        a second play names its own test, whatever the suite's list
  a_broken_test_is_played   a test whose test.json cannot be read stays listed: the runner says what is wrong with it
Exit 0 when every case holds.
"""
import json
import pathlib
import sys
import tempfile
import types
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402

ENGINE = HERE.parents[2] / "tests" / "engine" / "suite.json"


def source(suite, renderer):
    """A suite's source and what it gives the runner: the commands, as start() makes them."""
    g = types.SimpleNamespace(work=pathlib.Path("work"), commit="0" * 40, android_bin="bin", pool=None)
    out = gate.HarnessSource(g, suite, renderer, "engine")
    given = []
    out.play = lambda work, bin_dir, names, log, lock, confirm=False: given.append(out.command(work, bin_dir, names, lock)) or 0
    return out, given


def named(command):
    return [command[i + 1] for i, word in enumerate(command) if word == "--test"]


class SuiteRenderers(unittest.TestCase):
    def test_the_engine_suite(self):
        whole = json.loads(ENGINE.read_text(encoding="utf-8"))["tests"]
        not_here = []
        for name in whole:
            listed = json.loads((ENGINE.parent / name / "test.json").read_text(encoding="utf-8")).get("renderers")
            if listed and "d3d11" not in listed:
                not_here.append(name)
        self.assertIn("rt-off-cold", not_here)
        made, given = source(ENGINE, "d3d11")
        made.start("work", "bin", None, "log", "lock")
        self.assertEqual(made.listed, [n for n in whole if n not in not_here])
        self.assertEqual(named(given[0]), made.listed)
        for renderer in ("d3d12", "vulkan"):
            made, given = source(ENGINE, renderer)
            made.start("work", "bin", None, "log", "lock")
            self.assertEqual(made.listed, whole)
            self.assertEqual(named(given[0]), [])

    def test_a_named_test_stays(self):
        made, given = source(ENGINE, "d3d11")
        made.start("work", "bin", ["boot"], "log", "lock")
        self.assertEqual(named(given[0]), ["boot"])

    def test_a_broken_test_is_played(self):
        with tempfile.TemporaryDirectory() as folder:
            suite = pathlib.Path(folder) / "suite.json"
            suite.write_text(json.dumps({"harness": 1, "tests": ["gone", "broken"]}), encoding="utf-8")
            (suite.parent / "broken").mkdir()
            (suite.parent / "broken" / "test.json").write_text("[", encoding="utf-8")
            self.assertEqual(source(suite, "d3d11")[0].listed, ["gone", "broken"])


if __name__ == "__main__":
    result = unittest.main(exit=False).result
    print("suite_renderers_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
