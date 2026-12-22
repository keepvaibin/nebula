# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""test_lists_test.py: every test program of the tree is started by something. A Python test (*_test.py, test_*.py under tools/) is
one of the gate's self-tests (gate.py HARNESS_SELF, DESCRIPTION_SELF), a CTest test (an add_test of a CMake file) or is named below
with why it is none; a Rust crate with tests is in the gate's cargo run (rust_tests). C and C++ test programs are CTest tests:
tools/gate/unit_list.py holds those to unit-tests.tsv, and tools/gate/tests/suite_whole_test.py holds the game tests to their suites.

    python -X utf8 -I tools/gate/tests/test_lists_test.py

The judges of traced pictures had tests that no gate ran: they ran when somebody thought of it."""
import inspect
import pathlib
import re
import runpy
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools" / "gate"))
import gate  # noqa: E402

# Files the pattern finds that are no test, each with what it is.
NOT_A_TEST = {
    "tools/lumacore/luma_test.py": "the runner of the game tests",
    "tools/test_driver/test_kit.py": "builds the test kit LumaLink installs",
}
# An add_test(...) whole, one level of brackets inside ($<TARGET_FILE:...> and the like).
ADD_TEST = re.compile(r"add_test\s*\(((?:[^()]|\([^()]*\))*)\)")


def python_tests(tree):
    found = set((tree / "tools").glob("**/*_test.py")) | set((tree / "tools").glob("**/test_*.py"))
    return sorted(p.relative_to(tree).as_posix() for p in found)


def ctest_scripts(texts):
    """The tools/... files that an add_test of these CMake texts names."""
    return {"tools/" + m for text in texts for block in ADD_TEST.findall(text) for m in re.findall(r"tools/([\w./-]+\.py)", block)}


def grouped(tree, started):
    """The test files an add_test starts through a groups.py: those its groups name (test_groups.py beside it proves them)."""
    out = set()
    for script in started:
        if script.endswith("/groups.py"):
            folder = (tree / script).parent
            said = runpy.run_path(str(tree / script))["groups"]()
            out |= {(folder / file).relative_to(tree).as_posix() for file, _, _ in said.values()}
    return out


def cmake_texts(tree):
    files = [tree / "CMakeLists.txt", *tree.glob("cmake/*.cmake"), *tree.glob("tools/**/*.cmake"), *tree.glob("native/**/CMakeLists.txt"),
             *tree.glob("runtime/**/*.cmake")]
    return [f.read_text(encoding="utf-8") for f in files]


def unstarted(names, started):
    return ["%s is started by nothing" % n for n in names if n not in started]


def crates(tree):
    """(folder, package name) of every crate that holds a test."""
    out = []
    for manifest in sorted([*tree.glob("crates/*/Cargo.toml"), *tree.glob("tools/**/Cargo.toml")]):
        folder = manifest.parent
        name = re.search(r'^name\s*=\s*"([^"]+)"', manifest.read_text(encoding="utf-8"), re.M)
        if name and any("#[test]" in f.read_text(encoding="utf-8", errors="replace") for f in folder.glob("**/*.rs")
                        if "target" not in f.relative_to(folder).parts):
            out.append((folder.relative_to(tree).as_posix(), name.group(1)))
    return out


def main():
    bad = []
    gate_runs = {p.relative_to(gate.TREE).as_posix() for p in [*gate.HARNESS_SELF, *gate.DESCRIPTION_SELF]}
    names = python_tests(TREE)
    if len(names) < 100:
        bad.append("only %d Python tests were found" % len(names))
    started = ctest_scripts(cmake_texts(TREE))
    bad += unstarted(names, gate_runs | started | grouped(TREE, started) | set(NOT_A_TEST))
    bad += ["%s is not there any more" % n for n in NOT_A_TEST if not (TREE / n).is_file()]
    cargo = inspect.getsource(gate.rust_tests)
    held = crates(TREE)
    if len(held) < 3:
        bad.append("only %d crates with tests were found" % len(held))
    bad += ["the crate %s (%s) is in no cargo test of the gate" % (name, folder) for folder, name in held
            if '"%s"' % name not in cargo and folder + "/Cargo.toml" not in cargo]
    # The planted faults: a test nobody starts, and a script an add_test names is one that is started.
    planted = ctest_scripts(['add_test(NAME x COMMAND "${P}" -I "${S}/tools/a/b_test.py")\n# tools/c_test.py\n'])
    if planted != {"tools/a/b_test.py"} or unstarted(["tools/a/b_test.py", "tools/c_test.py"], planted) != ["tools/c_test.py is started by nothing"]:
        bad.append("a test nobody starts is not refused: %s" % sorted(planted))
    for line in bad:
        print("test_lists_test: " + line)
    print("test_lists_test: %s (%d Python tests, %d crates)" % ("FAIL" if bad else "pass", len(names), len(held)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
