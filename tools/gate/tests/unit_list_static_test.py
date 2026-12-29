#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""unit_list_static_test.py: tools/gate/unit-tests.tsv names the tests the CMake files register on Windows, no more and no fewer,
read from the files themselves, so that a test added, renamed or removed without its line stops a commit before anything compiles.

    python -X utf8 -I tools/gate/tests/unit_list_static_test.py

tools/gate/unit_list.py asks a configured build the same (ctest --show-only) and stays the word on what a build holds; this one
needs no compiler. It runs the CMake files with a small interpreter: set, list(APPEND), if, foreach, function, include and
add_test. A condition on the system is decided for the gate's Windows machine (SYSTEM); any other condition may hold, so both
branches are read. unit/windows is the root CMakeLists.txt with the test driver the gate's build adds, unit/game is
native/tests/CMakeLists.txt, which is read for Linux and the Mac as well. A test's name this cannot work out, and a CMake file with add_test that neither reads, are faults."""
import functools
import pathlib
import re
import subprocess
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools" / "gate"))
import unit_list  # noqa: E402

TSV = "tools/gate/unit-tests.tsv"
# check -> [(CMake file, the source folder it is read in)]
CHECKS = {"unit/windows": [("CMakeLists.txt", ""), ("tools/test_driver/test_driver.cmake", "")],
          "unit/game": [("native/tests/CMakeLists.txt", "native")]}
# CMake files with tests of builds the gate does not count: the SDL builds' own and the denoiser plug-in's own project.
OTHER = ("platform/sdl/CMakeLists.txt", "tools/nrd_plugin/CMakeLists.txt")
# What each system's build says of itself. The gate counts Windows' runs; native_unit_list_check also runs in the game's tree on
# Linux and the Mac, where a test registered there and not listed would turn it red.
NAMES = ("WIN32", "MSVC", "UNIX", "LINUX", "APPLE", "ANDROID", "IOS", "CMAKE_CROSSCOMPILING")
SYSTEMS = {"Windows": ("WIN32", "MSVC"), "Linux": ("UNIX", "LINUX"), "Darwin": ("UNIX", "APPLE")}
TOKEN = re.compile(r'#\[(=*)\[.*?\]\1\]|#[^\n]*|\[(=*)\[(.*?)\]\2\]|"((?:\\.|[^"\\])*)"|([()])|((?:\\.|[^\s()#"\\])+)', re.S)


@functools.lru_cache(maxsize=None)
def commands(text):
    """[(name, [(argument, quoted)])] of a CMake file's text."""
    out, name, args, depth = [], None, [], 0
    for m in TOKEN.finditer(text):
        quoted, paren, plain = m.group(4), m.group(5), m.group(6)
        if m.group(3) is not None:
            quoted = m.group(3)
        if paren == "(":
            if depth:
                args.append(("(", False))
            depth += 1
        elif paren == ")":
            depth -= 1
            if depth:
                args.append((")", False))
            elif name:
                out.append((name, args))
                name, args = None, []
        elif quoted is not None:
            args.append((quoted, True))
        elif plain is not None:
            if depth:
                args.append((plain, False))
            else:
                name = plain.lower()
    return out


def block_end(cmds, at, opening, closing):
    depth = 0
    for i in range(at, len(cmds)):
        depth += {opening: 1, closing: -1}.get(cmds[i][0], 0)
        if not depth:
            return i
    raise ValueError("%s without %s" % (opening, closing))


