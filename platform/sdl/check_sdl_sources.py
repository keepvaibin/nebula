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
source there and not here linked the host with missing symbols (W4B: the Linux host did not link).

The picture decoder's sources (CMakeLists.txt galaxy_picture_codecs) are built for every SDL system (8f76ac5490: the
texture cache was not, and three systems did not link). Every source of runtime/src/render/vk is built here or is in
WINDOWS_ONLY with its reason. Apple's renderer (platform/apple/metal.cmake) takes no file of render/rt from the SDL
library, so it names every one of the tracer's that rt_sources.cmake or the SDL build names, but for METAL_OWN. And in
the files every SDL system compiles (platform/sdl, render/vk without WINDOWS_ONLY) what only Windows has stands inside
`#if defined(_WIN32)`: Streamline's bridge, its SDK and the headers of Windows and Direct3D. Of streamline_vk:: the
names the header declares without Windows too may stand anywhere.

Exit 1 with each missing item; tools/preflight.py, build_linux.sh and build_apk.ps1 run this first.
"""
import functools
import os
import re
import sys

SDL = os.path.join("platform", "sdl", "CMakeLists.txt")
RT = os.path.join("runtime", "src", "render", "rt", "rt_sources.cmake")
VK_BACKEND = "rt_vk_backend.cpp"
ROOT_CMAKE = "CMakeLists.txt"
LIBS = os.path.join("cmake", "runtime_libs.cmake")
UNIT = os.path.join("cmake", "unit_tests.cmake")
FFX_ANDROID = os.path.join("cmake", "fidelityfx_android.cmake")
METAL = os.path.join("platform", "apple", "metal.cmake")
VK = os.path.join("runtime", "src", "render", "vk")
VK_HEADER = os.path.join("runtime", "include", "galaxy", "render", "vk", "streamline_vk.h")
# Sources of runtime/src/render/vk that no SDL system builds, each with why.
WINDOWS_ONLY = {
    "streamline_vk.cpp": "NVIDIA Streamline: its libraries are Windows'; elsewhere streamline_vk.h holds stand-ins",
    "display_window_win32.cpp": "a mod's window shown through DXGI; an SDL system shows it through its Vulkan surface",
    "surface_win32.cpp": "the Win32 game window's Vulkan surface; the SDL host makes its own",
    "vk_layers.cpp": "the implicit layers Windows' registry names, turned off for the Windows renderer",
    "driver_key_tests.cpp": "a test of the Windows Vulkan build (CMakeLists.txt galaxy_vk_driver_key_tests)",
}
# Sources of the tracer that Apple's renderer does not take, each with why.
METAL_OWN = {"rt_shaders.cpp": "Metal's shader table is its back end's own (rt_shader() in mtl/rt_mtl_backend.mm)"}
# What only Windows has: headers, and names that reach Streamline.
WINDOWS_HEADERS = re.compile(r'#\s*include\s*[<"]((?:windows|d3d\w*|dxgi\w*|sl|sl_\w+)\.h|wrl/[^>"]*|[^>"]*(?:_win32|streamline_bridge|'
                             r'streamline_common|streamline_frame_generation)\.h)[>"]', re.I)
WINDOWS_NAMES = re.compile(r"\b(?:streamline(?:_common)?::\w+|sl::\w+|sl[A-Z]\w*(?=\s*\())")
NOT_CODE = re.compile(r'R"([^ ()\\\n]*)\(.*?\)\1"|//[^\n]*|/\*.*?\*/|"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'', re.S)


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


def read(root, path):
    with open(os.path.join(root, path), encoding="utf-8") as f:
        return f.read()


def named(text, name):
    """The conditions of each line of a CMake file that names the source `name` (a file name, or a path's end)."""
    at = re.compile(r"(?<![\w.])" + re.escape(name) + r"(?![\w.])")
    return [conditions for line, conditions in lines_with_conditions(text) if at.search(line)]


@functools.lru_cache(maxsize=None)  # its test asks for the same files once for each planted fault
def preprocessor_lines(text):
    """(number, line without comments and strings, whether it is compiled on Windows alone) of a C++ file."""
    def blank(match):
        said = match.group(0)
        if said.startswith('"') and re.search(r"#\s*include\s*$", text[text.rfind("\n", 0, match.start()) + 1:match.start()]):
            return said
        return "\n" * said.count("\n") + ('""' if said.startswith(('"', "R", "'")) else " ")
    lines = []
    stack = []  # per #if: (this branch is Windows alone, an earlier branch took all but Windows)
    for number, line in enumerate(NOT_CODE.sub(blank, text).split("\n"), 1):
        directive = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)", line)
        if directive:
            word, condition = directive.group(1), directive.group(2).strip()
            positive = word in ("if", "ifdef", "elif") and "||" not in condition and re.search(
                r"(?<![!\w])defined\s*\(?\s*_WIN32\b" if word != "ifdef" else r"^_WIN32\b", condition) is not None
            negative = (word == "ifndef" and condition.startswith("_WIN32")) or re.fullmatch(r"!\s*defined\s*\(?\s*_WIN32\s*\)?", condition) is not None
            if word in ("if", "ifdef", "ifndef"):
                stack.append((positive, negative))
            elif word == "endif":
                if stack:
                    stack.pop()
            elif stack:
                stack[-1] = (stack[-1][1] or positive, stack[-1][1] and word == "elif")
            continue
        lines.append((number, line, any(windows for windows, _ in stack)))
    return tuple(lines)


