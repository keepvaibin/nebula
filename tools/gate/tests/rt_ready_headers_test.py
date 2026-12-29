#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""A build takes a ready tracer header only when it was made from its own sources (cmake/rt_ready_headers.cmake).

A copy of the shaders and of the two scripts, a header with any bytes, its stamp: taken as it is, also on a checkout with
other line ends; refused after a changed shader, a changed script, a changed or cut header, without a stamp, and for the
other backend. cmake (when there is one) stops its configure on a refused folder.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
COPIED = ("runtime/shaders", "runtime/src/render/rt/rt_bindings.hlsli", "tools/dev/compile_rt_shaders.py", "tools/dev/shader_cache.py",
          "cmake/rt_ready_headers.cmake")
failed = []


def check(held, what):
    if not held:
        failed.append(what)
        print("FAIL " + what)


def main():
    with tempfile.TemporaryDirectory() as temp:
        temp = pathlib.Path(temp)
        tree, ready = temp / "tree", temp / "ready"
        for name in COPIED:
            (tree / name).parent.mkdir(parents=True, exist_ok=True)
            (shutil.copytree if (TREE / name).is_dir() else shutil.copyfile)(TREE / name, tree / name)
        ready.mkdir()
        header = ready / "rt_shaders_spirv.h"
        header.write_bytes(b"// a header\nstatic const int g_rt = 1;\n")
        env = {k: v for k, v in os.environ.items() if k != "RT_SHADER_NONCE"}

        def stamp(*args):
            done = subprocess.run([sys.executable, "-X", "utf8", "-I", "-B", str(tree / "tools/dev/compile_rt_shaders.py"), "stamp", *args, str(ready)],
                                  capture_output=True, text=True, env=env)
            return done.returncode, done.stdout + done.stderr

        check(stamp("spirv")[0] == 1, "a header without a stamp is refused")
        code, said = stamp("--write", "spirv")
        check(code == 0, "the stamp is written: " + said)
        code, said = stamp("spirv")
        check(code == 0, "a header of these sources is taken: " + said)
        check(stamp("dxil")[0] == 1, "a folder without the other backend's header is refused for it")

        shader = tree / "runtime/shaders/rt/rt_bindings.hlsli"
        text = shader.read_bytes().replace(b"\r\n", b"\n")
        shader.write_bytes(text.replace(b"\n", b"\r\n"))
        check(stamp("spirv")[0] == 0, "other line ends are the same source")

        def refused(path, data, what):
            kept = path.read_bytes()
            path.write_bytes(data)
            code, said = stamp("spirv")
            check(code == 1 and "does not fit" in said, "refused after " + what + ": " + said)
            path.write_bytes(kept)

        refused(shader, text + b"// changed\n", "a changed shader file")
        refused(tree / "tools/dev/shader_cache.py", (tree / "tools/dev/shader_cache.py").read_bytes() + b"# changed\n", "a changed script")
        refused(header, header.read_bytes()[:-5], "a cut header")
        check(stamp("spirv")[0] == 0, "and taken again once all is as it was")

        cmake = shutil.which("cmake")
        visual = list(pathlib.Path("C:/Program Files").glob("Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"))
        cmake = str(visual[0]) if visual else cmake
        if cmake:
            project = temp / "project"
            project.mkdir()
            (project / "CMakeLists.txt").write_text(
                'cmake_minimum_required(VERSION 3.22)\nproject(ready NONE)\ninclude("%s/cmake/rt_ready_headers.cmake")\n'
                'nebula_rt_ready_headers(spirv "%s" "%s")\n' % (tree.as_posix(), ready.as_posix(), tree.as_posix()), encoding="utf-8")

            def configure():
                build = tempfile.mkdtemp(dir=temp)
                done = subprocess.run([cmake, "-S", str(project), "-B", build, "-DPython3_EXECUTABLE=" + pathlib.Path(sys.executable).as_posix()],
                                      capture_output=True, text=True, env=env)
                return done.returncode, done.stdout + done.stderr

            code, said = configure()
            check(code == 0, "cmake takes the folder that fits: " + said[-600:])
            header.write_bytes(b"// another\n")
            code, said = configure()
            check(code != 0 and "does not fit" in " ".join(said.split()), "cmake stops on a folder that does not fit: " + said[-600:])
    print("rt_ready_headers_test: %s" % ("%d failure(s)" % len(failed) if failed else "passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