class Reader:
    """One check's CMake files, run for the names add_test gives."""

    def __init__(self, read, system):
        self.known = {name: name in SYSTEMS[system] for name in NAMES}
        self.values = {"CMAKE_SYSTEM_NAME": system, "CMAKE_SIZEOF_VOID_P": "8"}
        self.read, self.names, self.files, self.functions, self.faults, self.calls = read, set(), set(), {}, [], set()

    def expand(self, word, scope):
        for _ in range(8):
            if "${" not in word:
                break
            new = re.sub(r"\$\{([\w.+-]+)\}", lambda m: scope.get(m.group(1), m.group(0)), word)
            if new == word:
                break
            word = new
        return word

    def words(self, args, scope):
        out = []
        for text, quoted in args:
            value = self.expand(text, scope)
            out.extend([value] if quoted else [v for v in value.split(";") if v])
        return out

    def condition(self, args, scope):
        """True, False, or None where the file does not say."""
        words = [(self.expand(t, scope), q) for t, q in args]
        at = [0]

        def peek():
            return words[at[0]][0] if at[0] < len(words) and not words[at[0]][1] else None

        def take():
            at[0] += 1
            return words[at[0] - 1]

        def value(word):
            text, quoted = word
            if "${" in text:
                return None
            if not quoted and text in self.values:
                return self.values[text]
            if not quoted and text in scope:
                return scope[text]
            return text if quoted or text.isdigit() else None

        def one():
            if peek() == "(":
                take()
                got = either()
                take()
                return got
            if peek() == "NOT":
                take()
                got = one()
                return None if got is None else not got
            if peek() in ("DEFINED", "TARGET", "COMMAND", "EXISTS", "IS_DIRECTORY", "POLICY", "TEST"):
                take()
                take()
                return None
            left = take()
            if peek() in ("STREQUAL", "EQUAL", "MATCHES", "LESS", "GREATER", "VERSION_LESS", "IN_LIST", "STRLESS"):
                op, right = take()[0], take()
                a, b = value(left), value(right)
                if a is None or b is None or op not in ("STREQUAL", "EQUAL", "MATCHES"):
                    return None
                return bool(re.search(b, a)) if op == "MATCHES" else a == b
            return self.known.get(left[0]) if not left[1] else None

        def both():
            got = one()
            while peek() == "AND":
                take()
                other = one()
                got = False if got is False or other is False else True if got and other else None
            return got

        def either():
            got = both()
            while peek() == "OR":
                take()
                other = both()
                got = True if got is True or other is True else False if got is False and other is False else None
            return got

        return either()

    def file(self, path, scope):
        """Runs one file of the tree in `scope`."""
        text = self.read(path)
        if text is None:
            self.faults.append("%s is not there" % path)
            return
        self.files.add(path)
        kept = scope.get("CMAKE_CURRENT_LIST_DIR")
        folder = path.rpartition("/")[0]
        scope["CMAKE_CURRENT_LIST_DIR"] = "@" + ("/" + folder if folder else "")
        self.run(commands(text), scope, path)
        scope["CMAKE_CURRENT_LIST_DIR"] = kept or scope["CMAKE_CURRENT_LIST_DIR"]

    def run(self, cmds, scope, path):
        i = 0
        while i < len(cmds):
            name, args = cmds[i]
            if name == "if":
                end = block_end(cmds, i, "if", "endif")
                arms, at, depth = [], i, 0
                for j in range(i + 1, end + 1):
                    depth += {"if": 1, "endif": -1}.get(cmds[j][0], 0)
                    if j == end or (not depth and cmds[j][0] in ("elseif", "else")):
                        arms.append((cmds[at], cmds[at + 1:j]))
                        at = j
                for (word, cond), body in arms:
                    got = True if word == "else" else self.condition(cond, scope)
                    if got is not False:
                        self.run(body, scope, path)
                    if got is True:
                        break
                i = end
            elif name == "foreach":
                end = block_end(cmds, i, "foreach", "endforeach")
                words = self.words(args, scope)
                variable, rest = words[0], words[1:]
                if rest[:1] == ["IN"]:
                    items, lists = [], False
                    for word in rest[1:]:
                        if word in ("LISTS", "ITEMS"):
                            lists = word == "LISTS"
                        elif lists:
                            items.extend(v for v in scope.get(word, "${%s}" % word).split(";") if v)
                        else:
                            items.append(word)
                elif rest[:1] == ["RANGE"] and all(n.isdigit() for n in rest[1:]):
                    numbers = [int(n) for n in rest[1:]]
                    start, stop, step = numbers if len(numbers) == 3 else (*numbers, 1) if len(numbers) == 2 else (0, numbers[0], 1)
                    items = [str(n) for n in range(start, stop + 1, step)]
                else:
                    items = rest
                for item in items:
                    scope[variable] = item
                    self.run(cmds[i + 1:end], scope, path)
                i = end
            elif name in ("function", "macro"):
                end = block_end(cmds, i, name, "end" + name)
                self.functions[args[0][0].lower()] = ([a for a, _ in args[1:]], cmds[i + 1:end])
                i = end
            else:
                self.command(name, args, scope, path)
            i += 1

    def command(self, name, args, scope, path):
        words = self.words(args, scope)
        if name == "set" and words:
            values = words[1:]
            for stop in ("CACHE", "PARENT_SCOPE"):
                values = values[:values.index(stop)] if stop in values else values
            scope[words[0]] = ";".join(values)
        elif name == "list" and words[:1] == ["APPEND"]:
            scope[words[1]] = ";".join([v for v in scope.get(words[1], "").split(";") if v] + words[2:])
        elif name == "execute_process" and "galaxy_judge_groups" in words:
            # CMake asks tools/verify/v2_judges/groups.py for them; so does this.
            said = {"__file__": str(TREE / "tools/verify/v2_judges/groups.py"), "__name__": "groups"}
            exec(compile(self.read("tools/verify/v2_judges/groups.py"), "groups.py", "exec"), said)
            scope["galaxy_judge_groups"] = ";".join(said["groups"]())
        elif name == "include" and words:
            target = words[0][2:] if words[0].startswith("@/") else words[0]
            if not target.startswith("@") and "${" not in target:
                base = scope["CMAKE_CURRENT_SOURCE_DIR"][2:]
                for candidate in (target, base + "/" + target if base else target):
                    if target.endswith((".cmake", ".txt")) and self.read(candidate) is not None:
                        self.file(candidate, scope)
                        break
        elif name == "cmake_parse_arguments":
            prefix, options, one, multi = words[0], args[1][0].split(";"), args[2][0].split(";"), args[3][0].split(";")
            found, key = {}, None
            for word in words[4:]:
                if word in options + one + multi and word:
                    key = word
                    found[key] = []
                elif key:
                    found[key].append(word)
            for key in options + one + multi:
                if key:
                    scope["%s_%s" % (prefix, key)] = ";".join(found.get(key, []))
        elif name == "add_test" and words:
            test = words[words.index("NAME") + 1] if words[0] == "NAME" else words[0]
            if "${" in test or "$<" in test:
                self.faults.append("%s: the name %s cannot be read from the file (tools/gate/tests/unit_list_static_test.py)" % (path, test))
            else:
                self.names.add(test)
        elif name in self.functions and name not in self.calls:  # a function that calls itself walks folders, it adds no test
            self.calls.add(name)
            params, body = self.functions[name]
            inner = dict(scope)
            inner.update(zip(params, words))
            inner["ARGN"] = ";".join(words[len(params):])
            self.run(body, inner, path)
            self.calls.remove(name)


