# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""suite_whole_test.py: every test folder beside a suite.json is in that suite or another list, and every name of a suite is a test folder.

    python -X utf8 -I tools/gate/tests/suite_whole_test.py

A folder that no suite names is played by no check and nothing says so (four of tests/engine were, audit D-18). The mods' tests have no
suite: their runner reads the folders."""
import json
import pathlib
import sys
import tempfile

# Tests that only a person or one tool starts, and which: they are no part of a check, on purpose.
BY_HAND = {
    "tests/android/overlay-60": "the frame overlay's watch on a tablet (docs/plan/native/05-NATIVE-LANE-G.md)",
    "tests/android/overlay-120": "the frame overlay's watch on a tablet (docs/plan/native/05-NATIVE-LANE-G.md)",
    "tests/pace/restart-120": "tools/perf/restart_window.py",
}
TREE = pathlib.Path(__file__).resolve().parents[3]


def words(value):
    """Every name and text of a JSON value."""
    if isinstance(value, dict):
        return set(value) | set().union(*map(words, value.values()))
    return set().union(*map(words, value)) if isinstance(value, list) else {value} if isinstance(value, str) else set()


def faults(suite, by_hand=()):
    """What a suite.json and the folders beside it do not agree on. The folder's other lists (tests/pace/gate.json) name tests too."""
    lists = [words(json.loads(p.read_text(encoding="utf-8"))) for p in suite.parent.glob("*.json") if p != suite]
    other = set(by_hand).union(*lists)
    named = json.loads(suite.read_text(encoding="utf-8"))["tests"]
    there = {p.parent.name for p in suite.parent.glob("*/test.json")}
    return (["%s is in no suite" % n for n in sorted(there - set(named) - other)] + ["%s has no test.json" % n for n in sorted(set(named) - there)]
            + ["%s is named twice" % n for n in sorted({n for n in named if named.count(n) > 1})])


def main():
    bad, suites = [], sorted((TREE / "tests").glob("*/suite.json"))
    if len(suites) < 5:
        bad.append("only %d suites were found" % len(suites))
    for suite in suites:
        bad += ["%s: %s" % (suite.relative_to(TREE).as_posix(), f) for f in faults(suite, {n.rsplit("/", 1)[1] for n in BY_HAND if (TREE / n).parent == suite.parent})]
    bad += ["%s is not there any more" % n for n in BY_HAND if not (TREE / n / "test.json").is_file()]
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        (folder / "other.json").write_text('{"runs": [{"test": "elsewhere"}]}', encoding="utf-8")
        for name in ("a", "left-out", "elsewhere"):
            (folder / name).mkdir()
            (folder / name / "test.json").write_text("{}", encoding="utf-8")
        (folder / "suite.json").write_text('{"tests": ["a", "a", "gone"]}', encoding="utf-8")
        if faults(folder / "suite.json") != ["left-out is in no suite", "gone has no test.json", "a is named twice"]:
            bad.append("a suite that leaves a folder out is not refused: %s" % faults(folder / "suite.json"))
    for line in bad:
        print("suite_whole_test: " + line)
    print("suite_whole_test: %s (%d suites)" % ("FAIL" if bad else "pass", len(suites)))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
