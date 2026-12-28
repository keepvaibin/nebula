"""ci_unit_parts_test.py: tools/ci_unit_parts.py, which shares the Windows unit tests between GitHub's runners (check.yml, windows-unit).

python -X utf8 -I tools/gate/tests/ci_unit_parts_test.py

On a made-up build: every test is in one part, or reads a renderer's own program and runs where those are built; a part builds its tests' programs and every helper and no renderer, the programs' job builds
all the rest; together they build the whole default build; a test whose program the default build does not make is refused.
And check.yml: the parts of the job are 1 to N of N, and the same N is built and run.
Exit 0 when every case holds.
"""
import importlib.util
import pathlib
import re
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


spec = importlib.util.spec_from_file_location("ci_unit_parts", TREE / "tools" / "ci_unit_parts.py")
parts = importlib.util.module_from_spec(spec)
spec.loader.exec_module(parts)

BUILD = pathlib.PurePosixPath("C:/temp/host")
CTEST = '''# CMake generated Testfile for
add_test([=[one]=] "C:/temp/host/one_tests.exe")
set_tests_properties([=[one]=] PROPERTIES  _BACKTRACE_TRIPLES "x")
add_test([=[two words]=] "C:/temp/host/two_tests.exe" "--quick" "C:/temp/host/helper.dll")
add_test([=[script]=] "C:/Python/python.exe" "-I" "tools/a_test.py")
add_test(plain "C:/temp/host/one_tests.exe" "again")
add_test([=[four]=] "C:/temp/host/sub/four_tests.exe")
add_test([=[imports]=] "C:/Python/python.exe" "tools/check.py" "C:/temp/host/Nebula.exe" "C:/temp/host/NebulaVk.exe")
subdirs("glslang")
'''
QUERY = """all:
  input: phony
    lib.lib
    one_tests.exe
    two_tests.exe
    helper.dll
    sub/four_tests.exe
    Nebula.exe
    NebulaVk.exe
  outputs:
    CMakeFiles/install.util
"""
(tests, reads), everything = parts.read_tests(CTEST, BUILD), parts.read_all(QUERY)
check(reads == ["imports"], "the tests that read a renderer's own program: %s" % reads)
check(tests == [("one", "one_tests.exe"), ("two words", "two_tests.exe"), ("script", None), ("plain", "one_tests.exe"), ("four", "sub/four_tests.exe")],
      "the tests and their programs: %s" % tests)
check(everything == ["lib.lib", "one_tests.exe", "two_tests.exe", "helper.dll", "sub/four_tests.exe", "Nebula.exe", "NebulaVk.exe"],
      "the default build: %s" % everything)
for count in (1, 2, 3, 4):
    programs, each = parts.share(tests, everything, count)
    check(programs == ["lib.lib", "helper.dll", "Nebula.exe", "NebulaVk.exe"], "the programs' job builds all but the tests' programs: %s" % programs)
    check(set(programs).union(*each) == set(everything), "%d parts: nothing of the default build is left out" % count)
    check(len(each) == count and sum(len(tests[at::count]) for at in range(count)) == len(tests), "%d parts: every test is in one" % count)
    for at, targets in enumerate(each):
        mine = {program for _, program in tests[at::count] if program}
        check(mine <= set(targets) and {"lib.lib", "helper.dll"} <= set(targets) and not {"Nebula.exe", "NebulaVk.exe"} & set(targets)
              and not {p for _, p in tests if p} - mine & set(targets), "part %d of %d has its own programs and the helpers: %s" % (at + 1, count, targets))
try:
    parts.share(tests + [("lost", "lost_tests.exe")], everything, 2)
    check(False, "planted: a test whose program the default build does not make is refused")
except SystemExit as said:
    check("lost_tests.exe" in str(said), "it is named: %s" % said)
check(parts.read_all("ninja: error") == [], "an answer of Ninja's that is no list has no targets")

workflow = (TREE / ".github" / "workflows" / "check.yml").read_text(encoding="utf-8").replace("\r\n", "\n")


def job(name):
    return re.search(r"(?ms)^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % name, workflow).group(1)


unit = job("windows-unit")
matrix = re.findall(r"\d+", re.search(r"(?m)^        part: \[([^\]]*)\]$", unit).group(1))
check(matrix == [str(n + 1) for n in range(len(matrix))] and len(matrix) > 1, "check.yml: the parts are 1 to N: %s" % matrix)
for what in (r"ci_unit_parts\.py build \$build \$\{\{ matrix\.part \}\} (\d+)\n", r"ci_unit_parts\.py test [^\n]*\$\{\{ matrix\.part \}\} (\d+)\n"):
    check(re.findall(what, unit) == [str(len(matrix))], "check.yml: a part is one of %d in: %s" % (len(matrix), what))
check("(${{ matrix.part }} of %d)" % len(matrix) in unit, "check.yml: the job's name says how many parts there are")
check(0 < job("windows").find("ci_unit_parts.py programs $build") < job("windows").find("ci_unit_parts.py check $build"),
      "check.yml: the programs' job builds the rest, and runs the tests that read the programs")

if failures:
    print("ci_unit_parts_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("ci_unit_parts_test.py: pass")
