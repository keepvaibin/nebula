"""check_workflow_test.py: what .github/workflows/check.yml and its actions must keep (order 13 on v2.0.2).

python -X utf8 -I tools/gate/tests/check_workflow_test.py

A step that pipes into tee fails when its command does; a download has a floor on its speed and tries again; `yes |` does not fail a step;
sccache's figures and its server's end are asked for where the server lives and fail nothing; the Windows jobs and the game modules' jobs
take what was made once; and the cache keys of the tracer's shaders and of the Android builds' shader tools name every file those are made
from, which is derived here from the #include lines and the scripts' imports, not listed: a key too narrow serves stale shaders.
Each rule is also held against a planted fault. Exit 0 when every case holds.
"""
import fnmatch
import pathlib
import re
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def read(path):
    return (TREE / path).read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")


FILES = ("check", ".github/workflows/check.yml"), ("start", ".github/actions/start-check-windows/action.yml"), \
    ("save", ".github/actions/compiler-cache-save/action.yml"), ("cache", ".github/actions/compiler-cache/action.yml"), \
    ("luma", ".github/actions/luma-cache/action.yml")
TEXT = {key: read(path) for key, path in FILES}


def job(text, name):
    match = re.search(r"(?ms)^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % name, text)
    return re.sub(r"(?m)^\s*#.*$", "", match.group(1)) if match else ""


def steps(text):
    return re.split(r"(?m)^(?=      - )", text)


def faults(t):
    bad = []
    for step in steps(t["check"]):
        if "| tee" in step and "set -o pipefail" not in step[:step.index("| tee")]:
            bad.append("a pipe into tee without pipefail")
    for line in (t["check"] + t["start"]).split("\n"):
        if re.search(r"\bcurl(\.exe)? .*https|\bcurl(\.exe)? -f", line) and not all(
                flag in line for flag in ("--retry-all-errors", "--connect-timeout", "--speed-limit", "--speed-time")):
            bad.append("a download without the flags of tools/pinned_download.sh: %s" % line.strip()[:60])
    if re.search(r"(?m)^\s*yes \|", t["check"]):
        bad.append("a bare `yes |` fails its step under pipefail")
    if "sccache --show-stats || true" not in t["save"]:
        bad.append("a dead sccache server fails the save")
    cache = t["cache"]
    if not 0 < cache.find("inputs.also }}-${{ runner.os }}-${{ github.sha }}") < cache.find("key: ${{ steps.key.outputs.key }}") < cache.rfind("ci_cache.py opened"):
        bad.append("the compiler cache: the other job's first, then the own, then what was there is noted")
    if not all('echo "CMAKE_%s_COMPILER_LAUNCHER=sccache"' % language in cache for language in ("C", "CXX", "OBJC", "OBJCXX")):
        bad.append("a compiler CMake drives goes past sccache")
    text = t["check"]
    for name in ("windows", "windows-unit", "windows-game"):
        mine = job(text, name)
        if not re.search(r"sccache --show-stats\n\s+sccache --stop-server\n\s+if \(\$built -ne 0\) \{ exit \$built \}", mine):
            bad.append("%s: the build step does not end with sccache's figures and its server's end, or hides its own failure" % name)
    for name in ("windows", "windows-unit"):
        mine = job(text, name)
        if not re.search(r"needs: \[preflight, rt-dxil, rt-spirv-linux\]", mine) or not all(flag in mine for flag in (
                "-DNEBULA_FFX_PREBUILT=$env:NEBULA_FFX_PREBUILT", "-DGALAXY_RT_SHADER_DIR_DXIL=", "-DGALAXY_RT_SHADER_DIR_SPIRV=",
                "uses: ./.github/actions/ffx-prebuilt\n", "name: rt-dxil\n", "name: rt-spirv-linux\n")):
            bad.append("%s does not take the ready shaders and FidelityFX" % name)
    if "uses: ./.github/actions/ffx-prebuilt-save" not in job(text, "windows"):
        bad.append("nothing keeps FidelityFX's libraries")
    for name, system in (("windows-game", "windows"), ("linux-part", "linux"), ("macos-part", "macos"), ("android", "android")):
        mine = job(text, name)
        for action in ("luma-cache", "luma-cache-save"):
            if not any("uses: ./.github/actions/%s\n" % action in step and "name: %s\n" % system in step for step in steps(mine)):
                bad.append("%s: no %s of %s" % (name, action, system))
    for name, system, leg in (("windows-game", "windows", "level"), ("linux-part", "linux", "part"), ("macos-part", "macos", "processor"),
                              ("android", "android", "abi")):
        if "name: %s\n          leg: ${{ matrix.%s }}\n" % (system, leg) not in job(text, name):
            bad.append("%s: luma-cache is not told its leg" % name)
    if "toJSON(matrix)" in t["luma"] or "LEG: ${{ inputs.leg }}" not in t["luma"]:
        bad.append("luma-cache reads its leg itself, not the input")
    for name in ("windows", "windows-unit", "windows-game"):
        for step in steps(job(text, name)):
            after = step.partition("if ($built -ne 0) { exit $built }")[2]
            if after and not re.search(r"(?m)^\s+exit 0$|exit \$LASTEXITCODE", after):
                bad.append("%s: sccache's exit code is left as the step's" % name)
    if "stages: windows-${{ matrix.program }}\n" not in job(text, "windows") or "program-stages-${{ inputs.also }}-" not in cache:
        bad.append("the renderers' program stages share one entry, or the first run does not find the old one")
    mine = job(text, "macos-part")
    if "NEBULA_METAL_PREBUILT=$RUNNER_TEMP/metal-prebuilt" not in mine or "restore-keys: metal-prebuilt-" not in mine or "key: ${{ steps.metal-now.outputs.key }}" not in mine:
        bad.append("the Mac's Metal libraries are compiled again in every run")
    return bad


check(not faults(TEXT), "; ".join(faults(TEXT)))
for what, key, old, new in (
        ("a pipe without pipefail", "check", "set -o pipefail\n          d=\"$RUNNER_TEMP/start-fsr3\"", "d=\"$RUNNER_TEMP/start-fsr3\""),
        ("a bare download", "start", " --speed-limit 10240", ""),
        ("a bare yes", "check", "{ yes || true; } |", "yes |"),
        ("figures that fail the save", "save", "sccache --show-stats || true", "sccache --show-stats"),
        ("no Objective-C++ launcher", "cache", "CMAKE_OBJCXX_COMPILER_LAUNCHER", "OTHER"),
        ("a failed build hidden by the figures", "check", "if ($built -ne 0) { exit $built }", ""),
        ("Windows compiling the shaders", "check", "-DGALAXY_RT_SHADER_DIR_DXIL=", "-DOTHER="),
        ("Metal libraries not kept", "check", "restore-keys: metal-prebuilt-", "restore-keys: other-"),
        ("a leg read from the matrix inside the action", "luma", "LEG: ${{ inputs.leg }}", "LEG: ${{ toJSON(matrix) }}"),
        ("a green build red by sccache", "check", "          # sccache's own exit code is not the step's.\n          exit 0\n", ""),
        ("one entry for three renderers", "check", "stages: windows-${{ matrix.program }}", "stages: windows"),
        ("a game job without its results", "check", "uses: ./.github/actions/luma-cache\n", "uses: ./.github/actions/other\n")):
    planted = dict(TEXT, **{key: TEXT[key].replace(old, new, 1)})
    check(planted != TEXT and faults(planted), "planted: %s is refused" % what)


# ---- The keys.
def matcher(pattern):
    out = ""
    for piece in re.split(r"(\*\*/|\*\*|\*)", pattern):
        out += {"**/": "(?:.*/)?", "**": ".*", "*": "[^/]*"}.get(piece, re.escape(piece))
    return re.compile(out + r"\Z")


def key_patterns(action):
    line = re.search(r"(?m)^        key: .*hashFiles\((.*)\) \}\}$", read(action))
    return re.findall(r"'([^']*)'", line.group(1)) if line else []


def covered(path, patterns):
    held = False
    for pattern in patterns:
        if matcher(pattern.lstrip("!")).match(path):
            held = not pattern.startswith("!")
    return held


def includes(roots, folders):
    """Every file of the tree that `roots` are made of: they and what their #include lines reach."""
    found, todo = set(), [TREE / r for r in roots]
    while todo:
        path = todo.pop().resolve()
        if path in found or not path.is_file():
            continue
        found.add(path)
        for name in re.findall(r'(?m)^\s*#\s*(?:include|import)\s*[<"]([^">]+)[">]', path.read_text(encoding="utf-8", errors="replace")):
            todo += [base / name for base in [path.parent] + [TREE / f for f in folders] if (base / name).is_file()]
    return {p.relative_to(TREE).as_posix() for p in found if TREE in p.parents}


def modules(scripts):
    """`scripts` and the modules of tools/ they import."""
    found, todo = set(), list(scripts)
    while todo:
        script = todo.pop()
        if script in found:
            continue
        found.add(script)
        for name in re.findall(r"(?m)^\s*(?:import|from) (\w+)", read(script)):
            todo += [p for p in ("tools/%s.py" % name, "tools/dev/%s.py" % name) if (TREE / p).is_file()]
    return found


# The tracer: the compile scripts, every shader of the folder they are given with what it includes, and the files they name by path.
SCRIPTS = modules(["tools/dev/compile_rt_shaders.py", "tools/dev/translate_rt_shaders_msl.py"])
named = set()
for script in SCRIPTS:
    for parts in re.findall(r"os\.path\.join\(ROOT, ([^()]*)\)", read(script)):
        named.add("/".join(re.findall(r'"([^"]*)"', parts)))
folders = [p for p in named if (TREE / p).is_dir() and p.startswith("runtime/shaders")]
check(folders, "compile_rt_shaders.py names no shader folder: %s" % sorted(named))
shaders = [p.relative_to(TREE).as_posix() for f in folders for p in (TREE / f).rglob("*") if p.is_file()]
TRACER = SCRIPTS | includes(shaders, folders) | {p for p in named if (TREE / p).is_file()}

# The Android builds' shader tools: the sources platform/sdl/CMakeLists.txt builds them from, the sources embedded in them, and what
# those include.
SDL = read("platform/sdl/CMakeLists.txt")
sources = []
for tool in ("galaxy_native_spirv", "galaxy_utility_spirv"):
    block = re.search(r"add_executable\(%s\n(.*?)\)" % tool, SDL, re.S)
    check(block, "platform/sdl/CMakeLists.txt: no sources of %s" % tool)
    sources += re.findall(r'"\$\{nebula_root\}/([^"]+)"', block.group(1) if block else "")
sources += re.findall(r'"\w+=([^"]+)"', read("cmake/post_shader_sources.cmake"))
TOOLS = includes(sources, ["runtime/include", "native/include", "runtime/src", "runtime/src/render"]) | {
    "platform/sdl/CMakeLists.txt", "cmake/post_shader_sources.cmake", "cmake/vulkan_deps.cmake", "tools/fetch_build_deps.sh"}

for what, action, files in (("the tracer's shaders", ".github/actions/rt-spirv/action.yml", TRACER),
                            ("the shader tools", ".github/actions/shader-tools/action.yml", TOOLS)):
    patterns = key_patterns(action)
    # The release's diagnostics header: no tool reads it (release_workflow_test.py).
    lost = sorted(f for f in files if not covered(f, patterns) and f != "runtime/include/galaxy/diag_endpoint_local.h")
    check(patterns and len(files) > 5 and not lost, "%s: the key leaves out %s (of %d files)" % (what, lost[:8], len(files)))
    one = sorted(files)[len(files) // 2]
    check(not covered(one, [p for p in patterns if not matcher(p).match(one)]), "planted: a key without %s does not cover it" % one)

# FidelityFX's libraries: the key names every file whose content CMake's own stamp holds (cmake/fidelityfx_prebuilt.cmake),
# or an entry that no longer fits stays under its key and is never replaced.
stamp = TREE / "cmake" / "fidelityfx_prebuilt.cmake"
check(stamp.is_file(), "cmake/fidelityfx_prebuilt.cmake is not there")
if stamp.is_file():
    said = read("cmake/fidelityfx_prebuilt.cmake")
    read_by_it = {p.relative_to(TREE).as_posix() for p in (TREE / "cmake").glob("fidelityfx*.cmake")}
    for more in re.findall(r"list\(APPEND sources ([^)]*)\)", said):
        read_by_it |= set(more.split())
    patterns = key_patterns(".github/actions/ffx-prebuilt/action.yml")
    lost = sorted(f for f in read_by_it if not covered(f, patterns))
    check("cmake/nebula_options.cmake" in read_by_it and len(read_by_it) > 3 and not lost, "ffx-prebuilt: the key leaves out %s" % lost)

if failures:
    print("check_workflow_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("check_workflow_test.py: pass (%d files of the tracer's shaders, %d of the shader tools)" % (len(TRACER), len(TOOLS)))
