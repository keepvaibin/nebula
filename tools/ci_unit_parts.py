#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The Windows unit tests shared between several of GitHub's runners (.github/workflows/check.yml, windows and windows-unit).

    ci_unit_parts.py programs BUILD       builds everything the default build makes but the unit tests' own programs
    ci_unit_parts.py check BUILD          runs the tests that read the renderers' own programs, which only `programs` builds
    ci_unit_parts.py build BUILD K N      builds what part K of N needs: its tests' programs, and every helper beside them
    ci_unit_parts.py test BUILD K N       runs part K of N (of the other tests K, K+N, K+2N, ...), one at a time
    ci_unit_parts.py list BUILD N         what each part has, without building

BUILD is a configured Ninja build. Linking the renderers' test programs is most of the time, so a part builds only its own. Nothing is
lost between the parts: every test is in exactly one or is run by `check`, every target of the default build is built by `programs` or by a
part, and a test whose program is not there fails.
"""
import pathlib
import re
import subprocess
import sys

# The programs themselves: linked in the programs' job alone, where the tests that name one of them run.
PROGRAMS = ("nebula.exe", "nebulavk.exe", "nebulad11.exe")


def read_tests(text, build):
    """([(name, its program in BUILD or None)] of a CTestTestfile.cmake, in its order; [the names of those that read one of PROGRAMS])"""
    found, reads = [], []
    for m in re.finditer(r'(?m)^add_test\((?:\[=*\[(.*?)\]=*\]|"([^"]*)"|(\S+))\s+(.*)\)$', text):
        name = next(g for g in m.groups()[:3] if g is not None)
        first = re.match(r'"((?:[^"\\]|\\.)*)"|(\S+)', m.group(4))
        program = (first.group(1) or first.group(2)).replace("\\", "/")
        top = build.as_posix().rstrip("/") + "/"
        if any(top.lower() + p in m.group(4).replace("\\", "/").lower() for p in PROGRAMS):
            reads.append(name)
        else:
            found.append((name, program[len(top):] if program.lower().startswith(top.lower()) else None))
    return found, reads


def read_all(said):
    """The inputs of the default build, from `ninja -t query all`."""
    inputs = re.search(r"(?ms)^  input: \S+\n(.*?)(?=^  \S|\Z)", said)
    return [line.strip().replace("\\", "/") for line in inputs.group(1).splitlines() if line.strip()] if inputs else []


def share(tests, everything, parts):
    """(the targets of `programs`, [the targets of each part])"""
    own = {program.lower() for _, program in tests if program}
    there = {t.lower() for t in everything}
    lost = sorted(p for p in own if p not in there)
    if lost:
        raise SystemExit("ci_unit_parts.py: tests start programs the default build does not make: %s" % ", ".join(lost[:5]))
    programs = [t for t in everything if t.lower() not in own]
    helpers = [t for t in programs if t.lower() not in PROGRAMS]
    each = []
    for part in range(parts):
        mine = {program.lower() for _, program in tests[part::parts] if program}
        each.append(helpers + [t for t in everything if t.lower() in mine])
    return programs, each


def main(args):
    kinds = {"programs": 2, "check": 2, "build": 4, "test": 4, "list": 3}
    if not args or len(args) != kinds.get(args[0], -1):
        sys.exit(__doc__.split("\n\n")[1])
    kind, build = args[0], pathlib.Path(args[1]).resolve()
    tests, reads = read_tests((build / "CTestTestfile.cmake").read_text(encoding="utf-8"), build)
    # ctest counts -I's numbers over what -E leaves.
    others = ["-E", "^(%s)$" % "|".join(map(re.escape, reads))] if reads else []
    ctest = ["ctest", "--test-dir", str(build)]
    run = ["--output-on-failure", "--no-tests=error", "--timeout", "600"]
    if kind == "check":
        return subprocess.run(ctest + ["-R", others[1]] + run).returncode if reads else 0
    if kind == "test":
        return subprocess.run(ctest + others + ["-I", "%d,,%d" % (int(args[2]), int(args[3]))] + run).returncode
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    ninja = re.search(r"(?m)^CMAKE_MAKE_PROGRAM:\w+=(.*)$", cache).group(1)
    everything = read_all(subprocess.run([ninja, "-C", str(build), "-t", "query", "all"], capture_output=True, text=True, encoding="utf-8").stdout)
    # ctest's own list, which its numbers come from: the same tests in the same order, or a part would build other programs than it runs.
    said = subprocess.run(ctest + others + ["-N"], capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
    if not everything or [name for name, _ in tests] != re.findall(r"(?m)^\s*Test\s+#\d+: (\S+)", said):
        raise SystemExit("ci_unit_parts.py: the default build (%d targets) or the list of tests (%d) does not read" % (len(everything), len(tests)))
    parts = int(args[-1]) if kind != "programs" else 1
    programs, each = share(tests, everything, parts)
    if kind == "list":
        print("%d targets, %d tests; programs: %d targets, and the tests %s" % (len(everything), len(tests) + len(reads), len(programs), reads))
        for at, targets in enumerate(each):
            print("part %d: %d tests, %d targets" % (at + 1, len(tests[at::parts]), len(targets)))
        return 0
    targets = programs if kind == "programs" else each[int(args[2]) - 1]
    print("%d of the default build's %d targets" % (len(targets), len(everything)), flush=True)
    return subprocess.run(["cmake", "--build", str(build), "--target", *targets]).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