def portable_streamline_names(header):
    """The functions streamline_vk.h declares where there is no Windows: the #else of its `#if defined(_WIN32)`."""
    names, inside, depth = set(), False, 0
    for line in header.split("\n"):
        if re.match(r"\s*#\s*if", line):
            depth += 1
        elif re.match(r"\s*#\s*endif", line):
            depth -= 1
            inside = inside and depth > 0
        elif re.match(r"\s*#\s*else", line) and depth == 1:
            inside = True
        elif inside:
            made = re.match(r"(?:\[\[nodiscard\]\]\s*)?inline\s[^(]*?(\w+)\s*\(", line)
            if made:
                names.add(made.group(1))
    return names


def windows_only_faults(root):
    problems = []
    portable = portable_streamline_names(read(root, VK_HEADER))
    if len(portable) < 5:
        problems.append(VK_HEADER + ": the names it declares without Windows were not found (this check reads them)")
    for folder in (os.path.join("platform", "sdl"), VK):
        for name in sorted(os.listdir(os.path.join(root, folder))):
            if not name.endswith((".cpp", ".h")) or (folder == VK and name in WINDOWS_ONLY):
                continue
            for number, line, windows in preprocessor_lines(read(root, os.path.join(folder, name))):
                if windows:
                    continue
                found = [m.group(1) for m in WINDOWS_HEADERS.finditer(line)]
                if not re.match(r"\s*#\s*include", line):
                    found += WINDOWS_NAMES.findall(line)
                    found += ["streamline_vk::" + n for n in re.findall(r"\bstreamline_vk::(\w+)", line) if n not in portable]
                for what in found:
                    problems.append("%s:%d: %s is Windows' alone and stands outside #if defined(_WIN32)"
                                    % (os.path.join(folder, name).replace(os.sep, "/"), number, what))
    return problems


def list_faults(root, sdl, rt):
    """The picture decoder's sources, render/vk's and Apple's list."""
    problems = []
    codecs = [os.path.basename(p) for p in library_sources(read(root, ROOT_CMAKE), "galaxy_picture_codecs", r"runtime/src/")]
    if not codecs:
        problems.append(ROOT_CMAKE + ": galaxy_picture_codecs' sources not found (this check reads them)")
    for name in codecs:
        if not any(not system_limited(c) for c in named(sdl, name)):
            problems.append(SDL + ": the picture decoder's " + name + " (galaxy_picture_codecs) is not built for every SDL system")
    unit, ffx = read(root, UNIT), read(root, FFX_ANDROID)
    sources = sorted(n for n in os.listdir(os.path.join(root, VK)) if n.endswith(".cpp"))
    for name in sources:
        here = named(sdl, "vk/" + name)
        # The tracer's are Linux's alone (above); the tests every system runs are cmake/unit_tests.cmake's.
        built = any(name.startswith("rt_") or not system_limited(c) for c in here) or bool(named(ffx, "vk/" + name)) or (
            name.endswith("_tests.cpp") and any(not system_limited(c) for c in named(unit, "vk/" + name)))
        if name in WINDOWS_ONLY:
            if here:
                problems.append(SDL + ": " + name + " is built and is also in WINDOWS_ONLY (check_sdl_sources.py)")
        elif not built:
            problems.append(SDL + ": runtime/src/render/vk/" + name + " is not built for every SDL system, and check_sdl_sources.py "
                            "WINDOWS_ONLY does not say why")
    for name in sorted(set(WINDOWS_ONLY) - set(sources)):
        problems.append("check_sdl_sources.py: WINDOWS_ONLY names " + name + ", which runtime/src/render/vk does not hold")
    tracer = set(block(rt, "galaxy_rt_common") + block(rt, "galaxy_rt_walk"))
    for line, _ in lines_with_conditions(sdl):
        tracer.update(re.findall(r"(?:render/rt|nebula_sdl_rt_dir\})/([A-Za-z0-9_]+\.cpp)", line))
    metal = read(root, METAL)
    for name in sorted(tracer - set(METAL_OWN)):
        if not named(metal, name):
            problems.append(METAL.replace(os.sep, "/") + ": the tracer's " + name + " (rt_sources.cmake, the SDL build) is not in "
                            "galaxy_render_mtl")
    return problems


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
    return problems + list_faults(root, sdl, rt) + windows_only_faults(root)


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
        print("check_sdl_sources: %d fault(s)" % len(problems))
        return 1
    print("check_sdl_sources: the SDL and Apple builds hold the shared sources, and what is Windows' alone is guarded")
    return 0


if __name__ == "__main__":
    sys.exit(main())
