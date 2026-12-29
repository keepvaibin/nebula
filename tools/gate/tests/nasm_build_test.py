"""nasm_build_test.py: no package is built with the slow functions of the movies' decoder (dav1d) or of BoringSSL.

python -X utf8 -I tools/gate/tests/nasm_build_test.py

- cmake/dav1d.cmake and third_party/boringssl.cmake, configured by cmake alone with no NASM to be found: a developer's build says so and
  goes on; with NEBULA_REQUIRE_NASM=ON in the environment it stops with the reason.
- Every job of check.yml and release.yml that compiles a program sets NEBULA_REQUIRE_NASM and has NASM: the pinned one on Windows
  (.github/actions/nasm), the system's package on Linux and the Mac. The sanitizer jobs go without it on purpose (they see into C only).
- Each rule is also run on a workflow that breaks it, which it must refuse.
Found with 2.0.1's first packages: GitHub's machines have no NASM, and the build said so only in a warning.
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


# ---- the workflows
COMPILES = re.compile(r"cmake -S (?:\.|native|tests/unit|platform/sdl) |build_linux\.sh|build_macos\.sh|build_apk\.ps1|native\\build\.ps1")
HAS = {"windows": "      - uses: ./.github/actions/nasm\n", "ubuntu": "apt-get install -y --no-install-recommends ninja-build nasm", "macos": "brew install ninja nasm\n"}
ON = "      NEBULA_REQUIRE_NASM: 'ON'\n"


def expand(text):
    """The workflow with every job's aliased steps written out: a job that says `steps: *name` compiles what its anchor's job does."""
    anchors = {m.group(1): m.group(2) for m in re.finditer(r"(?m)^    steps: &([\w-]+)\n((?:(?:      .*)?\n)+)", text)}
    return re.sub(r"(?m)^    steps: \*([\w-]+)\n", lambda m: "    steps:\n" + anchors[m.group(1)], text)


def jobs(text):
    return {m.group(1): m.group(0) for m in re.finditer(r"(?ms)^  ([a-z0-9-]+):\n.*?(?=^  [a-z0-9-]+:\n|\Z)", text.split("\njobs:\n", 1)[1])}


def faults(text):
    bad, seen = [], 0
    for name, job in jobs(text).items():
        lines = "\n".join(line for line in job.split("\n") if not line.lstrip().startswith("#"))
        # build_macos.sh -P and build_apk.ps1 -Parts put finished parts together: nothing is compiled.
        lines = re.sub(r"build_macos\.sh -P |build_apk\.ps1 (?:[^\n]*`\n)*[^\n]*-Parts ", "", lines)
        if not COMPILES.search(lines) or "sanitizers" in name:
            continue
        seen += 1
        system = re.search(r"runs-on: (windows|ubuntu|macos)", lines).group(1)
        if ON not in lines:
            bad.append("%s compiles a program and does not ask for NASM" % name)
        if HAS[system] not in lines:
            bad.append("%s compiles a program and has no NASM" % name)
    return bad, seen


for file, least in (("check.yml", 7), ("release.yml", 9)):
    text = expand((TREE / ".github" / "workflows" / file).read_text(encoding="utf-8").replace("\r\n", "\n"))
    bad, seen = faults(text)
    check(not bad, "%s: %s" % (file, bad))
    check(seen >= least, "%s: %d jobs that compile a program were found, not %d" % (file, seen, least))
    for name, job in jobs(text).items():
        for what in (ON, *HAS.values()):
            if what in job:
                planted = faults(text.replace(job, job.replace(what, "\n")))[0]
                check(planted, "planted: %s's %s without '%s' is refused" % (file, name, what.strip()))

# ---- the build rules, by cmake alone
places = [str(p) for p in pathlib.Path("C:/Program Files").glob(
    "Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe")] + ["C:/Program Files/CMake/bin/cmake.exe", shutil.which("cmake")]
cmake = next((c for c in places if c and pathlib.Path(c).is_file()), None)
check(cmake is not None, "cmake is found")
if cmake:
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        tmp = pathlib.Path(folder)

        # Elsewhere than on Windows cmake wants its build program found, and nothing is on this PATH.
        MAKE = [] if sys.platform == "win32" else ["-DCMAKE_MAKE_PROGRAM=%s" % (shutil.which("make") or shutil.which("ninja"))]

        def configure(rule, **env):
            """What cmake says of a project that includes the rule, on a PC with no NASM where the rule looks for one."""
            top = pathlib.Path(tempfile.mkdtemp(dir=tmp))
            (top / "CMakeLists.txt").write_text(
                "cmake_minimum_required(VERSION 3.24)\nproject(nasm_rule NONE)\nset(CMAKE_SYSTEM_PROCESSOR AMD64)\nset(CMAKE_SIZEOF_VOID_P 8)\n"
                "set(CMAKE_FIND_USE_CMAKE_SYSTEM_PATH FALSE)\ninclude(\"%s/%s\")\n" % (TREE.as_posix(), rule), encoding="utf-8")
            full = {k: v for k, v in os.environ.items() if k.upper() not in ("NEBULA_REQUIRE_NASM", "PATH", "LOCALAPPDATA", "PROGRAMFILES", "PROGRAMW6432")}
            full.update({"PATH": str(tmp), "LOCALAPPDATA": str(tmp), "ProgramFiles": str(tmp), "ProgramW6432": str(tmp)}, **env)
            done = subprocess.run([cmake, "-S", str(top), "-B", str(top / "build"), *MAKE], env=full, capture_output=True, text=True, encoding="utf-8", errors="replace")
            return done.returncode, " ".join((done.stdout + done.stderr).split())

        rules = [("cmake/dav1d.cmake", "are not built, its C functions decode AV1 movies", "kernels need NASM 2.14 or later")]
        if sys.platform == "win32":     # elsewhere BoringSSL's assembly goes through the C compiler
            rules.append(("third_party/boringssl.cmake", "OPENSSL_NO_ASM (no NASM found)", "BoringSSL's x86-64 assembly needs NASM"))
        for rule, goes_on, stops in rules:
            _, said = configure(rule)
            check(goes_on in said and stops not in said, "%s: a developer's build says it and goes on: %s" % (rule, said[-400:]))
            code, said = configure(rule, NEBULA_REQUIRE_NASM="ON")
            check(code != 0 and stops in said and goes_on not in said, "%s: a package's build stops: %s" % (rule, said[-400:]))

for f in failures:
    print("FAIL " + f)
print("nasm_build_test.py: %s" % ("%d failure(s)" % len(failures) if failures else "pass"))
sys.exit(1 if failures else 0)