@functools.lru_cache(maxsize=None)
def clean_run(check, system):
    return run_check(check, on_disk, system)


def registered(check, read, system="Windows"):
    """(names, files read, faults) of one check's CMake files; the tree's own run is kept for a change it does not read."""
    clean = clean_run(check, system)
    if all(read(path) == on_disk(path) for path in clean[1]):
        return clean
    return run_check(check, read, system)


def run_check(check, read, system):
    reader = Reader(read, system)
    for path, source in CHECKS[check]:
        here = "@" + ("/" + source if source else "")
        reader.file(path, {"CMAKE_CURRENT_SOURCE_DIR": here, "CMAKE_SOURCE_DIR": "@", "galaxy_root": "@",
                           "nebula_root": "@", "CMAKE_BINARY_DIR": "@/build", "CMAKE_CURRENT_BINARY_DIR": "@/build"})
    return reader.names, reader.files, reader.faults


def cmake_files():
    """Every tracked CMake file that is not a library's own."""
    said = subprocess.run(["git", "ls-files", "-z", "--", "*CMakeLists.txt", "*.cmake", ":!third_party"], cwd=TREE, capture_output=True,
                          check=True, encoding="utf-8").stdout
    return [p for p in said.split("\0") if p]


@functools.lru_cache(maxsize=None)
def on_disk(path):
    there = TREE / path
    return there.read_text(encoding="utf-8") if there.is_file() else None


def tree_read(changed={}):
    def read(path):
        return changed[path] if path in changed else on_disk(path)
    return read


