# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The SDL builds' shared sources (platform/sdl/CMakeLists.txt), held to the lists the Windows renderers build from:
check_sdl_sources.py <tree root>

Every SDL system (Linux, Android) needs the shared shading and the water engine in its renderer, and what the host hands
the renderer at start and per stage (native/host/host_main.cpp: set_rt_surfaces in render/core/rt_records.cpp,
set_rt_pak_reader and note_rt_fluid_stage in render/rt/rt_fluid_stage.cpp): runtime/src/render/pbr/pbr_sources.cmake
included, galaxy_water made from runtime/src/render/water/water_sources.cmake, both linked into galaxy_render_vk, and
those two sources outside any one system's block. Every SDL system builds the Nebula menus' sources of the Windows
renderer (CMakeLists.txt galaxy_render, runtime/src/ui, not Windows' own) and the store's reads (cmake/runtime_libs.cmake
galaxy_asset_store). Linux also builds the tracer as the Windows Vulkan renderer does:
every source of runtime/src/render/rt/rt_sources.cmake's galaxy_rt_common and galaxy_rt_walk and the Vulkan back end,
inside a block for Linux alone (Android has no tracer, Apple's is platform/apple/metal.cmake). A list that gains a
source there and not here linked the host with missing symbols (W4B: the Linux host did not link). Exit 1 with each
missing item; build_linux.sh and build_apk.ps1 run this first.
"""
import os
import re
import sys

SDL = os.path.join("platform", "sdl", "CMakeLists.txt")
RT = os.path.join("runtime", "src", "render", "rt", "rt_sources.cmake")
VK_BACKEND = "rt_vk_backend.cpp"
ROOT_CMAKE = "CMakeLists.txt"
LIBS = os.path.join("cmake", "runtime_libs.cmake")


def block(text, name):
    """The file names of `set(<name> ...)` in a CMake file."""
    match = re.search(r"set\(\s*" + re.escape(name) + r"\b(.*?)\)\s*\n", text, re.S)
    if not match:
        return []
    return [os.path.basename(p) for p in re.findall(r'"[^"]*?/([^"/]+\.cpp)"', match.group(1))] or \
        re.findall(r"([A-Za-z0-9_]+\.cpp)", match.group(1))


def strip_comment(line):
    out = []
    quoted = False
    for ch in line:
        if ch == '"':
            quoted = not quoted
        if ch == "#" and not quoted:
            break
        out.append(ch)
    return "".join(out)


def lines_with_conditions(text):
    """Each line of a CMake file without its comment, with the conditions of the if() blocks it is in."""
    stack = []
    for raw in text.splitlines():
        line = strip_comment(raw)
        stripped = line.strip()
        opening = re.match(r"if\s*\((.*)\)\s*$", stripped)
        if re.match(r"endif\s*\(", stripped):
            if stack:
                stack.pop()
            continue
        if re.match(r"(else|elseif)\s*\(", stripped):
            if stack:
                stack[-1] = "else of " + stack[-1]
            continue
        yield line, tuple(stack)
        if opening:
            stack.append(opening.group(1))


def linux_only(conditions):
    return any("Linux" in c and not c.startswith("else") for c in conditions)


def system_limited(conditions):
    """In a block for some systems only (a test helper's block, COMMAND galaxy_test, is not one)."""
    return any(re.search(r"\b(ANDROID|APPLE|IOS|WIN32|Linux|Darwin|CMAKE_SYSTEM_NAME)\b", c) for c in conditions)


def check(root):
    with open(os.path.join(root, SDL), encoding="utf-8") as f:
        sdl = f.read()
    with open(os.path.join(root, RT), encoding="utf-8") as f:
        rt = f.read()
    problems = []
    tracer = block(rt, "galaxy_rt_common") + block(rt, "galaxy_rt_walk") + [VK_BACKEND]
    if len(tracer) < 10:
        problems.append(RT + ": galaxy_rt_common and galaxy_rt_walk not found (this check reads them)")
    seen_any = {}
    seen_linux = {}
    for line, conditions in lines_with_conditions(sdl):
        for name in re.findall(r"([A-Za-z0-9_]+\.cpp)", line):
            seen_any.setdefault(name, []).append(conditions)
            if linux_only(conditions):
                seen_linux[name] = True
    flat = "\n".join(line for line, _ in lines_with_conditions(sdl))

    def unconditional(pattern):
        for line, conditions in lines_with_conditions(sdl):
            if re.search(pattern, line) and not system_limited(conditions):
                return True
        return False

    if not unconditional(r'include\(\s*"\$\{nebula_root\}/runtime/src/render/pbr/pbr_sources\.cmake"\s*\)'):
        problems.append(SDL + ": runtime/src/render/pbr/pbr_sources.cmake (galaxy_pbr) is not included for every SDL system")
    if not unconditional(r'include\(\s*"\$\{nebula_root\}/runtime/src/render/water/water_sources\.cmake"\s*\)'):
        problems.append(SDL + ": runtime/src/render/water/water_sources.cmake is not included for every SDL system")
    if not unconditional(r"add_library\(\s*galaxy_water\s+STATIC\s+\$\{GALAXY_WATER_SOURCES\}\s*\)"):
        problems.append(SDL + ": galaxy_water is not made from GALAXY_WATER_SOURCES for every SDL system")
    linked = set()
    for line, conditions in lines_with_conditions(sdl):
        match = re.search(r"target_link_libraries\(\s*galaxy_render_vk\s+(?:PRIVATE|PUBLIC)\s+([^)]*)\)", line)
        if match and not system_limited(conditions):
            linked.update(match.group(1).split())
    for library in ("galaxy_pbr", "galaxy_water"):
        if library not in linked:
            problems.append(SDL + ": galaxy_render_vk does not link " + library + " on every SDL system")
    for name in ("rt_records.cpp", "rt_fluid_stage.cpp"):
        if not any(not system_limited(c) for c in seen_any.get(name, [])):
            problems.append(SDL + ": " + name + " is not in galaxy_render_vk on every SDL system (host_main.cpp calls it)")
    for name in tracer:
        if name in ("rt_records.cpp", "rt_fluid_stage.cpp"):
            continue
        if name not in seen_any:
            problems.append(SDL + ": the tracer's " + name + " (rt_sources.cmake) is not built for Linux")
        elif not seen_linux.get(name) and not any(not system_limited(c) for c in seen_any[name]):
            problems.append(SDL + ": the tracer's " + name + " is in a block that is not Linux's")
    if not re.search(r"target_compile_definitions\(\s*galaxy_render_vk\s+PUBLIC\s+NEBULA_RT_HOST=1\s*\)", flat):
        problems.append(SDL + ": galaxy_render_vk is not built with PUBLIC NEBULA_RT_HOST=1 on Linux (without it the render core "
                        "would not call the tracer; without PUBLIC the program's own files would read its headers in another way)")
    # The Nebula menus every renderer draws: each runtime/src/ui source of the Windows renderer (galaxy_render) that is
    # not Windows' own, in every SDL system's build. And the store's reads (cmake/runtime_libs.cmake galaxy_asset_store:
    # the store, its reads that do not wait, the text fonts), which the host serves the game from. W4E: the access page
    # and the text fonts joined those lists and not this one, and the Linux host did not link.
    with open(os.path.join(root, ROOT_CMAKE), encoding="utf-8") as f:
        menus = [os.path.basename(p) for p in library_sources(f.read(), "galaxy_render", r"runtime/src/")
                 if p.startswith("ui/") and not p.endswith("_win32.cpp")]
    with open(os.path.join(root, LIBS), encoding="utf-8") as f:
        store = [os.path.basename(p) for p in library_sources(f.read(), "galaxy_asset_store", r"\$\{galaxy_rt\}/")]
    if len(menus) < 5:
        problems.append(ROOT_CMAKE + ": galaxy_render's runtime/src/ui sources not found (this check reads them)")
    if len(store) < 2:
        problems.append(LIBS + ": galaxy_asset_store's sources not found (this check reads them)")
    for name, what in [(n, "the Nebula menus' " + n + " (galaxy_render)") for n in menus] + \
                      [(n, "the store's " + n + " (galaxy_asset_store)") for n in store]:
        if not any(not system_limited(c) for c in seen_any.get(name, [])):
            problems.append(SDL + ": " + what + " is not built for every SDL system")
    return problems


def library_sources(text, name, prefix):
    """The sources after `prefix` of `add_library(<name> STATIC ...)` in a CMake file, up to its closing parenthesis."""
    match = re.search(r"add_library\(\s*" + re.escape(name) + r"\s+STATIC\b", text)
    if not match:
        return []
    depth, end = 1, match.end()
    while end < len(text) and depth:
        depth += {"(": 1, ")": -1}.get(text[end], 0)
        end += 1
    body = "\n".join(strip_comment(line) for line in text[match.end():end].splitlines())
    return re.findall(prefix + r"([\w/]+\.cpp)", body)


def main():
    if len(sys.argv) != 2:
        sys.stderr.write("check_sdl_sources.py <tree root>\n")
        return 2
    problems = check(sys.argv[1])
    for problem in problems:
        print("check_sdl_sources: " + problem)
    if problems:
        print("check_sdl_sources: %d missing" % len(problems))
        return 1
    print("check_sdl_sources: the SDL builds hold the shared shading, the water, the tracer, the menus and the store's reads")
    return 0


if __name__ == "__main__":
    sys.exit(main())
