#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Kept FidelityFX libraries are taken only when whole and made from these inputs (cmake/fidelityfx_prebuilt.cmake).

A copy of the CMake files and the names header, libraries with any bytes, kept and asked for again: taken, also with other
line ends; refused after another compiler, a changed input, a changed or missing library and without the stamp. The
Vulkan set alone follows the names header. Needs cmake (Visual Studio's on Windows); without it nothing is checked.
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
HEADER = "runtime/src/render/vk/ffx_vk_names.h"
failed = []


def check(held, what):
    if not held:
        failed.append(what)
        print("FAIL " + what)


def main():
    visual = list(pathlib.Path("C:/Program Files").glob("Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe"))
    cmake = str(visual[0]) if visual else shutil.which("cmake")
    if not cmake:
        print("ffx_prebuilt_test: skipped (no cmake)")
        return 0
    with tempfile.TemporaryDirectory() as temp:
        temp = pathlib.Path(temp)
        root, kept, built = temp / "root", temp / "kept", temp / "built"
        (root / "cmake").mkdir(parents=True)
        for source in [*(TREE / "cmake").glob("fidelityfx*.cmake"), TREE / "cmake/nebula_options.cmake",
                       TREE / "cmake/vulkan_deps.cmake", TREE / "cmake/vulkan_headers.cmake"]:
            shutil.copyfile(source, root / "cmake" / source.name)
        (root / HEADER).parent.mkdir(parents=True)
        shutil.copyfile(TREE / HEADER, root / HEADER)
        built.mkdir()
        (built / "a.lib").write_bytes(b"a")
        (built / "b.lib").write_bytes(b"b")
        script = temp / "ask.cmake"
        script.write_text(
            'include("%s/cmake/fidelityfx_prebuilt.cmake")\nset(NEBULA_FFX_PREBUILT "%s")\n'
            'set(CMAKE_CXX_COMPILER_ID MSVC)\nset(CMAKE_CXX_COMPILER_VERSION "${COMPILER}")\nnebula_ffx_inputs(${KIND} inputs)\n'
            'if(KEEP)\n    nebula_ffx_prebuilt_keep(${KIND} "${inputs}" "%s/a.lib" "%s/b.lib")\nendif()\n'
            'nebula_ffx_prebuilt_fits(${KIND} "${inputs}" fits a.lib b.lib)\nmessage("fits=${fits}")\n'
            % (root.as_posix(), kept.as_posix(), built.as_posix(), built.as_posix()), encoding="utf-8")

        def fits(kind, keep=False, compiler="19.44"):
            done = subprocess.run([cmake, "-DKIND=" + kind, "-DKEEP=%d" % keep, "-DCOMPILER=" + compiler, "-P", str(script)],
                                  capture_output=True, text=True)
            check(done.returncode == 0, "cmake runs: " + done.stderr[-600:])
            return "fits=TRUE" in done.stderr

        check(not fits("dx12"), "an empty folder is refused")
        for kind in ("dx12", "vk"):
            check(fits(kind, keep=True), "what was just kept is taken: " + kind)
            check(fits(kind), "and again: " + kind)
            check(not fits(kind, compiler="19.45"), "another compiler is refused: " + kind)

        def refused(path, data, kinds, what):
            before = path.read_bytes()
            path.unlink() if data is None else path.write_bytes(data)
            for kind in ("dx12", "vk"):
                check(fits(kind) == (kind not in kinds), "%s: the %s set is %s" % (what, kind, "refused" if kind in kinds else "still taken"))
            path.write_bytes(before)

        options = root / "cmake/nebula_options.cmake"
        text = options.read_bytes().replace(b"\r\n", b"\n")
        options.write_bytes(text.replace(b"\n", b"\r\n"))
        check(fits("dx12") and fits("vk"), "other line ends are the same input")
        refused(options, text + b"# changed\n", ("dx12", "vk"), "a changed CMake file")
        refused(root / HEADER, (root / HEADER).read_bytes() + b"// changed\n", ("vk",), "a changed names header")
        refused(kept / "dx12/b.lib", b"spoiled", ("dx12",), "a changed library")
        refused(kept / "vk/a.lib", None, ("vk",), "a missing library")
        refused(kept / "vk/stamp", None, ("vk",), "a missing stamp")
    print("ffx_prebuilt_test: %s" % ("%d failure(s)" % len(failed) if failed else "passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
