#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""release_verdict_test.py: a package that was tested as it is is green, and each way it was not is red (tools/release_verdict.py,
tools/fleet/attempt.py). The programs are small files; the runs are real ones of attempt.py in a small checkout.

`python -X utf8 -I tools/fleet/tests/release_verdict_test.py`
"""
import contextlib
import hashlib
import io
import json
import pathlib
import subprocess
import sys
import tarfile
import tempfile
import unittest
import zipfile

HERE = pathlib.Path(__file__).resolve()
sys.path[:0] = [str(HERE.parents[1]), str(HERE.parents[2])]
import attempt  # noqa: E402
import release_verdict as rv  # noqa: E402

LOG = '[gpu] adapter="Intel" vram-mb=1024 software=0 vendor=0x8086\nhost: the game ended\n'
PLAY = ("import json, pathlib, sys\no = pathlib.Path(sys.argv[1])\n(o / 'run.log').write_text(%r)\n(o / 'unit.log').write_text('ok')\n"
        "(o / 'observed.json').write_text(json.dumps({'renderer': 'vulkan'}))\nsys.exit(int(sys.argv[2]))\n" % LOG)


def quiet(call, *a):
    out = io.StringIO()
    with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
        return call(*a), out.getvalue()


class Cases(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.t = pathlib.Path(tmp.name)
        self.tree = self.t / "tree"
        self.tree.mkdir()
        (self.tree / "play.py").write_text(PLAY)
        for a in (("init", "-q"), ("config", "user.name", "t"), ("config", "user.email", "t@localhost"), ("config", "commit.gpgsign", "false"),
                  ("add", "-A"), ("commit", "-q", "-m", "one")):
            subprocess.run([attempt.GIT, "-C", str(self.tree), *a], check=True, capture_output=True)
        self.commit = attempt.tree_of(self.tree)[0]
        self.bin = self.t / "bin"
        self.bin.mkdir()
        for name in ("nebula", "libsmg_game.so", "libsmg_game_plain.so"):
            (self.bin / name).write_text(name)
        self.package = self.pack("Nebula-Linux-x64.tar.gz")
        self.evidence = self.t / "evidence"

    def pack(self, name, change=None):
        path = self.t / name
        with tarfile.open(path, "w:gz") as t:
            below = tarfile.TarInfo("Nebula-2/files/x86-64-v2/libsmg_game_plain.so")     # the same name in the v2 folder
            t.addfile(below, io.BytesIO(b""))
            for f in sorted(self.bin.iterdir()):
                data = (change or {}).get(f.name, f.read_bytes())
                info = tarfile.TarInfo("Nebula-2/files/" + f.name)
                info.size = len(data)
                t.addfile(info, io.BytesIO(data))
        return path

    def prepare(self):
        code, said = quiet(rv.main, ["prepare", "--package", str(self.package), "--commit", self.commit, "--out", str(self.evidence)])
        self.assertEqual(code, 0, said)
        self.seal = (self.evidence / "seal.txt").read_text().strip()

    def run_case(self, case, folder, end=0, files=("nebula", "libsmg_game_plain.so")):
        named = [a for n in files for a in ("--file", "%s=%s" % (n, self.bin / n))]
        return quiet(attempt.main, ["--frozen", str(self.evidence / "frozen.json"), "--seal", self.seal, "--id", case, "--out",
                                    str(self.evidence / "results" / folder), "--checkout", str(self.tree), *named, "--",
                                    sys.executable, "play.py", "{out}", str(end)])

    def tested(self):
        self.prepare()
        self.assertEqual(self.run_case("linux/unit", "unit")[0], 0)
        self.assertEqual(self.run_case("linux/start", "start")[0], 0)

    def check(self, package=None, commit=None):
        return quiet(rv.main, ["check", "--package", str(package or self.package), "--commit", commit or self.commit, "--evidence", str(self.evidence)])

    def test_a_package_tested_as_it_is(self):
        self.tested()
        self.assertEqual(self.check()[0], 0, self.check()[1])

    def red(self, words, **given):
        code, said = self.check(**given)
        self.assertEqual(code, 1, said)
        self.assertIn(words, said)

    def test_no_evidence(self):
        self.red("no test of it")

    def test_another_commit(self):
        self.tested()
        self.red("the release is", commit="ab" * 20)

    def test_a_case_left_out(self):
        self.prepare()
        self.run_case("linux/unit", "unit")
        self.red("linux/start: 0 results, 1 asked")

    def test_a_case_that_failed(self):
        self.prepare()
        self.run_case("linux/unit", "unit")
        self.assertEqual(self.run_case("linux/start", "start", end=3)[0], 1)
        self.red("linux/start")

    def test_other_programs_than_the_package_has(self):
        self.tested()
        (self.t / "built-again").mkdir()
        self.red("its libsmg_game_plain.so, nebula is not the package's", package=self.built_again())

    def built_again(self):
        path = self.pack("again.tar.gz", {"nebula": b"built again", "libsmg_game_plain.so": b"this too"})
        target = self.t / "built-again" / self.package.name
        path.replace(target)
        return target

    def test_the_run_used_other_programs(self):
        self.prepare()
        self.run_case("linux/unit", "unit")
        (self.bin / "nebula").write_text("a local build")
        self.run_case("linux/start", "start")
        self.red("nebula is another file than the candidate's")

    def test_a_list_made_smaller_before_it_was_frozen(self):
        self.prepare()
        small = json.loads((self.evidence / "cases.json").read_text())
        small["cases"] = small["cases"][:1]
        for f in ("frozen.json", "cases.json", "require.json"):
            (self.evidence / f).unlink()
        (self.evidence / "cases.json").write_text(json.dumps(small))
        (self.evidence / "require.json").write_text(json.dumps({"schema": "nebula-require/1", "ids": ["linux/unit"]}))
        _, said = quiet(rv.verdict.main, ["freeze", "--manifest", str(self.evidence / "cases.json"), "--require", str(self.evidence / "require.json"), "--out",
                                          str(self.evidence / "frozen.json")])
        self.seal = said.strip()
        (self.evidence / "seal.txt").write_text(self.seal)
        self.run_case("linux/unit", "unit", files=())
        self.red("linux/start: it is not among its tests")

    def test_a_tree_with_changes(self):
        self.prepare()
        (self.tree / "more.txt").write_text("x")
        self.run_case("linux/unit", "unit")
        self.run_case("linux/start", "start")
        self.red("not a clean commit")

    def test_no_attempt_is_made_over_another(self):
        self.tested()
        code, said = self.run_case("linux/start", "start")
        self.assertEqual(code, 2)
        self.assertIn("there already", said)

    def test_a_command_that_does_not_start_is_set_aside(self):
        self.tested()
        code, _ = quiet(attempt.main, ["--frozen", str(self.evidence / "frozen.json"), "--seal", self.seal, "--id", "linux/unit", "--out",
                                       str(self.evidence / "results" / "none"), "--checkout", str(self.tree), "--", str(self.t / "no such program")])
        self.assertEqual(code, 1)
        self.assertEqual(self.check()[0], 0, self.check()[1])

    # The Windows Setup holds two programs called Nebula.exe, the game (app/) and its starter (start/), and each Linux module
    # twice (the x86-64-v2 one in a folder of its own). Each program the cases name is the one at its place in the package.
    def setup_package(self, name, entries):
        path = self.t / name
        with zipfile.ZipFile(path, "w", zipfile.ZIP_DEFLATED) as z:
            for entry, data in entries.items():
                z.writestr(entry, data)
        held = rv.setup_payload          # a Setup's payload is read from the .exe's resource; here the file is the zip itself
        rv.setup_payload = lambda p: pathlib.Path(p).read_bytes()
        self.addCleanup(setattr, rv, "setup_payload", held)
        return path

    WINDOWS = {"app/Nebula.exe": b"the game", "app/NebulaVk.exe": b"vk", "app/NebulaD11.exe": b"d11", "app/smg_game.dll": b"rows",
               "app/smg_game_plain.dll": b"plain", "app/x86-64-v2/smg_game.dll": b"rows v2", "app/x86-64-v2/smg_game_plain.dll": b"plain v2",
               "start/Nebula.exe": b"the starter"}

    def test_a_setup_with_the_game_and_its_starter(self):
        setup = self.setup_package("Nebula-Setup.exe", self.WINDOWS)
        cases = rv.manifest_of(setup, self.commit, rv.rules_for(setup))["cases"]
        start = next(c for c in cases if c["id"] == "windows/start-d3d12")
        self.assertEqual(start["builds"]["Nebula.exe"], hashlib.sha256(b"the game").hexdigest())
        self.assertEqual(start["builds"]["smg_game.dll"], hashlib.sha256(b"rows").hexdigest())

    def test_a_beta_has_no_module_with_the_mod_rows(self):
        setup = self.setup_package("Nebula-Beta-Setup.exe", {k: v for k, v in self.WINDOWS.items() if not k.endswith("smg_game.dll")})
        cases = rv.manifest_of(setup, self.commit, rv.rules_for(setup))["cases"]
        start = next(c for c in cases if c["id"] == "windows/start-d3d12")
        self.assertEqual(start["builds"], {"Nebula.exe": hashlib.sha256(b"the game").hexdigest(),
                                           "smg_game_plain.dll": hashlib.sha256(b"plain").hexdigest()})

    def test_a_beta_is_asked_for_no_case_that_plays_mods(self):
        setup = self.setup_package("Nebula-Beta-Setup.exe", {k: v for k, v in self.WINDOWS.items() if not k.endswith("smg_game.dll")})
        rules, whole = rv.rules_for(setup), rv.verdict.load(rv.CASES)["packages"]["Setup.exe"]
        self.assertTrue(any(c["selector"].startswith("mods/") for c in whole["cases"]))
        self.assertFalse([c["id"] for c in rules["cases"] if c["selector"].startswith("mods/")])
        self.assertLessEqual(set(rules["require"]["ids"]), {c["id"] for c in rules["cases"]})
        self.assertIn("windows/gate", rules["require"]["ids"])
        manifest = rv.manifest_of(setup, self.commit, rules)
        self.assertEqual(rv.verdict.manifest_faults(manifest, rv.required(rules)), [])

    def test_a_package_that_lacks_a_program(self):
        setup = self.setup_package("Nebula-Setup.exe", {k: v for k, v in self.WINDOWS.items() if k != "app/NebulaVk.exe"})
        with self.assertRaisesRegex(rv.verdict.Bad, "NebulaVk.exe"):
            rv.manifest_of(setup, self.commit, rv.rules_for(setup))

    def test_a_package_nobody_listed(self):
        other = self.t / "Nebula-Amiga.zip"
        zipfile.ZipFile(other, "w").close()
        self.assertEqual(self.check(package=other)[0], 2)

    def test_every_package_the_release_signs_is_listed(self):
        signed = (HERE.parents[3] / "installer" / "sign-release.ps1").read_text(encoding="utf-8")
        for name in rv.verdict.load(rv.CASES)["packages"]:
            self.assertIn("$prefix-%s" % name, signed)
        rules = rv.verdict.load(rv.CASES)["packages"]
        for name, r in rules.items():
            plays = {p for c in r["cases"] for p in c.get("plays", [])}
            self.assertTrue(plays and plays <= set(r["programs"]), name)
            self.assertTrue(all(isinstance(p, str) and p for p in r["programs"].values()), name)
            manifest = {"schema": rv.verdict.MANIFEST, "candidate": {"commit": "ab" * 20, "dirty": False}, 
                        "cases": [dict(c, required=True, **({"builds": {p: "cd" * 32 for p in c["plays"]}} if "plays" in c else {})) for c in r["cases"]]}
            self.assertEqual(rv.verdict.manifest_faults(manifest, rv.required(r)), [], name)

    # A case that names a test nobody has can never be shown, and the package never be signed.
    def test_every_play_the_release_asks_for_is_a_test(self):
        tests = HERE.parents[3] / "tests"
        for name, r in rv.verdict.load(rv.CASES)["packages"].items():
            for c in r["cases"]:
                if c["runner"] in rv.verdict.HARNESS:
                    self.assertTrue((tests / c["selector"] / "test.json").is_file(), "%s: %s" % (name, c["selector"]))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])
