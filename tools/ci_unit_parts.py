#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The Windows unit tests shared between several of GitHub's runners (.github/workflows/check.yml, windows and windows-unit).

    ci_unit_parts.py programs BUILD NAME    builds one renderer's program (NAME: Nebula, NebulaVk or NebulaD11); NebulaD11's job
                                            also builds everything else the default build makes but the unit tests' own programs
    ci_unit_parts.py check BUILD NAME       runs the tests that read NAME's program, which only `programs` builds
    ci_unit_parts.py build BUILD K N        builds what part K of N needs: its tests' programs, and every helper beside them
    ci_unit_parts.py test BUILD K N         runs part K of N, one test at a time (the settings' walk in parts side by side)
    ci_unit_parts.py list BUILD N           what each part has, without building

BUILD is a configured Ninja build. Linking the programs is most of the time, so each job links only its own. Nothing is lost between the
jobs: every test is in exactly one part or is run by `check`, every target of the default build is built by a renderer's job or by a part,
and a test whose program is not there fails. The parts are dealt by the tests' measured seconds (SECONDS).
"""
import pathlib
import re
import subprocess
import sys

# The programs themselves: linked in the programs' job alone, where the tests that name one of them run.
PROGRAMS = ("nebula.exe", "nebulavk.exe", "nebulad11.exe")
# The one whose job builds the rest.
REST = "nebulad11.exe"
# A test that reads every renderer's program: no job has all three, and each renderer's job runs the same script on its own in a step of
# check.yml. Any other test that reads two programs is refused.
BY_A_STEP = ("galaxy_win7_imports_check",)
# The longest tests' seconds on GitHub's windows-2022 (run 52414926054, 2026-12-28); any other counts USUAL.
SECONDS = {"galaxy_render_config_tests": 121, "galaxy_menu_walk_tests": 70, "galaxy_mods_tests": 51, "galaxy_rt_reference_tests": 46,
           "galaxy_rt_reuse_tests": 39, "galaxy_rt_emitters_tests": 24, "galaxy_save_transfer_tests": 22, "galaxy_speaker_law_tests": 19,
           "galaxy_water_tests": 19, "galaxy_crash_watch_tests": 18, "galaxy_audio_device_tests": 16, "galaxy_achievements_tests": 16}
USUAL = 2
# The settings' walk (cmake/unit_tests.cmake): these wait for the disk, so ctest runs them side by side, all in one part. Their seconds
# there are a guess until a run has them.
TOGETHER = "galaxy_settings_transaction_"
TOGETHER_SECONDS = 100


def read_tests(text, build):
    """([(name, its program in BUILD, or the test program its script is given, or None)] of a CTestTestfile.cmake, in its order; [the names of those that read one of PROGRAMS])"""
    found, reads, given = [], [], {}
    for m in re.finditer(r'(?m)^add_test\((?:\[=*\[(.*?)\]=*\]|"([^"]*)"|(\S+))\s+(.*)\)$', text):
        name = next(g for g in m.groups()[:3] if g is not None)
        first = re.match(r'"((?:[^"\\]|\\.)*)"|(\S+)', m.group(4))
        program = (first.group(1) or first.group(2)).replace("\\", "/")
        top = build.as_posix().rstrip("/") + "/"
        words = [(w or v).replace("\\", "/") for w, v in re.findall(r'"((?:[^"\\]|\\.)*)"|(\S+)', m.group(4))]
        if any(top.lower() + p in m.group(4).replace("\\", "/").lower() for p in PROGRAMS):
            reads.append(name)
        else:
            found.append((name, program[len(top):] if program.lower().startswith(top.lower()) else None))
            given[name] = [w[len(top):] for w in words[1:] if w.lower().startswith(top.lower())]
    # A script that is given another test's own program needs it built in its part: no other part's is there.
    own = {program.lower() for _, program in found if program}
    return [(name, program or next((g for g in given[name] if g.lower() in own), None)) for name, program in found], reads


def read_all(said):
    """The inputs of the default build, from `ninja -t query all`."""
    inputs = re.search(r"(?ms)^  input: \S+\n(.*?)(?=^  \S|\Z)", said)
    return [line.strip().replace("\\", "/") for line in inputs.group(1).splitlines() if line.strip()] if inputs else []


def deal(tests, parts):
    """[the (name, program) of each part], the longest first to the part with the least so far; TOGETHER's tests are one."""
    walk = [t for t in tests if t[0].startswith(TOGETHER)]
    cards = ([(TOGETHER_SECONDS, walk)] if walk else []) + [(SECONDS.get(t[0], USUAL), [t]) for t in tests if t not in walk]
    each, load = [[] for _ in range(parts)], [0] * parts
    for seconds, cards_tests in sorted(cards, key=lambda card: -card[0]):
        at = load.index(min(load))
        each[at] += cards_tests
        load[at] += seconds
    return each


def share(tests, everything, parts):
    """({renderer's program: the targets of its job}, [the targets of each part])"""
    own = {program.lower() for _, program in tests if program}
    there = {t.lower() for t in everything}
    lost = sorted(p for p in own if p not in there)
    if lost:
        raise SystemExit("ci_unit_parts.py: tests start programs the default build does not make: %s" % ", ".join(lost[:5]))
    helpers = [t for t in everything if t.lower() not in own and t.lower() not in PROGRAMS]
    jobs = {name: [t for t in everything if t.lower() == name] for name in PROGRAMS}
    jobs[REST] = helpers + jobs[REST]
    each = []
    for dealt in deal(tests, parts):
        mine = {program.lower() for _, program in dealt if program}
        each.append(helpers + [t for t in everything if t.lower() in mine])
    return jobs, each


def reading(text, build, reads, name):
    """The tests of `reads` for the job that has the program `name` alone."""
    top = build.as_posix().rstrip("/").lower() + "/"
    mine = []
    for line in text.splitlines():
        m = re.match(r'add_test\((?:\[=*\[(.*?)\]=*\]|"([^"]*)"|(\S+))\s', line)
        test = m and next(g for g in m.groups() if g is not None)
        if test not in reads or test in BY_A_STEP:
            continue
        named = [p for p in PROGRAMS if top + p in line.replace("\\", "/").lower()]
        if len(named) > 1:
            raise SystemExit("ci_unit_parts.py: %s reads %s, and each renderer's job builds one: give it a test for each, or a step" % (test, " and ".join(named)))
        if named == [name]:
            mine.append(test)
    return mine


def main(args):
    kinds = {"programs": 3, "check": 3, "build": 4, "test": 4, "list": 3}
    if not args or len(args) != kinds.get(args[0], -1) or (args[0] in ("programs", "check") and args[2].lower() + ".exe" not in PROGRAMS):
        sys.exit(__doc__.split("\n\n")[1])
    kind, build = args[0], pathlib.Path(args[1]).resolve()
    text = (build / "CTestTestfile.cmake").read_text(encoding="utf-8")
    tests, reads = read_tests(text, build)
    ctest = ["ctest", "--test-dir", str(build)]
    run = ["--output-on-failure", "--no-tests=error", "--timeout", "600"]

    def named(names):
        return ["-R", "^(%s)$" % "|".join(map(re.escape, names))]

    if kind == "check":
        mine = reading(text, build, reads, args[2].lower() + ".exe")
        return subprocess.run(ctest + named(mine) + run).returncode if mine else 0
    if kind == "test":
        dealt = [name for name, _ in deal(tests, int(args[3]))[int(args[2]) - 1]]
        alone = [name for name in dealt if not name.startswith(TOGETHER)]
        side = [name for name in dealt if name.startswith(TOGETHER)]
        codes = [subprocess.run(ctest + named(names) + run + more).returncode for names, more in ((alone, []), (side, ["-j", "8"])) if names]
        return next((code for code in codes if code), 0)
    cache = (build / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    ninja = re.search(r"(?m)^CMAKE_MAKE_PROGRAM:\w+=(.*)$", cache).group(1)
    everything = read_all(subprocess.run([ninja, "-C", str(build), "-t", "query", "all"], capture_output=True, text=True, encoding="utf-8").stdout)
    # ctest's own list: the same tests as read here, or a part would build other programs than it runs.
    said = subprocess.run(ctest + ["-N"], capture_output=True, text=True, encoding="utf-8", errors="replace").stdout
    if not everything or sorted([name for name, _ in tests] + reads) != sorted(re.findall(r"(?m)^\s*Test\s+#\d+: (\S+)", said)):
        raise SystemExit("ci_unit_parts.py: the default build (%d targets) or the list of tests (%d) does not read" % (len(everything), len(tests)))
    jobs, each = share(tests, everything, int(args[-1]) if kind != "programs" else 1)
    if kind == "list":
        print("%d targets, %d tests; the tests that read the programs: %s" % (len(everything), len(tests) + len(reads), reads))
        for name, targets in jobs.items():
            print("%s: %d targets" % (name, len(targets)))
        for at, (dealt, targets) in enumerate(zip(deal(tests, len(each)), each)):
            print("part %d: %d tests, %d targets" % (at + 1, len(dealt), len(targets)))
        return 0
    targets = jobs[args[2].lower() + ".exe"] if kind == "programs" else each[int(args[2]) - 1]
    print("%d of the default build's %d targets" % (len(targets), len(everything)), flush=True)
    return subprocess.run(["cmake", "--build", str(build), "--target", *targets]).returncode


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
