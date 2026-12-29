#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""check_sdl_sources_test.py: platform/sdl/check_sdl_sources.py passes this tree and refuses each planted fault: a shared source that
the SDL builds or Apple's renderer lack, and code of Windows alone outside its guard. And every script that builds the importer
gives cargo --locked.

    python -X utf8 -I tools/gate/tests/check_sdl_sources_test.py"""
import pathlib
import re
import shutil
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "platform" / "sdl"))
sys.dont_write_bytecode = True
import check_sdl_sources as sdl  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


with tempfile.TemporaryDirectory(prefix="sdl-sources-") as folder:
    copy = pathlib.Path(folder)
    for path in (sdl.RT, sdl.ROOT_CMAKE, sdl.LIBS, sdl.UNIT, sdl.FFX_ANDROID, sdl.METAL, sdl.VK_HEADER):
        (copy / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(TREE / path, copy / path)
    for path in ("platform/sdl", sdl.VK):
        shutil.copytree(TREE / path, copy / path, dirs_exist_ok=True, ignore=shutil.ignore_patterns("__pycache__"))
    check(not sdl.check(str(copy)), "the tree is refused: %s" % sdl.check(str(copy))[:5])

    def planted(what, path, change, words):
        """`change(text)` of one file (None: it is not there) is refused with a line holding `words` (None: it passes)."""
        at = copy / path
        kept = at.read_bytes() if at.exists() else None
        text = kept.decode("utf-8").replace("\r\n", "\n") if kept is not None else ""
        new = change(text)
        check(new != text or kept is None, "planted, %s: nothing was changed" % what)
        if new is None:
            at.unlink()
        else:
            at.write_text(new, encoding="utf-8")
        said = sdl.check(str(copy))
        check(not said if words is None else any(words in line for line in said), "planted, %s: %s" % (what, said[:5]))
        if kept is None:
            at.unlink()
        else:
            at.write_bytes(kept)

    def without(words):
        return lambda text: "".join(line for line in text.splitlines(True) if words not in line)

    def added(more):
        return lambda text: text + more

    planted("the texture cache left out of the SDL builds (8f76ac5490)", sdl.SDL, without("texture_pack_cache.cpp"),
            "picture decoder's texture_pack_cache.cpp")
    planted("a source of galaxy_picture_codecs that the SDL builds lack", sdl.ROOT_CMAKE, lambda t: t.replace(
        "add_library(galaxy_picture_codecs STATIC ", "add_library(galaxy_picture_codecs STATIC runtime/src/render/new_codec.cpp "),
        "new_codec.cpp")
    planted("a Vulkan source left out", sdl.SDL, without("vk/sgsr2_vk.cpp"), "sgsr2_vk.cpp is not built")
    planted("a new Vulkan source", sdl.VK + "/new_vk.cpp", added("int x;\n"), "new_vk.cpp is not built")
    planted("a Vulkan source for Android alone", sdl.SDL, lambda t: t.replace("    ${rt}/render/vk/sgsr2_vk.cpp\n", "")
            + "if(ANDROID)\n  target_sources(galaxy_render_vk PRIVATE ${rt}/render/vk/sgsr2_vk.cpp)\nendif()\n", "sgsr2_vk.cpp is not built")
    planted("a test of render/vk that no system builds", sdl.UNIT, without("vk/swapchain_extent_tests.cpp"), "swapchain_extent_tests.cpp is not")
    planted("a Windows-only name whose file is gone", sdl.VK + "/surface_win32.cpp", lambda t: None, "surface_win32.cpp, which")
    planted("a Windows-only name that is built", sdl.SDL, added("target_sources(main PRIVATE ${rt}/render/vk/surface_win32.cpp)\n"),
            "also in WINDOWS_ONLY")
    planted("a tracer source Apple's renderer lacks", sdl.METAL, without("rt_pose_pass.cpp"), "rt_pose_pass.cpp")
    planted("a new tracer source", sdl.RT, lambda t: t.replace('set(galaxy_rt_common\n', 'set(galaxy_rt_common\n    "${galaxy_rt_dir}/rt_new.cpp"\n'),
            "metal.cmake: the tracer's rt_new.cpp")

    renderer = sdl.VK + "/renderer_vk.cpp"
    planted("Streamline asked without a guard", renderer, added("bool x = streamline::dlss_supported();\n"), "streamline::dlss_supported is")
    planted("its SDK's type", renderer, added("sl::Result r;\n"), "sl::Result is")
    planted("its SDK's call", renderer, added("void f() { slShutdown(); }\n"), "slShutdown is")
    planted("its bridge's header", "platform/sdl/host_window_sdl.cpp", added('#include "galaxy/render/streamline_bridge.h"\n'),
            "streamline_bridge.h is")
    planted("a Windows header", renderer, added("#include <dxgi1_6.h>\n"), "dxgi1_6.h is")
    planted("a call streamline_vk.h has no stand-in for", renderer, added("auto u = vk::streamline_vk::create_dlss_upscaler(1, 1, 1, 1, 0);\n"),
            "streamline_vk::create_dlss_upscaler is")
    planted("the other branch of the guard", renderer, added("#if defined(_WIN32)\n#else\nbool x = streamline::latency_ready();\n#endif\n"),
            "streamline::latency_ready is")
    planted("a guard that another system passes", renderer, added("#if defined(_WIN32) || defined(X)\nbool x = streamline::latency_ready();\n#endif\n"),
            "streamline::latency_ready is")
    planted("guarded", renderer, added("#if defined(NEBULA_RT_HOST) && defined(_WIN32)\n#if X\nbool x = streamline::latency_ready();\n#endif\n"
                                       "#endif\n#ifdef _WIN32\n#include <dxgi1_6.h>\n#endif\n"), None)
    planted("what only stands in a comment or a string", renderer,
            added('// streamline::x()\n/* sl::y\n */\nauto s = "sl::z"; vk::streamline_vk::mark_present_end();\n'), None)

# Every build of the importer takes Cargo.lock as it is: without --locked cargo may pick other crates than the tree names.
BUILDS = ("platform/apple/metal.cmake", "platform/linux/build_linux.sh", "platform/android/build_apk.ps1", "installer/build-native-setup.ps1")
CARGO = re.compile(r'(?:\bcargo|\$cargo|\$\{NEBULA_CARGO\}")\s+(?:build|rustc)\b[^\n]*')


def unlocked(text):
    return [line for line in CARGO.findall("\n".join(l for l in text.splitlines() if not l.lstrip().startswith("#"))) if " --locked" not in line]


for path in BUILDS:
    text = (TREE / path).read_text(encoding="utf-8")
    check(CARGO.search(text) and not unlocked(text), "%s: cargo without --locked, or no cargo found: %s" % (path, unlocked(text)))
    check(unlocked(text.replace(" --locked", "")), "planted: %s without --locked is not refused" % path)

for line in failures:
    print("check_sdl_sources_test: " + line)
print("check_sdl_sources_test: %s" % ("FAIL" if failures else "pass"))
sys.exit(1 if failures else 0)
