# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""unit_list_test.py: tools/gate/unit_list.py refuses a built test the list does not name, a build with no test and a check with no
name, and passes a build the list covers. No build and no ctest: the names are planted.

    python -X utf8 -I tools/gate/tests/unit_list_test.py
"""
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import unit_list  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def main():
    check(unit_list.faults({"a", "b"}, {"a", "b", "only_listed"}, "unit/windows") == [], "a build the list covers is refused")
    check(unit_list.faults({"a", "new_one"}, {"a"}, "unit/windows") == ["new_one is built and not in tools/gate/unit-tests.tsv (unit/windows)"],
          "a built test the list lacks passes")
    check(unit_list.faults(set(), {"a"}, "unit/windows") == ["the build registers no test"], "an empty build passes")
    check(unit_list.faults({"a"}, set(), "unit/nothing") == ["tools/gate/unit-tests.tsv names no test of unit/nothing"], "a check with no name passes")
    with tempfile.TemporaryDirectory() as folder:
        table = pathlib.Path(folder) / "list.tsv"
        table.write_text("# a comment\ncheck\tname\nunit/windows\ta\nunit/game\tb\n", encoding="utf-8")
        check(unit_list.listed("unit/windows", table) == {"a"}, "the names of one check are not read")
    for name in ("unit/windows", "unit/game"):
        check(len(unit_list.listed(name)) > 100, "the tree's list names fewer than 100 tests of %s" % name)
    for line in failures:
        print("unit_list_test: " + line)
    print("unit_list_test: %s" % ("FAIL" if failures else "pass"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
