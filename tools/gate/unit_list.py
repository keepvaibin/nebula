# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""unit_list.py --build DIR --check CHECK [--ctest CTEST]: every test a build folder registers is named by tools/gate/unit-tests.tsv.

    python -X utf8 -I tools/gate/unit_list.py --build <root>/msvc --check unit/windows
    python -X utf8 -I tools/gate/unit_list.py --build <root>/game --check unit/game

The gate counts a whole run of a check against that list (gate.py counted), so a test that was built and never listed makes the check a
fault of the tool at the next landing and nowhere sooner: galaxy_rt_continuity_tests stood so for a day. This asks the build itself
(`ctest --show-only`, which runs nothing) and fails with the names. CTest starts it as a test of its own (CMakeLists.txt,
native/tests/CMakeLists.txt). The other direction, a listed test the build lacks, is counted()'s alone: a build with less switched on
registers fewer tests."""
import argparse
import json
import pathlib
import subprocess
import sys

LIST = pathlib.Path(__file__).resolve().parent / "unit-tests.tsv"


def listed(check, path=LIST):
    """The names unit-tests.tsv gives a check."""
    rows = [l.split("\t") for l in pathlib.Path(path).read_text(encoding="utf-8").splitlines() if l and l[0] != "#"]
    return {r[1] for r in rows[1:] if r[0] == check}


def registered(build, ctest):
    """The names of the tests a configured build folder holds, as ctest says them."""
    said = subprocess.run([ctest, "--show-only=json-v1"], cwd=str(build), capture_output=True, text=True, encoding="utf-8", errors="replace",
                          timeout=300, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0))
    if said.returncode:
        raise SystemExit("unit_list: ctest --show-only ended with %d: %s" % (said.returncode, (said.stderr or said.stdout)[-400:]))
    return {t["name"] for t in json.loads(said.stdout)["tests"]}


def faults(names, known, check):
    """What is wrong: nothing registered or listed is a fault of its own (a check that asks nothing passes anything)."""
    if not names:
        return ["the build registers no test"]
    if not known:
        return ["tools/gate/unit-tests.tsv names no test of %s" % check]
    return ["%s is built and not in tools/gate/unit-tests.tsv (%s)" % (n, check) for n in sorted(names - known)]


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("--build", required=True)
    ap.add_argument("--check", required=True)
    ap.add_argument("--ctest", default="ctest")
    ap.add_argument("--list", default=str(LIST))
    a = ap.parse_args(argv)
    names = registered(a.build, a.ctest)
    bad = faults(names, listed(a.check, a.list), a.check)
    for line in bad:
        print("unit_list: " + line)
    print("unit_list: %s (%d tests of %s)" % ("FAIL" if bad else "pass", len(names), a.check))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
