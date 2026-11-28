"""github_mac_test.py: GitHub's Mac app, built in parts that run at the same time (.github/workflows/check.yml,
platform/apple/build_macos.sh -p), keeps every check the one Mac job had.

python -X utf8 -I tools/gate/tests/github_mac_test.py

- The workflow: the jobs "Mac" (the programs), "Mac game module" (arm64, x86_64) and "Mac app" are of the class must; "Mac app"
  needs the other two; a job that a must job needs is a must job itself (else its red would leave the must job skipped, with
  nothing to refuse); each part's command and each check of the app is in its job.
- build_macos.sh, run by bash with stand-ins for cmake, lipo, codesign and the other Mac programs: its parts one at a time make
  the calls the whole build makes; and the app part, given only the files the workflow's tar commands name, packs an app that
  holds the program, both game modules and the three Metal libraries, and fails when one of the files is not there.
Exit 0 when every case holds.
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
import github_rule as rule  # noqa: E402

WORKFLOW = (TREE / ".github" / "workflows" / "check.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
SCRIPT = TREE / "platform" / "apple" / "build_macos.sh"
LIBRARIES = ("programs_2_4.metallib", "programs_3_0.metallib", "utility.metallib")
APP_FILES = ("Contents/MacOS/Nebula", "Contents/Frameworks/libsmg_game.dylib", "Contents/Frameworks/libsmg_game_plain.dylib",
             "Contents/Info.plist") + tuple("Contents/Resources/" + n for n in LIBRARIES)


def jobs():
    """{job id: the job's lines} of check.yml."""
    body = WORKFLOW.split("\njobs:\n", 1)[1]
    found = re.findall(r"^  ([A-Za-z0-9_-]+):\n(.*?)(?=^  [A-Za-z0-9_-]+:\n|\Z)", body, flags=re.S | re.M)
    return dict(found)


def job_names(text):
    """The names GitHub shows for one job's lines (a matrix's legs written out)."""
    return rule.workflow_job_names("jobs:\n  x:\n" + text)


def needs(text):
    match = re.search(r"^    needs:\s*(.*?)\s*$", text, re.M)
    return [n.strip() for n in match.group(1).strip("[]").split(",")] if match else []


class Workflow(unittest.TestCase):
    def test_the_four_mac_jobs_are_must_jobs(self):
        classes = rule.read_table()
        found = jobs()
        names = [n for ident in ("macos", "macos-game", "macos-app") for n in job_names(found.get(ident, ""))]
        self.assertEqual(names, ["Mac", "Mac game module (arm64)", "Mac game module (x86_64)", "Mac app"])
        self.assertEqual([classes.get(n) for n in names], [rule.MUST] * 4)
        for ident in ("macos", "macos-game", "macos-app"):
            self.assertNotRegex(found[ident], r"(?m)^    if:", "%s runs wherever the workflow runs: on a candidate too" % ident)
            self.assertNotIn("continue-on-error", found[ident])

    def test_a_job_a_must_job_needs_is_a_must_job(self):
        classes, found = rule.read_table(), jobs()
        self.assertEqual(sorted(needs(found["macos-app"])), ["macos", "macos-game"], "the app takes what both made")
        for ident, text in found.items():
            if not any(classes.get(n) == rule.MUST for n in job_names(text)):
                continue
            for needed in needs(text):
                for name in job_names(found[needed]):
                    self.assertEqual(classes.get(name), rule.MUST, "%s needs %s, which must refuse by itself" % (ident, name))

    def test_every_part_and_check_is_in_its_job(self):
        found = jobs()
        programs, game, app = found["macos"], found["macos-game"], found["macos-app"]
        self.assertRegex(game, r"arch: \[arm64, x86_64\]")
        self.assertIn('build_macos.sh -t "$TOOLS" -w "$WORK" -a "${{ matrix.arch }}" -p game', game)
        self.assertIn('build_macos.sh -t "$TOOLS" -w "$WORK" -a "x86_64 arm64" -p programs', programs)
        self.assertRegex(app, r'build_macos\.sh .* -a "x86_64 arm64" -m "\$RUNNER_TEMP/shipped" -p app')
        self.assertIn("installer/lumakit/lumakit.luma", app)
        for text in (programs, game):
            self.assertIn('test "$("$llvm/bin/llvm-config" --version)" = "$LLVM_VERSION"', text)
            self.assertIn("platform/apple/build_libcxx.sh", text)
        for line in ("--start-check 300", "from utility\\.metallib, 0 compiled from their text, 0 failed",
                     "renderer shader compiled from its text", "^start check: display clock: ",
                     'sh platform/apple/check_module.sh "$WORK/Nebula.app"',
                     'tools/check_macos_app.py "$WORK/Nebula.app" --mods'):
            self.assertIn(line, app, "the app's check")
        for text in (programs, game, app):
            self.assertNotIn("NEBULA_REQUIRE_FSR3", text)

    def test_the_archive_libraries_key_holds_what_decides_them(self):
        programs = jobs()["macos"]
        key = re.search(r'echo "key=(archive-deps-macos-[^"]*)"', programs).group(1)
        for part in ("$ImageOS", "$ImageVersion", "$LLVM_VERSION", "'third_party/archive/**'", "'cmake/*.cmake'",
                     "'platform/apple/toolchain.cmake'", "'platform/apple/CMakeLists.txt'", "'platform/apple/build_macos.sh'"):
            self.assertIn(part, key)
        self.assertNotIn("restore-keys", programs, "only the exact key restores the folders: a near one would be another source's")


def bash():
    for candidate in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files\Git\usr\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if pathlib.Path(candidate).is_file():
            return candidate
    return shutil.which("bash")


# The stand-ins write one line of each call to $NEBULA_CALLS and make the files the real program would.
STUBS = {
    "uname": "echo arm64\n",
    "xcrun": "echo /sdk\n",
    "python3": 'echo "python3 $(basename "$1")" >> "$NEBULA_CALLS"\n',
    "sips": "exit 0\n",
    "xattr": "exit 0\n",
    "iconutil": 'while [ $# -gt 1 ]; do [ "$1" = -o ] && : > "$2"; shift; done\n',
    "cmake": r'''echo "cmake $*" >> "$NEBULA_CALLS"
if [ "$1" = -S ]; then mkdir -p "$4"; echo "$2" > "$4/.source"; exit 0; fi
tree=$2
shift 3
case "$(cat "$tree/.source")" in
*/native) for t in "$@"; do : > "$tree/lib$t.dylib"; done ;;
*)  mkdir -p "$tree/generated" "$tree/sdl/generated" "$tree/host-tools"
    : > "$tree/Nebula"
    for n in programs_2_4.metallib programs_3_0.metallib utility.metallib; do : > "$tree/generated/$n"; done ;;
esac
''',
    "lipo": r'''echo "lipo $*" >> "$NEBULA_CALLS"
shift
while [ "$1" != -output ]; do [ -f "$1" ] || { echo "lipo: no file $1" >&2; exit 1; }; shift; done
: > "$2"
''',
    "codesign": r'''echo "codesign $*" >> "$NEBULA_CALLS"
for last in "$@"; do :; done
[ -e "$last" ] || { echo "codesign: no file $last" >&2; exit 1; }
''',
    "ditto": r'''echo "ditto $*" >> "$NEBULA_CALLS"
for last in "$@"; do from=${to:-}; to=$last; done
case "$*" in -c*) : > "$to" ;; *) cp -R "$from" "$to" ;; esac
''',
}


class Script(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="github-mac-")
        self.addCleanup(self.tmp.cleanup)
        self.root = pathlib.Path(self.tmp.name)
        self.stubs = self.root / "stubs"
        self.stubs.mkdir()
        for name, body in STUBS.items():
            path = self.stubs / name
            path.write_bytes(("#!/bin/sh\n" + body).encode("utf-8"))
            os.chmod(path, 0o755)

    def build(self, work, *args, archs="x86_64 arm64"):
        """(exit code, the calls made, the output) of build_macos.sh in `work` (a name below the test's folder)."""
        calls = self.root / "calls.txt"
        calls.write_text("", encoding="utf-8")
        command = ('p=$(cygpath -u "$1" 2>/dev/null || printf %s "$1"); export PATH="$p:$PATH"; shift; exec sh "$@"')
        done = subprocess.run([bash(), "-c", command, "x", self.stubs.as_posix(), SCRIPT.as_posix(), "-t",
                               (self.root / "tools").as_posix(), "-w", (self.root / work).as_posix(), "-a", archs, *args],
                              env=dict(os.environ, NEBULA_CALLS=calls.as_posix()), capture_output=True, text=True,
                              encoding="utf-8", errors="replace", timeout=300)
        text = calls.read_text(encoding="utf-8").replace((self.root / work).as_posix(), "<work>")
        return done.returncode, text.splitlines(), done.stdout + done.stderr

    def parts(self, works):
        """The three parts as GitHub runs them, each in the work folder `works` names for it: the calls of all."""
        every = []
        for work, args, archs in ((works["arm64"], ("-p", "game"), "arm64"), (works["x86_64"], ("-p", "game"), "x86_64"),
                                  (works["programs"], ("-p", "programs"), "x86_64 arm64")):
            code, calls, said = self.build(work, *args, archs=archs)
            self.assertEqual(code, 0, said)
            every += calls
        return every

    def test_the_parts_make_the_calls_of_the_whole_build(self):
        code, whole, said = self.build("whole")
        self.assertEqual(code, 0, said)
        text = "\n".join(whole)
        self.assertEqual(sum(1 for c in whole if c.startswith("cmake --build")), 4, text)
        self.assertEqual(sum(1 for c in whole if "--target smg_game smg_game_plain" in c), 2, text)
        self.assertEqual(sum(1 for c in whole if "--target nebula_native" in c), 2, text)
        self.assertEqual(sum(1 for c in whole if c.startswith("lipo -create")), 3, text)
        same = {k: "split" for k in ("arm64", "x86_64", "programs")}
        every = self.parts(same)
        self.assertFalse([c for c in every if c.startswith(("lipo", "codesign", "ditto"))], "only the app part packs")
        code, app, said = self.build("split", "-p", "app")
        self.assertEqual(code, 0, said)
        self.assertFalse([c for c in app if c.startswith("cmake")], "the app part builds nothing")
        once = lambda calls: sorted(set(calls))  # noqa: E731 - check_platform_items runs at the start of every part
        self.assertEqual(once(every + app), once(whole))
        for name in APP_FILES:
            self.assertTrue((self.root / "split" / "Nebula.app" / name).is_file(), name)

    def packed(self):
        """The files the workflow's tar commands name, of each artifact: {artifact: [paths below the work folder]}."""
        found = jobs()
        out = {}
        for ident, legs in (("macos", [""]), ("macos-game", ["arm64", "x86_64"])):
            for leg in legs:
                text = found[ident].replace("${{ matrix.arch }}", leg).replace("\\\n", " ")
                for line in text.splitlines():
                    match = re.search(r'tar -C "\$WORK" -cf "\$RUNNER_TEMP/(mac-[A-Za-z0-9_-]+)\.tar"\s+(.*)$', line)
                    if match:
                        out[match.group(1)] = [w.strip('"') for w in match.group(2).split()]
                        self.assertIn("name: %s\n" % match.group(1).replace(leg, "${{ matrix.arch }}" if leg else leg),
                                      found[ident], "the artifact has the tar file's name")
        return out

    def test_the_app_is_whole_from_the_files_the_workflow_hands_over(self):
        packed = self.packed()
        self.assertEqual(sorted(packed), ["mac-game-arm64", "mac-game-x86_64", "mac-programs"])
        loop = re.search(r"for part in (.*?); do", jobs()["macos-app"]).group(1).split()
        self.assertEqual(sorted("mac-" + p for p in loop), sorted(packed), "the app job unpacks every artifact")
        works = {"arm64": "job-arm64", "x86_64": "job-x86_64", "programs": "job-programs"}
        self.parts(works)
        source = {"mac-game-arm64": "job-arm64", "mac-game-x86_64": "job-x86_64", "mac-programs": "job-programs"}

        def hand_over(into, without=None):
            for artifact, paths in packed.items():
                for path in paths:
                    if path == without:
                        continue
                    target = self.root / into / path
                    target.parent.mkdir(parents=True, exist_ok=True)
                    self.assertTrue((self.root / source[artifact] / path).is_file(), "the part made " + path)
                    shutil.copy(self.root / source[artifact] / path, target)

        hand_over("app")
        code, _, said = self.build("app", "-p", "app")
        self.assertEqual(code, 0, said)
        for name in APP_FILES:
            self.assertTrue((self.root / "app" / "Nebula.app" / name).is_file(), "the app lacks " + name)
        hand_over("short", without="macos-x86_64/game/libsmg_game_plain.dylib")
        code, _, said = self.build("short", "-p", "app")
        self.assertNotEqual(code, 0, "an app part with a module missing fails: " + said)

    def test_what_a_part_cannot_do_is_refused(self):
        for work, named in (("a", "game pack"), ("b", "")):
            code, calls, said = self.build(work, "-p", named)
            self.assertEqual((code, [c for c in calls if c.startswith("cmake")]), (2, []), said)
        code, calls, said = self.build("c", "-p", "programs", archs="x86_64")
        self.assertEqual(code, 2, said)
        self.assertIn("a build for x86_64 on a arm64 machine needs the arm64 build too", said)
        code, calls, said = self.build("d", "-p", "app", archs="x86_64")
        self.assertEqual(code, 2, said)
        self.assertIn("the app needs the arm64 build too", said)
        self.assertFalse([c for c in calls if c.startswith("lipo")])


def main():
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("github_mac_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
