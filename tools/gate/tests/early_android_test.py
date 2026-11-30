"""early_android_test.py: build/android starts beside the Windows build (mend M-033, the owner's order of 11-29).

python -X utf8 -I tools/gate/tests/early_android_test.py

The builds are fakes. Seen to fail without the mend (the Android build started after the Windows build had ended).
"""
import pathlib
import sys
import tempfile
import threading
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gate  # noqa: E402


class Beside(unittest.TestCase):
    def setUp(self):
        t = pathlib.Path(tempfile.mkdtemp())
        self.args = gate.parser().parse_args(["--main", "--tablet", "T", "--work", str(t / "runs"), "--build-root", str(t / "build")])
        self.args.mode = gate.LAND_LEVEL
        self.g = gate.Gate(self.args)
        self.started, self.builds = threading.Event(), []

    def android(self, g):
        def fn(log):
            self.builds.append("android")
            self.started.set()
            pathlib.Path(log).write_text("android\n", encoding="utf-8")
            return True, "apk"
        return fn

    def run_part(self, windows, data=True):
        def build_windows(g, ready=None, **kw):
            def fn(log):
                return windows(ready)
            return fn
        ok = lambda *a: (lambda log: (True, "ok"))
        with mock.patch.object(gate, "build_windows", build_windows), mock.patch.object(gate, "build_android", self.android), \
                mock.patch.object(gate, "data_check", lambda g, d: (lambda log: (data, "data"))), \
                mock.patch.object(gate, "settings_table", ok), mock.patch.object(gate, "repo_audit", ok), \
                mock.patch.object(gate, "parse_scripts", ok), mock.patch.object(gate, "repo_code", ok), \
                mock.patch.object(gate, "repo_strictness", ok):
            return gate.build_part(self.g)

    def android_row(self):
        early = self.g.early_android
        self.g.check("build/android", early.check(self.android(self.g)))
        return next(r for r in self.g.results if r["check"] == "build/android")

    def test_it_starts_when_the_host_tools_are_built(self):
        seen = []

        def windows(ready):
            pathlib.Path(ready).write_text("built", encoding="ascii")
            seen.append(self.started.wait(10))
            return True, "bins"
        self.assertTrue(self.run_part(windows))
        self.assertEqual(seen, [True], "the Android build had started while the Windows build ran")
        row = self.android_row()
        self.assertTrue(row["passed"] and "beside the Windows build" in row["detail"], row)
        self.assertEqual(self.builds, ["android"], "built once")

    def test_without_the_mark_it_starts_after_a_passed_build_and_an_old_mark_counts_for_nothing(self):
        old = pathlib.Path(self.args.build_root) / "host-tools.ready"
        old.parent.mkdir(parents=True)
        old.write_text("an earlier run's", encoding="ascii")
        seen = []

        def windows(ready):
            seen.append(self.started.wait(1.5))
            return True, "bins"
        self.assertTrue(self.run_part(windows))
        self.assertEqual(seen, [False])
        self.assertTrue(self.android_row()["passed"])
        self.assertEqual(self.builds, ["android"])

    def test_a_failed_windows_build_starts_none(self):
        self.assertFalse(self.run_part(lambda ready: (False, "exit 1")))
        self.assertFalse(self.g.early_android.thread.is_alive())
        self.assertEqual(self.builds, [])

    def test_a_run_that_ends_after_the_build_waits_for_it(self):
        self.assertFalse(self.run_part(lambda ready: (True, "bins"), data=False))
        self.assertFalse(self.g.early_android.thread.is_alive())

    def test_a_self_test_never_starts_the_real_builder(self):
        # A self-test that plays the run's checks as fakes once built a real Android app beside them (seen on Icarus, 11-29).
        with mock.patch.dict(gate.os.environ, {"NEBULA_SELF_TEST": "1"}):
            self.assertFalse(gate.early_android_wanted(self.g))
            with mock.patch.object(gate, "build_android", self.android):
                self.assertTrue(gate.early_android_wanted(self.g))
        with mock.patch.dict(gate.os.environ, {}, clear=False):
            gate.os.environ.pop("NEBULA_SELF_TEST", None)
            self.assertTrue(gate.early_android_wanted(self.g), "a real run starts it")

    def test_the_script_writes_the_mark(self):
        text = (HERE.parent / "build_windows.ps1").read_text(encoding="utf-8")
        for part in ("$HostToolsReady", "--target galaxy_native_spirv galaxy_utility_spirv"):
            self.assertIn(part, text)
        self.assertLess(text.index('Step "host tools"'), text.index("$msvcRun = Start-Step"))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
