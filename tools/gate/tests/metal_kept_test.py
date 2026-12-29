#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""A kept Metal library is taken only for the bytes it was compiled from (cmake/metal_kept.cmake).

A stand-in compiler that counts its runs, built in a fresh tree each time: the first build compiles, the second takes the
kept files; a changed input, another salt and a changed or missing kept file compile again. Without a folder the command
runs as it is. Needs cmake and ninja (Visual Studio's on Windows); without them nothing is checked.
"""
import os
import pathlib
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
        print("metal_kept_test: skipped (no cmake or ninja)")
        return 0
    env = {k: v for k, v in os.environ.items() if k != "NEBULA_METAL_PREBUILT"}
    with tempfile.TemporaryDirectory() as temp:
        temp = pathlib.Path(temp)
        source, kept, runs = temp / "project", temp / "kept", temp / "runs"
        source.mkdir()
        text = source / "programs.bin"
        text.write_bytes(b"one")
        (source / "compile.py").write_text(
            "import pathlib, sys\nwith open(sys.argv[1], 'a') as f:\n    f.write('x')\n"
            "data = pathlib.Path(sys.argv[2]).read_bytes()\n"
            "for name in sys.argv[3:]:\n    pathlib.Path(name).write_bytes(data + b' compiled')\n", encoding="utf-8")
        (source / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.22)\nproject(kept NONE)\ninclude("%s/cmake/metal_kept.cmake")\n'
            'set(outputs "${CMAKE_BINARY_DIR}/a.metallib" "${CMAKE_BINARY_DIR}/b.bin")\n'
            'nebula_metal_kept(front INPUTS "%s" OUTPUTS ${outputs} SALT macosx ${SALT})\n'
            'add_custom_command(OUTPUT ${outputs} COMMAND ${front} "%s" "%s/compile.py" "%s" "%s" ${outputs}\n'
            '    DEPENDS "%s" VERBATIM)\nadd_custom_target(made ALL DEPENDS ${outputs})\n'
            % (TREE.as_posix(), text.as_posix(), pathlib.Path(sys.executable).as_posix(), source.as_posix(), runs.as_posix(),
               text.as_posix(), text.as_posix()), encoding="utf-8")

        def build(what, compiles, content=b"one", salt="1", folder=kept):
            tree = tempfile.mkdtemp(dir=temp)
            before = len(runs.read_text()) if runs.exists() else 0
            args = [cmake, "-S", str(source), "-B", tree, "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + pathlib.Path(ninja).as_posix(),
                    "-DSALT=" + salt]
            if folder:
                args.append("-DNEBULA_METAL_PREBUILT=" + folder.as_posix())
            for command in (args, [cmake, "--build", tree]):
                done = subprocess.run(command, capture_output=True, text=True, env=env)
                if done.returncode:
                    check(False, "%s: %s" % (what, (done.stdout + done.stderr)[-600:]))
                    return
            after = len(runs.read_text()) if runs.exists() else 0
            check(after - before == compiles, "%s: %d compile(s), expected %d" % (what, after - before, compiles))
            for name in ("a.metallib", "b.bin"):
                check((pathlib.Path(tree) / name).read_bytes() == content + b" compiled", "%s: %s holds the wrong bytes" % (what, name))
            again = subprocess.run([ninja, "-C", tree, "-n"], capture_output=True, text=True, env=env)
            check("no work to do" in again.stdout, "%s: a second build would compile again: %s" % (what, again.stdout[-300:]))

        build("without a folder", 1, folder=None)
        build("an empty folder", 1)
        build("the same again", 0)
        build("another salt", 1, salt="2")
        text.write_bytes(b"two")
        build("a changed input", 1, b"two")
        build("the changed input again", 0, b"two")
        text.write_bytes(b"one")
        for entry in kept.iterdir():
            (entry / "a.metallib").write_bytes(b"spoiled")
        build("a spoiled entry", 1)
        for entry in kept.iterdir():
            (entry / "stamp").unlink()
        build("an entry without its stamp", 1)
    print("metal_kept_test: %s" % ("%d failure(s)" % len(failed) if failed else "passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
