#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""NEBULA_VERSION goes to the sources that read it and to no other (cmake/nebula_version.cmake).

- Every source that reads it is in that list, and every file of the list reads it: a source that reads it without the
  definition would fail its compile on an unknown name, late and on one platform at a time.
- No header reads it: each unit that included it would need the definition.
- Nothing defines it for a whole project or a target: every new version number would then compile every unit again, and
  no compiler cache could answer.
- Each project that builds one of the sources calls nebula_version_define().
"""
import pathlib
import re
import subprocess
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
MODULE = "cmake/nebula_version.cmake"
# The projects that compile one of the sources, each in the folder of its own targets.
CALLERS = ("CMakeLists.txt", "native/CMakeLists.txt", "platform/sdl/CMakeLists.txt", "platform/apple/metal.cmake", "tests/unit/CMakeLists.txt")
SOURCE = (".c", ".cc", ".cpp", ".m", ".mm", ".h", ".hh", ".hpp", ".inl", ".inc", ".rc")
HEADER = (".h", ".hh", ".hpp", ".inl", ".inc")


def code(text):
    """the C text without its comments"""
    return re.sub(r'("(?:\\.|[^"\\\n])*")|//[^\n]*|/\*.*?\*/', lambda m: m.group(1) or " ", text, flags=re.S)


def listed(module):
    found = re.search(r"set\(sources\n(.*?)\)\n", module, re.S)
    return found.group(1).split() if found else []


def faults(files):
    """files: {path: text} of the tree's sources and CMake files"""
    out = []
    names = listed(files.get(MODULE, ""))
    if not names:
        return ["%s has no list of sources" % MODULE]
    readers = {path for path, text in files.items()
               if path.endswith(SOURCE) and not path.startswith("third_party/") and re.search(r"\bNEBULA_VERSION\b", code(text))}
    for path in sorted(readers):
        if path.endswith(HEADER):
            out.append("%s is a header and reads NEBULA_VERSION: only the sources in %s are given it; read it in one of them" % (path, MODULE))
        elif path not in names:
            out.append("%s reads NEBULA_VERSION and is not in %s's list: its compile would not have it. Add it there" % (path, MODULE))
    out += ["%s is in %s's list and does not read NEBULA_VERSION" % (path, MODULE) for path in names if path not in readers]
    for path, text in sorted(files.items()):
        name = path.rsplit("/", 1)[-1]
        if path != MODULE and (name == "CMakeLists.txt" or name.endswith((".cmake", ".gradle.kts", ".ps1", ".sh"))) and not path.startswith(
                ("third_party/", "tools/gate/tests/")):
            plain = "\n".join(line for line in text.split("\n") if not line.lstrip().startswith(("#", "//")))
            if re.search(r"(?<![@\w])NEBULA_VERSION=", plain) and (name == "CMakeLists.txt" or name.endswith(".cmake") or "-DNEBULA_VERSION=" in plain):
                out.append("%s defines NEBULA_VERSION itself: %s alone gives it, to the sources that read it" % (path, MODULE))
    out += ["%s does not call nebula_version_define()" % path for path in CALLERS
            if not re.search(r"(?m)^\s*nebula_version_define\(", files.get(path, ""))]
    return out


def tree_files(tree):
    listing = subprocess.run(["git", "-C", str(tree), "ls-files", "-z", "-co", "--exclude-standard"], capture_output=True, check=True)
    out = {}
    for path in listing.stdout.decode("utf-8").split("\0"):
        name = path.rsplit("/", 1)[-1]
        wanted = name == "CMakeLists.txt" or name.endswith(SOURCE + (".cmake", ".gradle.kts", ".ps1", ".sh"))
        if wanted and not path.startswith("third_party/") and (tree / path).is_file():
            out[path] = (tree / path).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
    return out


def main():
    files = tree_files(TREE)
    wrong = faults(files)

    def planted(what, changed, word):
        said = faults({**files, **changed})
        if not any(word in line for line in said):
            wrong.append("planted: %s is not refused (%s)" % (what, said))

    planted("a source that reads it outside the list", {"runtime/src/planted.cpp": "const char* v = NEBULA_VERSION;\n"}, "is not in")
    planted("a header that reads it", {"runtime/include/planted.h": "const char* v = NEBULA_VERSION;\n"}, "is a header")
    planted("a listed source that no longer reads it", {"runtime/src/mod_log.cpp": "// NEBULA_VERSION\n"}, "does not read")
    planted("a definition for a whole project", {"native/CMakeLists.txt": files["native/CMakeLists.txt"] + 'add_compile_definitions(NEBULA_VERSION="1")\n'},
            "defines NEBULA_VERSION itself")
    planted("a project that does not call it", {"platform/sdl/CMakeLists.txt": files["platform/sdl/CMakeLists.txt"].replace("nebula_version_define()", "")},
            "does not call")
    for line in wrong:
        print("FAIL " + line)
    print("version_scope_test: %s" % ("%d failure(s)" % len(wrong) if wrong else "passed"))
    return 1 if wrong else 0


if __name__ == "__main__":
    sys.exit(main())