def faults(read, files):
    """What is wrong with the list, as `read` gives the tree."""
    rows = [l.split("\t") for l in read(TSV).splitlines() if l and l[0] != "#"][1:]
    out, seen = [], set()
    for check in sorted({r[0] for r in rows} - set(CHECKS)):
        out.append("%s names the check %s, which no CMake file is read for" % (TSV, check))
    for row in rows:
        if tuple(row) in seen:
            out.append("%s names %s of %s twice" % (TSV, row[1], row[0]))
        seen.add(tuple(row))
    read_files = set()
    for check in CHECKS:
        names, used, wrong = registered(check, read)
        read_files |= used
        out.extend(wrong)
        known = {r[1] for r in rows if r[0] == check}
        out.extend("%s is registered and not in %s (%s)" % (n, TSV, check) for n in sorted(names - known))
        out.extend("%s of %s is in %s and no CMake file registers it" % (n, check, TSV) for n in sorted(known - names))
    for system in ("Linux", "Darwin"):
        names = registered("unit/game", read, system)[0]
        out.extend("%s is registered on %s and not in %s (unit/game): native_unit_list_check would be red there" % (n, system, TSV)
                   for n in sorted(names - {r[1] for r in rows if r[0] == "unit/game"}))
    for path in files:
        if path not in read_files and path not in OTHER and any(n == "add_test" for n, _ in commands(read(path) or "")):
            out.append("%s registers tests and tools/gate/tests/unit_list_static_test.py does not read it" % path)
    return out


def main():
    failures = []

    def check(ok, what):
        if not ok:
            failures.append(what)

    files = cmake_files()
    clean = tree_read()
    failures += faults(clean, files)
    for name in CHECKS:
        check(len(unit_list.listed(name)) > 100, "fewer than 100 tests of %s are listed" % name)

    # Each planted fault is refused, with the words that name it.
    tsv = clean(TSV)

    def planted(what, changed, *words, extra=()):
        said = faults(tree_read(changed), files + list(extra))
        check(all(any(w in line for line in said) for w in words) and said, "planted, %s: %s" % (what, said[:4]))

    def edit(path, old, new):
        text = clean(path)
        check(old in text, "planted: %s no longer holds %r" % (path, old))
        return {path: text.replace(old, new, 1)}

    row = "unit/game\tnative_mii_part_look_tests\n"
    planted("a built test left out of the list (run 52414926054)", edit(TSV, row, ""), "native_mii_part_look_tests is registered and not in")
    planted("an orphan row", {TSV: tsv + "unit/windows\tgalaxy_gone_tests\n"}, "galaxy_gone_tests of unit/windows is in")
    planted("a renamed row", edit(TSV, row, "unit/game\tnative_mii_looks_tests\n"), "native_mii_part_look_tests is registered and not in",
            "native_mii_looks_tests of unit/game is in")
    planted("a row twice", {TSV: tsv + row}, "twice")
    units = "cmake/unit_tests.cmake"
    planted("a test added", {units: clean(units) + "galaxy_test(galaxy_new_tests SOURCES a.cpp)\n"}, "galaxy_new_tests is registered and not in")
    planted("tests added in a loop, with arguments", {units: clean(units) + (
        "foreach(part one two)\n  add_test(NAME galaxy_split_${part}_tests COMMAND galaxy_split_tests ${part})\nendforeach()\n")},
        "galaxy_split_one_tests is registered", "galaxy_split_two_tests is registered")
    planted("tests added by number", {units: clean(units) + (
        "foreach(part RANGE 1 2)\n  add_test(NAME galaxy_split_${part}_tests COMMAND galaxy_split_tests ${part})\nendforeach()\n")},
        "galaxy_split_1_tests is registered", "galaxy_split_2_tests is registered")
    planted("a name no file says", {units: clean(units) + "galaxy_test(galaxy_${NOBODY}_tests SOURCES a.cpp)\n"}, "cannot be read")
    planted("a test file nothing reads", {"cmake/new_tests.cmake": "add_test(NAME galaxy_new_tests COMMAND x)\n"},
            "does not read it", extra=["cmake/new_tests.cmake"])
    # What another system alone registers asks for no line here; either branch of a condition the file does not decide may hold.
    linux = {units: clean(units) + "if(NOT WIN32 AND NOT ANDROID)\n  galaxy_test(galaxy_posix_only_tests SOURCES a.cpp)\nendif()\n"}
    check(not faults(tree_read(linux), files), "a test of Linux alone asks for a line of unit/windows")
    planted("a test behind an option", {units: clean(units) + "if(NEBULA_SOMETHING)\n  galaxy_test(galaxy_opt_tests SOURCES a.cpp)\nendif()\n"},
            "galaxy_opt_tests is registered")
    native = "native/tests/CMakeLists.txt"
    planted("a game test of Linux alone", {native: clean(native) + "if(NOT WIN32)\n  native_test(native_posix_tests SOURCES a.cpp)\nendif()\n"},
            "native_posix_tests is registered on Linux")
    for line in failures:
        print("unit_list_static_test: " + line)
    print("unit_list_static_test: %s" % ("FAIL" if failures else "pass"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
