#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The importer's three libraries go through the build's compiler cache, with their symbols in each object.

nebula_archive_dep (cmake/archive_deps.cmake) is run on a stand-in library that writes down what it was configured with:
a launcher of the variable or of the environment reaches it, with MSVC the debug format a cache can keep (/Z7, not a
shared PDB); without a launcher neither is passed. Needs cmake and ninja; without them nothing is checked.
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
failed = []


def check(held, what):
    if not held:
        failed.append(what)
        print("FAIL " + what)


def tool(name, under):
    visual = list(pathlib.Path("C:/Program Files").glob("Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/%s" % under))
    return str(visual[0]) if visual else shutil.which(name)


def main():
    cmake, ninja = tool("cmake", "CMake/bin/cmake.exe"), tool("ninja", "Ninja/ninja.exe")
    if not cmake or not ninja:
        print("archive_launcher_test: skipped (no cmake or ninja)")
        return 0
    text = (TREE / "cmake/archive_deps.cmake").read_text(encoding="utf-8").replace("\r\n", "\n")
    function = re.search(r"(?ms)^function\(nebula_archive_dep .*?^endfunction\(\)\n", text)
    check(function is not None, "archive_deps.cmake has nebula_archive_dep")
    env = {k: v for k, v in os.environ.items() if k != "CMAKE_C_COMPILER_LAUNCHER"}
    with tempfile.TemporaryDirectory() as temp:
        temp = pathlib.Path(temp)
        stub, outer = temp / "stub", temp / "outer"
        stub.mkdir()
        outer.mkdir()
        (stub / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.22)\nproject(stub NONE)\n'
            'file(WRITE "%s/seen" "launcher=${CMAKE_C_COMPILER_LAUNCHER}\\nformat=${CMAKE_MSVC_DEBUG_INFORMATION_FORMAT}\\n")\n'
            % temp.as_posix(), encoding="utf-8")
        (outer / "function.cmake").write_text(function.group(0) if function else "", encoding="utf-8")
        (outer / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.22)\nproject(outer NONE)\nset(NEBULA_ARCHIVE_PREFIX "${CMAKE_BINARY_DIR}/prefix")\n'
            'set(MSVC ${AS_MSVC})\ninclude(function.cmake)\nnebula_archive_dep(stub "%s")\n' % stub.as_posix(), encoding="utf-8")

        def seen(msvc, variable="", environment=""):
            args = [cmake, "-S", str(outer), "-B", tempfile.mkdtemp(dir=temp), "-G", "Ninja",
                    "-DCMAKE_MAKE_PROGRAM=" + pathlib.Path(ninja).as_posix(), "-DAS_MSVC=" + msvc]
            if variable:
                args.append("-DCMAKE_C_COMPILER_LAUNCHER=" + variable)
            done = subprocess.run(args, capture_output=True, text=True,
                                  env=dict(env, CMAKE_C_COMPILER_LAUNCHER=environment) if environment else env)
            check(done.returncode == 0, "cmake runs: " + done.stderr[-600:])
            return (temp / "seen").read_text(encoding="utf-8").split() if (temp / "seen").exists() else []

        check(seen("ON", variable="sccache") == ["launcher=sccache", "format=Embedded"], "the variable's launcher and /Z7")
        check(seen("ON", environment="sccache") == ["launcher=sccache", "format=Embedded"], "the environment's launcher and /Z7")
        check(seen("OFF", variable="sccache") == ["launcher=sccache", "format="], "another compiler keeps its debug format")
        check(seen("ON") == ["launcher=", "format="], "no launcher, nothing passed")
    print("archive_launcher_test: %s" % ("%d failure(s)" % len(failed) if failed else "passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
