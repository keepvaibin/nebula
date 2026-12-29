"""release_workflow_test.py: the version and the mod switch of a release (release.yml, cmake/nebula_options.cmake).

python -X utf8 -I tools/gate/tests/release_workflow_test.py

- The workflow's "Version and notes" step is run by bash on a planted folder (a CMakeLists.txt with the project's version, a
  .github/release-notes folder): v2.0.0-beta.1 is a pre-release (prefix Nebula-Beta, suffix -beta.1, mod support OFF) that needs
  .github/release-notes/2.0.0-beta.1.md; v2.0.0 is a release as before (prefix Nebula, no suffix, mod support ON); a dry run
  names its version or takes CMakeLists.txt's; a tag that is not the project's version, or has another label, is refused.
- Every package job takes the two outputs as NEBULA_MODS and NEBULA_VERSION_SUFFIX; the LumaKit job runs only with mod support
  (what waits for it, and what goes on without it: release_graph_test.py); a pre-release is created as a pre-release with its
  notes file.
- cmake/nebula_options.cmake, configured by cmake alone: NEBULA_MODS=OFF (as a variable or in the environment, the variable
  first) defines NEBULA_NO_MODS for every program, the version's label is -beta.<n> or nothing.
- Every package the game's update check asks for (runtime/src/update: Nebula-Setup.exe, the Linux tar.gz and AppImage, the Mac zip) gets its
  <package>.manifest in its job (the Windows job's "The update manifest" step is run by bash on a planted Setup), the job
  keeps it beside its package, and installer/sign-release.ps1 signs it.
- No package job adds to the release: each package's check job alone does (.github/actions/release-check), after
  tools/release_check.ps1 passed the package, and it takes every artifact the package job keeps. Each way round that is planted
  and must be refused.
- The Linux package holds the ray tracer: the rt-spirv-linux job makes its shaders, the Linux job waits, builds with -r and
  NEBULA_REQUIRE_RT, and build_linux.sh stops before it builds anything when the tracer's shaders are not there.
- The Mac app holds the tracer's shaders (release.yml and apple.yml): the rt-spirv job compiles them on Windows
  (.github/actions/rt-spirv), the Mac jobs wait for it, build with -R on its artifact and have check_macos_app.py look for every
  one in the program. Each link of that is taken away in turn, which must be refused.
- The denoiser jobs build, test and keep the plug-in's three archives and add nothing to the release. The step that looks at the
  release's archives is run by bash on planted ones: the table's pass; one that is missing, or has other bytes, is refused.
Exit 0 when every case holds.
"""
import io
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
WORKFLOW = (TREE / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def step_script(name):
    """The run: block of the step with this name."""
    lines = WORKFLOW.split("\n")
    at = next(i for i, line in enumerate(lines) if line.strip() == "- name: " + name)
    run = next(i for i in range(at, len(lines)) if lines[i].strip() == "run: |")
    indent = len(lines[run]) - len(lines[run].lstrip())
    body = []
    for line in lines[run + 1:]:
        if line.strip() and len(line) - len(line.lstrip()) <= indent:
            break
        body.append(line[indent + 2:] if line.strip() else "")
    return "\n".join(body)


def job_text(job):
    """A job's lines: from its name at two spaces to the next job."""
    match = re.search(r"^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % re.escape(job), WORKFLOW, flags=re.S | re.M)
    return match.group(1) if match else ""


def tracer_shader_faults(workflow, mac_job, action, join_job=None):
    """What keeps the Mac app of `workflow` from having the tracer's shaders. join_job: the job that puts the app together from what mac_job
    compiled, where that is not one job."""
    def job(name):
        match = re.search(r"^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % re.escape(name), workflow, flags=re.S | re.M)
        return match.group(1) if match else ""

    makes, mac, bad = job("rt-spirv"), job(mac_job), []
    head = mac.split("runs-on")[0]
    if "runs-on: windows-latest" not in makes or "uses: ./.github/actions/rt-spirv" not in makes:
        bad.append("no rt-spirv job on Windows")
    if not re.search(r"needs: (?:rt-spirv|\[[^\]]*\brt-spirv\b[^\]]*\])", head) or (
            "if:" in head and "needs.rt-spirv.result == 'success'" not in head):
        bad.append("the Mac job does not wait for the shaders")
    if not re.search(r"translate_rt_shaders_msl\.py bound \"\$dxc\" \"\$out\"", action) or 'dxc="$RUNNER_TEMP/dxc/bin/x64/dxc.exe"' not in action or "bound.tsv" not in action or "*.spv" not in action:
        bad.append("the action does not compile the shaders")
    artifact = re.search(r"upload-artifact@.*?\n\s+name: (\S+)", action, re.S)
    takes = r"download-artifact@[^\n]*\n\s+with:\n\s+name: rt-spirv-metal\n\s+path: \$\{\{ runner\.temp \}\}/rt-spirv\n"
    if artifact is None or artifact.group(1) != "rt-spirv-${{" or "default: metal\n" not in action or "system: linux" in makes or not re.search(takes, mac):
        bad.append("the Mac job does not take the shaders' artifact")
    if not re.search(r"sh platform/apple/build_macos\.sh [^\n]*-R \"\$RUNNER_TEMP/rt-spirv\"", mac):
        bad.append("the Mac app is built without -R")
    if join_job:
        kept = re.search(r"upload-artifact@[^\n]*\n\s+with:\n\s+name: mac-part-\$\{\{ matrix\.processor \}\}-\$\{\{ matrix\.build \}\}\n\s+path: \$\{\{ env\.WORK \}\}/part-\*\n", mac)
        if not kept or "processor: [arm64, x86_64]\n" not in mac or "build: [game, host]\n" not in mac or not all(
                re.search(r'build_macos\.sh [^\n]*-a "\$\{\{ matrix\.processor \}\}" [^\n]*-S -o %s\n' % half, mac) for half in ("game", "host")):
            bad.append("the two halves are not built and kept")
        mac = job(join_job)
        head = mac.split("runs-on")[0]
        if mac_job not in re.findall(r"[\w-]+", (re.search(r"needs: (.*)", head) or ["", ""])[1]) or "if:" in head:
            bad.append("the app is put together without waiting for its halves")
        if not re.search(r"pattern: mac-part-\*\n\s+merge-multiple: true\n\s+path: \$\{\{ runner\.temp \}\}/parts\n", mac) or not re.search(takes, mac) or (
                not re.search(r'build_macos\.sh -P "\$RUNNER_TEMP/parts" [^\n]*-a "x86_64 arm64"', mac)):
            bad.append("the app is not put together from the two halves")
    if not re.search(r"check_macos_app\.py [^\n]*--rt-msl \"\$RUNNER_TEMP/rt-spirv\"", mac):
        bad.append("nothing looks for the shaders in the app")
    if not all(re.search(r"^  DXC_%s: \S+$" % name, workflow, re.M) for name in ("RELEASE", "ARCHIVE", "SHA256")):
        bad.append("the DirectX Shader Compiler is not pinned")
    return bad


def bash():
    for candidate in (r"C:\Program Files\Git\bin\bash.exe", r"C:\Program Files\Git\usr\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if pathlib.Path(candidate).is_file():
            return candidate
    return shutil.which("bash")


def version_step(tmp, tag="", dry_version="", notes=(), project="2.0.0"):
    """Runs the step in a planted folder; (exit code, {output: value}, the output text)."""
    work = pathlib.Path(tempfile.mkdtemp(dir=tmp))
    (work / "CMakeLists.txt").write_text("cmake_minimum_required(VERSION 3.24)\nproject(Nebula VERSION %s LANGUAGES C CXX)\n" % project, encoding="utf-8")
    (work / ".github" / "release-notes").mkdir(parents=True)
    for version in notes:
        (work / ".github" / "release-notes" / (version + ".md")).write_text("Notes.\n", encoding="utf-8")
    out = work / "outputs.txt"
    script = "git() { echo 0123456789abcdef0123456789abcdef01234567; }\n" + step_script("Version and notes")
    env = dict(os.environ, GITHUB_OUTPUT=str(out), TAG=tag, INPUT_VERSION=dry_version)
    done = subprocess.run([bash(), "-c", script], cwd=work, env=env, capture_output=True, text=True)
    values = {}
    if out.is_file():
        for line in out.read_text(encoding="utf-8").splitlines():
            key, _, value = line.partition("=")
            values[key] = value
    return done.returncode, values, done.stdout + done.stderr


check(bash() is not None, "bash is found")
with tempfile.TemporaryDirectory(prefix="release-workflow-") as folder:
    tmp = pathlib.Path(folder)
    code, out, said = version_step(tmp, tag="v2.0.0-beta.1", notes=["2.0.0-beta.1"])
    check(code == 0 and out.get("version") == "2.0.0-beta.1" and out.get("prefix") == "Nebula-Beta" and out.get("suffix") == "-beta.1"
          and out.get("mods") == "OFF", "v2.0.0-beta.1: a pre-release, no mod support: %s %s" % (out, said))
    code, out, said = version_step(tmp, tag="v2.0.0-beta.1", notes=["2.0.0"])
    check(code != 0 and "release-notes/2.0.0-beta.1.md" in said, "v2.0.0-beta.1 without its notes is refused: %s" % said)
    code, out, said = version_step(tmp, tag="v2.0.0", notes=["2.0.0"])
    check(code == 0 and out.get("version") == "2.0.0" and out.get("prefix") == "Nebula" and out.get("suffix") == ""
          and out.get("mods") == "ON", "v2.0.0: a release as before, mod support: %s %s" % (out, said))
    code, out, said = version_step(tmp, tag="v2.0.0", notes=[])
    check(code != 0 and "release-notes/2.0.0.md" in said, "v2.0.0 without its notes is refused: %s" % said)
    code, out, said = version_step(tmp, tag="v2.1.0", notes=["2.1.0"])
    check(code != 0 and "not the version in CMakeLists.txt" in said, "a tag that is not the project's version is refused: %s" % said)
    code, out, said = version_step(tmp, tag="v2.0.0-rc.1", notes=["2.0.0-rc.1"])
    check(code != 0, "a label other than -beta.<n> is refused: %s" % said)
    code, out, said = version_step(tmp, tag="")
    check(code == 0 and out.get("version") == "2.0.0" and out.get("mods") == "ON" and out.get("suffix") == "",
          "a dry run with no version builds the project's version with mod support: %s %s" % (out, said))
    code, out, said = version_step(tmp, dry_version="2.0.0-beta.1", notes=["2.0.0-beta.1"])
    check(code == 0 and out.get("version") == "2.0.0-beta.1" and out.get("mods") == "OFF" and out.get("suffix") == "-beta.1"
          and out.get("prefix") == "Nebula-Beta", "a dry run that names the beta builds it as the beta: %s %s" % (out, said))
    code, out, said = version_step(tmp, dry_version="v2.0.0-beta.1", notes=["2.0.0-beta.1"])
    check(code == 0 and out.get("version") == "2.0.0-beta.1", "a dry run's version may carry the v: %s" % said)
    code, out, said = version_step(tmp, dry_version="2.0.0-beta.1", notes=[])
    check(code != 0 and "release-notes/2.0.0-beta.1.md" in said, "a dry run that names the beta needs its notes too: %s" % said)
    code, out, said = version_step(tmp, dry_version="2.0.0-beta.2", notes=["2.0.0-beta.2"], project="2.0.1")
    check(code != 0, "a dry run's version of another project version is refused: %s" % said)

    # ---- the jobs
    for job in ("windows-hosts", "windows-game", "windows-game-v2", "windows-importer", "windows-setup", "linux-part", "linux-game", "linux",
                "macos-part", "macos", "android-part", "android-game", "android"):
        text = job_text(job)
        check("NEBULA_MODS: ${{ needs.release.outputs.mods }}" in text and "NEBULA_VERSION_SUFFIX: ${{ needs.release.outputs.suffix }}" in text,
              "the %s job takes the mod switch and the version's label from the release job" % job)
    lumakit = job_text("lumakit")
    check("needs.release.outputs.mods == 'ON'" in lumakit.split("runs-on")[0], "the lumakit job runs only with mod support")
    draft = step_script("The draft release")
    check("*-*) prerelease=--prerelease" in draft and '--notes-file ".github/release-notes/$VERSION.md"' in draft,
          "a version with a label is created as a pre-release, with its notes file")
    check("workflow_dispatch" in WORKFLOW and "      version:\n        description: A dry run's version" in WORKFLOW,
          "a dry run can be told its version")

    # ---- the Mac job takes the compiler check.yml pins; the Linux start check runs the validation layer; the notes hold measured
    # numbers, not placeholders
    macos = job_text("macos-part")
    check("brew install llvm" not in macos and "uses: ./.github/actions/llvm\n        with:\n          folder: ~/nebula-tools/toolchain/llvm\n" in macos,
          "the Mac job takes the pinned compiler of check.yml, not Homebrew's newest")
    check("runs-on: macos-15-intel" in job_text("macos-intel"), "the Intel Mac's start check runs on an Intel Mac")
    # The tracer's shaders in the Mac app, and each link of the way there taken away.
    action = (TREE / ".github" / "actions" / "rt-spirv" / "action.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
    apple = (TREE / ".github" / "workflows" / "apple.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
    checked = (TREE / ".github" / "workflows" / "check.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
    for name, workflow, job, join in (("release.yml", WORKFLOW, "macos-part", "macos"), ("check.yml", checked, "macos-part", "macos"), ("apple.yml", apple, "apple", None)):
        check(not tracer_shader_faults(workflow, job, action, join), "%s: %s" % (name, tracer_shader_faults(workflow, job, action, join)))
        for what, taken, given in (
                ("the job's Windows runner", "runs-on: windows-latest", "runs-on: macos-15"),
                ("the wait for the shaders", ", rt-spirv]" if name == "release.yml" else "needs: rt-spirv\n", "]" if name == "release.yml" else "\n"),
                ("the artifact", "name: rt-spirv-metal", "name: rt-spirv"),
                *([("one of the two halves", "processor: [arm64, x86_64]", "processor: [arm64]"), ("the halves kept", "name: mac-part-", "name: part-"),
                   ("the join's wait", "rt-spirv, macos-part]", "rt-spirv]"), ("the halves put together", '-P "$RUNNER_TEMP/parts"', '-P "$RUNNER_TEMP/none"')] if join else []),
                ("-R", ' -R "$RUNNER_TEMP/rt-spirv"', ""),
                ("the look for them in the app", ' --rt-msl "$RUNNER_TEMP/rt-spirv"', ""),
                ("the compiler's pin", "  DXC_SHA256: ", "  DXC_SUM: ")):
            planted = workflow.replace(taken, given)
            check(planted != workflow and tracer_shader_faults(planted, job, action, join), "planted: %s without %s is refused" % (name, what))
    planted = WORKFLOW.replace("    needs: [release, rt-spirv]\n", "    needs: [release, rt-spirv]\n    if: ${{ !cancelled() }}\n")
    check(planted != WORKFLOW and tracer_shader_faults(planted, "macos-part", action, "macos"), "planted: a Mac job that goes on after a failed rt-spirv job is refused")
    planted = action.replace("translate_rt_shaders_msl.py bound", "translate_rt_shaders_msl.py selftest")
    check(planted != action and tracer_shader_faults(WORKFLOW, "macos-part", planted, "macos"), "planted: an action that compiles nothing is refused")
    linux = job_text("linux")
    check("--gpu-validation 1" in linux and "vulkan-validationlayers" in linux and "VK-LIVE-ERR" in linux,
          "the Linux start check runs the validation layer and fails on its errors")
    check("GLIBC_" in linux and "GITHUB_STEP_SUMMARY" in linux, "the Linux job prints the glibc and libstdc++ the program needs")
    notes = (TREE / ".github" / "release-notes" / "2.0.0-beta.1.md").read_text(encoding="utf-8")
    check("_LINUX" not in notes, "the beta's notes hold the measured glibc and libstdc++, not a placeholder")

    # ---- cmake/nebula_options.cmake
    # Visual Studio's cmake first (the build's own): another on the PATH may be an MSYS one, which reads Windows paths its own way.
    candidates = [str(p) for p in pathlib.Path("C:/Program Files").glob(
        "Microsoft Visual Studio/*/*/Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe")] + [
        "C:/Program Files/CMake/bin/cmake.exe", shutil.which("cmake")]
    cmake = next((c for c in candidates if c and pathlib.Path(c).is_file()), None)
    check(cmake is not None, "cmake is found")
    if cmake:
        project = tmp / "options"
        project.mkdir()
        (project / "CMakeLists.txt").write_text(
            'cmake_minimum_required(VERSION 3.24)\nproject(options NONE)\n'
            'include("%s/cmake/nebula_options.cmake")\n'
            'get_directory_property(defs COMPILE_DEFINITIONS)\n'
            'message(STATUS "RESULT defs=[${defs}] suffix=[${NEBULA_VERSION_SUFFIX}] mods=[${NEBULA_MODS}]")\n' % TREE.as_posix(), encoding="utf-8")

        def configure(*args, **env):
            build = pathlib.Path(tempfile.mkdtemp(dir=tmp))
            full = {k: v for k, v in os.environ.items() if k not in ("NEBULA_MODS", "NEBULA_VERSION_SUFFIX")}
            full.update(env)
            done = subprocess.run([cmake, "-S", str(project), "-B", str(build), *args], env=full, capture_output=True, text=True)
            match = re.search(r"RESULT defs=\[(.*?)\] suffix=\[(.*?)\] mods=\[(.*?)\]", done.stdout)
            return done.returncode, (match.groups() if match else None), done.stdout + done.stderr

        code, got, said = configure()
        check(code == 0 and got == ("", "", "ON"), "by default: mods, no label, NEBULA_NO_MODS not defined: %s" % (got,))
        code, got, said = configure("-DNEBULA_MODS=OFF")
        check(code == 0 and got and "NEBULA_NO_MODS=1" in got[0] and got[2] == "OFF", "-DNEBULA_MODS=OFF defines NEBULA_NO_MODS: %s" % (got,))
        code, got, said = configure(NEBULA_MODS="OFF")
        check(code == 0 and got and "NEBULA_NO_MODS=1" in got[0], "the environment's NEBULA_MODS=OFF does too: %s" % (got,))
        code, got, said = configure("-DNEBULA_MODS=ON", NEBULA_MODS="OFF")
        check(code == 0 and got and got[0] == "" and got[2] == "ON", "the variable comes before the environment: %s" % (got,))
        code, got, said = configure(NEBULA_VERSION_SUFFIX="-beta.1")
        check(code == 0 and got and got[1] == "-beta.1", "the environment's version label is taken: %s" % (got,))
        code, got, said = configure("-DNEBULA_VERSION_SUFFIX=-beta.12")
        check(code == 0 and got and got[1] == "-beta.12", "so is the variable's: %s" % (got,))
        code, got, said = configure("-DNEBULA_VERSION_SUFFIX=-rc.1")
        check(code != 0 and "-beta.<n>" in said, "a label that is not -beta.<n> stops the configure: %s" % said[-200:])

    # ---- platform/sdl/CMakeLists.txt: the tracer's block, run by cmake as a script (its target commands stood in for).
    if cmake:
        sdl = (TREE / "platform" / "sdl" / "CMakeLists.txt").read_text(encoding="utf-8").replace("\r\n", "\n")
        block = re.search(r"(?m)^    if\(GALAXY_RT_SHADER_DIR_SPIRV\)\n.*?^    endif\(\)\n", sdl, re.S)
        check(block is not None, "platform/sdl/CMakeLists.txt has the tracer's block")
        script = tmp / "tracer_block.cmake"
        script.write_text('function(target_include_directories)\nendfunction()\nfunction(target_compile_definitions)\n'
                          '  message(STATUS "DEFINED ${ARGN}")\nendfunction()\n' + (block.group(0) if block else "") +
                          'message(STATUS "WENT ON")\n', encoding="utf-8", newline="\n")

        def tracer_block(folder=None, require=None):
            env = {k: v for k, v in os.environ.items() if k != "NEBULA_REQUIRE_RT"}
            if require is not None:
                env["NEBULA_REQUIRE_RT"] = require
            more = ["-DGALAXY_RT_SHADER_DIR_SPIRV=%s" % folder.as_posix()] if folder else []
            done = subprocess.run([cmake, *more, "-P", str(script)], env=env, capture_output=True, text=True)
            return done.returncode, done.stdout + done.stderr

        code, said = tracer_block(require="ON")
        check(code != 0 and "package with ray tracing" in said and "WENT ON" not in said,
              "planted: a package configure with no tracer shaders stops: %d %r" % (code, said[-300:]))
        code, said = tracer_block()
        check(code == 0 and "ray tracing will not" in said and "WENT ON" in said, "a developer's configure without them warns and goes on: %r" % said[-300:])
        headers = tmp / "headers"
        headers.mkdir()
        (headers / "rt_shaders_spirv.h").write_text("// stand-in\n", encoding="utf-8")
        code, said = tracer_block(folder=headers, require="ON")
        check(code == 0 and "GALAXY_RT_SPIRV=1" in said, "with the shaders' folder the tracer is built in: %d %r" % (code, said[-300:]))

# The update manifests: the game on Windows takes a Setup only with Nebula-Setup.exe.manifest and its signature.
with tempfile.TemporaryDirectory(prefix="release-manifest-") as folder:
    dist = pathlib.Path(folder) / "dist"
    dist.mkdir()
    (dist / "Nebula-Setup.exe").write_bytes(b"MZ setup")
    python = pathlib.Path(sys.executable).as_posix()
    script = 'python() { "%s" "$@"; }\n' % python + step_script("The update manifest")
    env = dict(os.environ, RUNNER_TEMP=pathlib.Path(folder).as_posix(), VERSION="2.0.0")
    done = subprocess.run([bash(), "-c", script], cwd=TREE, env=env, capture_output=True, text=True)
    manifest = dist / "Nebula-Setup.exe.manifest"
    text = manifest.read_text(encoding="ascii") if manifest.is_file() else ""
    check(done.returncode == 0 and "version=2.0.0\nasset=Nebula-Setup.exe\nsize=8\n" in text,
          "the Windows job writes Nebula-Setup.exe.manifest: %d %r %s" % (done.returncode, text, done.stderr[-300:]))
windows = job_text("windows-setup")
check("dist/*Setup.exe.manifest" in windows.split("- name: Keep its manifest")[-1].split("- name:")[0],
      "the Windows job keeps the Setup's manifest")
for job, pattern in (("linux", "*.tar.gz"), ("macos", "macOS.zip")):
    check("tools/release_manifest.py" in job_text(job), "the %s job writes its package's manifest" % job)
linux_job = job_text("linux")
check(re.search(r'"\$RUNNER_TEMP"/dist-appimage/\*\.AppImage; do\n +python3 tools/release_manifest\.py', linux_job) is not None,
      "the Linux job writes the AppImage's manifest")
check("${{ runner.temp }}/dist-appimage/*" in linux_job.split("- name: Keep it")[-1], "the Linux job keeps the AppImage and its manifest")
signing = (TREE / "installer" / "sign-release.ps1").read_text(encoding="utf-8")
listed = re.search(r"\$manifests = @\(([^)]*)\)", signing)
names = re.findall(r'"\$prefix-([^"]+)\.manifest"', listed.group(1)) if listed else []
appimage = re.search(r'\$appImage = "\$prefix-([^"]+)"', signing)
names += [appimage.group(1)] if appimage and '"$appImage.manifest"' in (listed.group(1) if listed else "") else []
check(sorted(names) == ["Linux-x64.tar.gz", "Linux-x86_64.AppImage", "Setup.exe", "macOS.zip"],
      "sign-release.ps1 signs the four manifests: %s" % names)
linux_asset = (TREE / "runtime" / "src" / "update" / "update_install_linux.cpp").read_text(encoding="utf-8")
check('"Nebula-Linux-"' in linux_asset and '".AppImage"' in linux_asset, "the Linux update check asks for Nebula-Linux-<arch>.AppImage")
windows_asset = (TREE / "runtime" / "src" / "update" / "update_install_windows.cpp").read_text(encoding="utf-8")
check('"Nebula-Setup.exe"' in windows_asset and '"Nebula-Beta-Setup.exe"' in windows_asset,
      "the Windows update check asks for Nebula-Setup.exe (and the beta's)")

# D-09: files reach a release only through tools/release_upload.sh, which adds them to a draft and refuses a published
# release; the draft step uses a draft again and refuses a published one. Both run by bash with a stand-in gh that
# answers isDraft as planted and logs what it was asked.
check("gh release upload" not in WORKFLOW.replace(step_script("The draft release"), ""), "no job uploads but through release_upload.sh")

PACKAGE_JOBS = ("windows-setup", "linux", "macos", "android")
CHECK_JOBS = {"check-windows": "windows-setup", "check-linux": "linux", "check-macos": "macos", "check-android": "android"}
CHECK_ACTION = (TREE / ".github" / "actions" / "release-check" / "action.yml").read_text(encoding="utf-8").replace("\r\n", "\n")


def release_faults(workflow, action=CHECK_ACTION):
    """What lets `workflow` hand out a package tools/release_check.ps1 did not pass."""
    def job(name):
        match = re.search(r"^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % re.escape(name), workflow, flags=re.S | re.M)
        return match.group(1) if match else ""

    names = re.findall(r"(?m)^  ([a-z0-9-]+):$", workflow.partition("\njobs:\n")[2])
    bad = ["the %s job adds to the release itself" % n for n in names if re.search(r"(?m)^ *[^#\n]*(?:bash|sh) +tools/release_upload\.sh", job(n))]
    bad += ["the %s job takes the action that adds to the release" % n for n in names
            if n not in CHECK_JOBS and "uses: ./.github/actions/release-check" in job(n)]
    for name, package_job in CHECK_JOBS.items():
        head, _, body = job(name).partition("\n    steps:\n")
        needs = re.search(r"needs: \[([^\]]*)\]", head)
        if not needs or not {"release", "lumakit", package_job} <= {n.strip() for n in needs.group(1).split(",")}:
            bad.append("the %s job does not wait for its package and the LumaKit check" % name)
        if "runs-on: windows-" not in head:
            bad.append("the %s job is not on Windows" % name)
        if "continue-on-error" in head + body or body.count("uses: ./.github/actions/release-check\n") != 1 or re.search(r"(?m)^ +(?:run|if):", body):
            bad.append("the %s job is not the release check alone, failing with it" % name)
        given = re.search(r"(?m)^          package: (\S+)$", body)
        for artifact in re.findall(r"upload-artifact@[^\n]*\n\s+with:\n\s+name: (\S+)", job(package_job)):
            if not given or not artifact.startswith(given.group(1)):
                bad.append("the %s artifact of the %s job is not checked" % (artifact, package_job))
        for value in ("publish: ${{ needs.release.outputs.publish }}", "tag: ${{ needs.release.outputs.tag }}"):
            if "          %s\n" % value not in body:
                bad.append("the %s job is not told %s" % (name, value))
    all_steps = re.split(r"(?m)^    - ", action.partition("\n  steps:\n")[2])[1:]
    if "continue-on-error" in action:
        bad.append("the release check goes on past a failure")
    download = [i for i, s in enumerate(all_steps) if "actions/download-artifact@" in s and "pattern: ${{ inputs.package }}*" in s
                and "merge-multiple: true" in s and "path: ${{ runner.temp }}/dist\n" in s]
    checked = [i for i, s in enumerate(all_steps) if re.search(
        r"\.\\tools\\release_check\.ps1 -Path \(Join-Path \$env:RUNNER_TEMP 'dist'\) -SkipDefender -NoPrivateTerms -SkipSource\n\s+exit \$LASTEXITCODE\n", s)
        and not re.search(r"(?m)^\s+if:", s) and "shell: powershell" in s]
    uploads = [i for i, s in enumerate(all_steps) if "tools/release_upload.sh" in s]
    if len(download) != 1:
        bad.append("the release check does not take the package's artifact")
    if len(checked) != 1:
        bad.append("the release check is not run on it, failing with it")
    if len(uploads) != 1 or not checked or not uploads[0] > checked[0]:
        bad.append("the package is not added to the release after its check")
    elif re.findall(r"(?m)^\s+if: (.*)$", all_steps[uploads[0]]) != ["inputs.publish == 'true'"]:
        bad.append("the upload does not wait for the check's success")
    return bad


check(not release_faults(WORKFLOW), "release.yml: %s" % release_faults(WORKFLOW))
for what, taken, given in (
        ("a package job that uploads itself", "      - name: Keep it\n",
         "      - name: Add it now\n        run: bash tools/release_upload.sh \"$TAG\" dist/*\n      - name: Keep it\n"),
        ("a package job that takes the action", "      - name: Keep it\n", "      - uses: ./.github/actions/release-check\n      - name: Keep it\n"),
        ("a check job that does not wait for the Linux package", "needs: [release, lumakit, linux]", "needs: [release, lumakit]"),
        ("a check job that does not wait for the LumaKit check", "needs: [release, lumakit, macos, macos-intel]", "needs: [release, macos, macos-intel]"),
        ("a package the check does not take", "          package: linux-x64\n", "          package: linux-x32\n"),
        ("a check job that is not told what it checks for", "          publish: ${{ needs.release.outputs.publish }}\n", "          publish: 'true'\n"),
        ("a check job that goes on past a failure", "    name: Release check (android)\n",
         "    name: Release check (android)\n    continue-on-error: true\n")):
    planted = WORKFLOW.replace(taken, given, 1)
    check(planted != WORKFLOW and release_faults(planted), "planted: %s is refused" % what)
for what, taken, given in (
        ("no run of the release check", ".\\tools\\release_check.ps1 -Path", "Write-Output"),
        ("a check whose failure is dropped", "        exit $LASTEXITCODE\n", "        exit 0\n"),
        ("a check that may be skipped", "    - name: Release check\n", "    - name: Release check\n      if: false\n"),
        ("an upload that goes on after a failed check", "      if: inputs.publish", "      if: always() && inputs.publish"),
        ("another folder checked than uploaded", "path: ${{ runner.temp }}/dist\n", "path: ${{ runner.temp }}/other\n"),
        ("a check that goes on past a failure", "    - name: Release check\n", "    - name: Release check\n      continue-on-error: true\n")):
    planted = CHECK_ACTION.replace(taken, given, 1)
    check(planted != CHECK_ACTION and release_faults(WORKFLOW, planted), "planted: %s is refused" % what)


# The Linux package's ray tracer, and each link of the way there taken away.
RT_ACTION = (TREE / ".github" / "actions" / "rt-spirv" / "action.yml").read_text(encoding="utf-8").replace("\r\n", "\n")


def linux_tracer_faults(workflow, action=RT_ACTION):
    def job(name):
        match = re.search(r"^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % re.escape(name), workflow, flags=re.S | re.M)
        return match.group(1) if match else ""

    makes, linux, bad = job("rt-spirv-linux"), job("linux-part"), []
    head = linux.partition("\n    steps:")[0]
    if not re.search(r'compile_rt_shaders\.py spirv "\$dxc" "\$out/rt_shaders_spirv\.h"', action) or not re.search(
            r"uses: \./\.github/actions/rt-spirv\n\s+with:\n\s+system: linux\n", makes):
        bad.append("nothing makes the tracer's shaders for Linux")
    if "name: rt-spirv-${{ inputs.system }}\n" not in action or "/rt-spirv/rt_shaders_spirv.h\n" not in action:
        bad.append("they are not kept")
    if not re.search(r"needs: \[[^\]]*\brt-spirv-linux\b[^\]]*\]", head) or "\n    if:" in head:
        bad.append("the Linux job does not wait for them")
    if not re.search(r"download-artifact@[^\n]*\n\s+with:\n\s+name: rt-spirv-linux\n\s+path: \$\{\{ runner\.temp \}\}/rt-header\n", linux):
        bad.append("the Linux job does not take them")
    if "NEBULA_REQUIRE_RT: 'ON'" not in head:
        bad.append("a Linux build without the tracer does not stop")
    if not re.search(r'sh platform/linux/build_linux\.sh [^\n]*-r "\$RUNNER_TEMP/rt-header"', linux):
        bad.append("the Linux build is made without -r")
    return bad


check(not linux_tracer_faults(WORKFLOW), "release.yml: %s" % linux_tracer_faults(WORKFLOW))
for what, taken, given in (
        ("the shaders' own job", "          system: linux\n", "          system: metal\n"),
        ("the wait for them", "needs: [release, ffx-shaders, rt-spirv-linux]", "needs: [release, ffx-shaders]"),
        ("their success", "    needs: [release, ffx-shaders, rt-spirv-linux]\n",
         "    needs: [release, ffx-shaders, rt-spirv-linux]\n    if: ${{ !cancelled() }}\n"),
        ("their artifact", "name: rt-spirv-linux\n          path: ${{ runner.temp }}/rt-header\n", "name: other\n          path: x\n"),
        ("the requirement", "NEBULA_REQUIRE_RT: 'ON'", "NEBULA_REQUIRE_RT: 'OFF'"),
        ("-r", ' -r "$RUNNER_TEMP/rt-header"', "")):
    planted = WORKFLOW.replace(taken, given)
    check(planted != WORKFLOW and linux_tracer_faults(planted), "planted: a Linux package without %s is refused" % what)
planted = RT_ACTION.replace("compile_rt_shaders.py spirv", "compile_rt_shaders.py query")
check(planted != RT_ACTION and linux_tracer_faults(WORKFLOW, planted), "planted: a Linux package without the shaders' compile is refused")


def kept_shader_faults(action):
    """What lets a build take tracer shaders that were made from something else than its own sources."""
    bad = []
    key = re.search(r"(?m)^        key: (rt-spirv-.*)$", action)
    if not key or "${{ inputs.system }}" not in key.group(1) or "${{ env.DXC_SHA256 }}" not in key.group(1) or not {
            "'runtime/shaders/**'", "'runtime/src/render/rt/rt_bindings.hlsli'", "'tools/dev/compile_rt_shaders.py'",
            "'.github/actions/rt-spirv/action.yml'"} <= set(re.findall(r"'[^']*'", key.group(1))):
        bad.append("the key leaves out something they are made from")
    if "restore-keys" in action:
        bad.append("shaders of another key are taken")
    whole = [s for s in re.split(r"(?m)^    - ", action) if s.startswith("name: Every shader is there")]
    if len(whole) != 1 or "if:" in whole[0].partition("run:")[0] or '[ "$shaders" -gt 0 ] && [ "$shaders" -eq "$compiled" ]' not in whole[0]:
        bad.append("kept shaders are not counted")
    return bad


check(not kept_shader_faults(RT_ACTION), "the rt-spirv action: %s" % kept_shader_faults(RT_ACTION))
for what, taken, given in (("the sources in the key", "'runtime/shaders/**', ", ""), ("the compiler in the key", "-${{ env.DXC_SHA256 }}", ""),
                           ("the count", "    - name: Every shader is there\n", "    - name: Every shader is there\n      if: steps.kept.outputs.cache-hit != 'true'\n"),
                           ("an exact key", "    - name: DirectX Shader Compiler\n", "        restore-keys: rt-spirv-\n    - name: DirectX Shader Compiler\n")):
    planted = RT_ACTION.replace(taken, given, 1)
    check(planted != RT_ACTION and kept_shader_faults(planted), "planted: kept shaders without %s are refused" % what)


def linux_build(require, **more):
    """platform/linux/build_linux.sh with stand-in deps and LLVM, no -r and no dxc: (exit code, output)."""
    with tempfile.TemporaryDirectory(prefix="release-linux-") as folder:
        folder = pathlib.Path(folder)
        (folder / "llvm" / "bin").mkdir(parents=True)
        (folder / "deps").mkdir()
        for tool in ("clang", "clang++", "ld.lld"):
            (folder / "llvm" / "bin" / tool).write_text("#!/bin/sh\nexit 1\n", encoding="utf-8", newline="\n")
            (folder / "llvm" / "bin" / tool).chmod(0o755)
        env = {k: v for k, v in os.environ.items() if k not in ("NEBULA_REQUIRE_RT", "NEBULA_REQUIRE_FSR3")}
        env["NEBULA_REQUIRE_RT"] = require
        # No dxc from here: the shell's own tools alone. The script's next step, the tree's platform checks, is stood in
        # for by a python3 that says it was reached.
        done = subprocess.run([bash(), "-c", 'export PATH=/usr/bin:/bin; python3() { echo "went on to build"; exit 7; }; '
                               '. "$0"', (TREE / "platform" / "linux" / "build_linux.sh").as_posix(),
                               "-d", (folder / "deps").as_posix(), "-l", (folder / "llvm").as_posix(), "-w", (folder / "work").as_posix()],
                              env=env, capture_output=True, text=True)
        return done.returncode, done.stdout + done.stderr


code, said = linux_build("ON")
check(code == 2 and "package with ray tracing" in said and "went on to build" not in said,
      "planted: a Linux package build with no tracer shaders stops before it builds: %d %r" % (code, said[-300:]))
code, said = linux_build("")
check(code == 7 and "this build holds no ray tracer" in said, "a developer's build without them goes on and says so: %d %r" % (code, said[-300:]))

FAKE_GH = r"""#!/bin/sh
echo "$*" >> '@LOG@'
case "$1 $2" in
'release view')
  case "$*" in
  *assets*) for name in @ASSETS@; do [ -e '@LOG@'."$name" ] || printf '%s\n' "$name"; done ;;
  *) case '@STATE@' in draft) echo true ;; published) echo false ;; *) exit 1 ;; esac ;;
  esac ;;
'release delete-asset')
  case ' @TAKEN@ ' in *" $4 "*) touch '@LOG@'."$4"; exit 1 ;; esac
  case ' @STUCK@ ' in *" $4 "*) exit 1 ;; esac ;;
esac
exit 0
"""


def with_gh(script, state, assets=(), taken="", stuck=""):
    """Runs a script with a stand-in gh on PATH: state is 'draft', 'published' or 'none', assets the release's files; the one
    named `taken` is deleted by somebody else in the moment it is asked for, `stuck` cannot be deleted. (exit code, gh's log, output)."""
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)
        log = folder / "gh.log"
        text = FAKE_GH.replace("@LOG@", log.as_posix()).replace("@STATE@", state).replace("@ASSETS@", " ".join(assets) or "''")
        text = text.replace("@TAKEN@", taken).replace("@STUCK@", stuck)
        (folder / "gh").write_text(text, encoding="utf-8", newline="\n")
        (folder / "gh").chmod(0o755)
        # The stand-in first on PATH (bash takes a Windows PATH from its environment); a script that would reach the real gh
        # stops first, so no test talks to GitHub.
        env = dict(os.environ, GITHUB_REPOSITORY="owner/repo", GH_TOKEN="x", TAG="v2.0.0", VERSION="2.0.0",
                   PATH=str(folder) + os.pathsep + os.environ.get("PATH", ""))
        guard = 'case "$(command -v gh)" in */%s/gh) ;; *) echo "the stand-in gh is not the one found: $(command -v gh)"; exit 99 ;; esac; '
        done = subprocess.run([bash(), "-c", guard % folder.name + script],
                              cwd=TREE, env=env, capture_output=True, text=True)
        return done.returncode, log.read_text(encoding="utf-8") if log.is_file() else "", done.stdout + done.stderr


# The release check's upload step, on a planted folder as the artifacts unpack: every file of every folder, to a draft.
with tempfile.TemporaryDirectory(prefix="release-upload-") as folder:
    for name in ("dist/Nebula-Linux-x64.tar.gz", "dist-appimage/Nebula-Linux-x86_64.AppImage", "Nebula-Setup.exe"):
        path = pathlib.Path(folder) / "dist" / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"x")
    step = CHECK_ACTION.partition("- name: Add it to the release")[2]
    script = "\n".join(line[8:] for line in step.partition("run: |\n")[2].split("\n")) or "echo no upload step"


    code, asked, out = with_gh('command -v cygpath >/dev/null || cygpath() { echo "$2"; }; export RUNNER_TEMP="%s"\n' % pathlib.Path(folder).as_posix()
                               + script, "draft")
    sent = [line for line in asked.splitlines() if line.startswith("release upload")]
    check(code == 0 and len(sent) == 1 and all(n in sent[0] for n in ("Nebula-Linux-x64.tar.gz", "Nebula-Linux-x86_64.AppImage", "Nebula-Setup.exe")),
          "the release check adds every file of the artifact: %d %r %s" % (code, sent, out[-300:]))

DENOISER_JOBS = ("denoiser-windows", "denoiser", "denoiser-check")


def denoiser_faults(workflow):
    """What keeps `workflow` from building the denoiser's archives, or lets it hand them out by itself."""
    def job(name):
        match = re.search(r"^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % re.escape(name), workflow, flags=re.S | re.M)
        return match.group(1) if match else ""

    jobs = {name: job(name) for name in DENOISER_JOBS}
    bad = ["no %s job" % name for name, text in jobs.items() if not text]
    for name, text in jobs.items():
        if re.search(r"release_upload\.sh|gh release (?:upload|create|edit)|gh api|continue-on-error", text):
            bad.append("the %s job hands something out, or goes on past a failure" % name)
    for name in DENOISER_JOBS[:2]:
        if "ctest --test-dir" not in jobs[name] or "pack.py zip" not in jobs[name]:
            bad.append("the %s job does not test the plug-in, or does not pack it" % name)
    if "system: linux64" not in jobs["denoiser"] or "system: macos" not in jobs["denoiser"]:
        bad.append("a system is missing")
    if "name: nebula-nrd-win64" not in jobs["denoiser-windows"] or "name: nebula-nrd-${{ matrix.system }}" not in jobs["denoiser"]:
        bad.append("an archive is not kept under its name")
    asked = jobs["denoiser-check"].partition("      - name: The release's archives\n")[2]
    if not asked or re.search(r"(?m)^        if:", asked.partition("\n      - ")[0]):
        bad.append("the release's archives are not looked at in every run")
    if [n for n in PACKAGE_JOBS + tuple(CHECK_JOBS) if "denoiser" in job(n).split("runs-on")[0]]:
        bad.append("a package waits for the denoiser")
    return bad


check(not denoiser_faults(WORKFLOW), "release.yml's denoiser jobs: %s" % denoiser_faults(WORKFLOW))
for what, taken, given in (
        ("an archive added to the release", '          python3 -X utf8 -I tools/nrd_plugin/pack.py check "$RUNNER_TEMP/asked"\n',
         '          gh release upload "$TAG" "$RUNNER_TEMP"/built/*\n'),
        ("a plug-in that is not tested", '          ctest --test-dir "$RUNNER_TEMP/nrd" --output-on-failure\n', ""),
        ("no plug-in for the Mac", "          - system: macos\n", "          - system: other\n"),
        ("an archive under another name", "          name: nebula-nrd-win64\n", "          name: plugin\n"),
        ("a release whose archives nobody looks at", "      - name: The release's archives\n", "      - name: The release's archives\n        if: needs.release.outputs.publish == 'true'\n")):
    planted = WORKFLOW.replace(taken, given, 1)
    check(planted != WORKFLOW and denoiser_faults(planted), "planted: %s is refused" % what)
sys.path.insert(0, str(TREE / "tools" / "nrd_plugin"))
import pack  # noqa: E402
with tempfile.TemporaryDirectory(prefix="release-denoiser-") as folder:
    folder = pathlib.Path(folder)
    heads = {"win64": b"MZ", "linux64": b"\x7fELF\x02", "macos": b"\xca\xfe\xba\xbe"}
    archives = {system: pack.zipped(system, {library: heads[system] + b"library", "NRD-LICENSE.txt": b"NVIDIA RTX SDKs LICENSE",
                                             "NOTICE-NVIDIA.txt": pack.SENTENCE}) for system, _, library in pack.SYSTEMS}
    for name, data in (("tools/nrd_plugin/pack.py", (TREE / "tools/nrd_plugin/pack.py").read_bytes()),
                       ("runtime/include/galaxy/nrd_packages.h", pack.table_text(archives, "v9.8.7").encode())):
        (folder / name).parent.mkdir(parents=True, exist_ok=True)
        (folder / name).write_bytes(data)
    step = step_script("The release's archives")
    # The stand-in gh takes a file of the planted release v9.8.7: gh release download TAG --repo R --pattern NAME --dir DIR.
    head = ('python3() { "%s" "$@"; }\nsleep() { :; }\ngh() { [ "$1 $2 $3" = "release download v9.8.7" ] && mkdir -p "$9" && cp "release/$7" "$9/"; }\n'
            % pathlib.Path(sys.executable).as_posix())
    # GitHub answers the third time it is asked.
    flaky = head.replace('gh() { ', 'gh() { echo x >> "$RUNNER_TEMP/asks"; [ $(($(wc -l < "$RUNNER_TEMP/asks") % 3)) = 0 ] || return 1; ')
    other = pack.zipped("macos", {"libnebula_nrd.dylib": heads["macos"] + b"another build", "NRD-LICENSE.txt": b"NVIDIA RTX SDKs LICENSE",
                                  "NOTICE-NVIDIA.txt": pack.SENTENCE})
    for what, release, right in (("the table's archives", archives, True), ("no archive for Linux", {**archives, "linux64": None}, False),
                                 ("another build's archive", {**archives, "macos": other}, False)):
        shutil.rmtree(folder / "release", ignore_errors=True)
        shutil.rmtree(folder / "temp", ignore_errors=True)
        (folder / "release").mkdir()
        (folder / "temp").mkdir()
        for system, data in release.items():
            if data is not None:
                (folder / "release" / pack.archive_name(system)).write_bytes(data)
        env = dict(os.environ, RUNNER_TEMP=(folder / "temp").as_posix(), GITHUB_REPOSITORY="owner/repo", GH_TOKEN="x")
        done = subprocess.run([bash(), "-e", "-o", "pipefail", "-c", head + step], cwd=folder, env=env, capture_output=True, text=True)
        said = done.stdout + done.stderr
        check((done.returncode == 0) == right and (right or "nebula-nrd-" in said), "%s on the release: %d %s" % (what, done.returncode, said[-300:]))
    for what, script, right in (("downloads that fail twice", step, True),
                                ("planted: one try alone", step.replace("for attempt in 1 2 3", "for attempt in 1"), False)):
        shutil.rmtree(folder / "release", ignore_errors=True)
        shutil.rmtree(folder / "temp", ignore_errors=True)
        (folder / "release").mkdir()
        (folder / "temp").mkdir()
        for system, data in archives.items():
            (folder / "release" / pack.archive_name(system)).write_bytes(data)
        env = dict(os.environ, RUNNER_TEMP=(folder / "temp").as_posix(), GITHUB_REPOSITORY="owner/repo", GH_TOKEN="x")
        done = subprocess.run([bash(), "-e", "-o", "pipefail", "-c", flaky + script], cwd=folder, env=env, capture_output=True, text=True)
        check((done.returncode == 0) == right, "%s of the release's archives: %d %s" % (what, done.returncode, (done.stdout + done.stderr)[-300:]))

upload = 'sh tools/release_upload.sh "$TAG" dist/Nebula-Setup.exe'
code, asked, _ = with_gh(upload, "draft")
check(code == 0 and "release upload v2.0.0 dist/Nebula-Setup.exe --repo owner/repo --clobber" in asked and "delete-asset" not in asked,
      "release_upload.sh adds files to a draft: %d %r" % (code, asked))
code, asked, _ = with_gh(upload, "published")
check(code == 1 and "release upload" not in asked, "planted: release_upload.sh refuses a published release: %d %r" % (code, asked))
code, asked, _ = with_gh(upload, "none")
check(code == 1 and "release upload" not in asked, "planted: release_upload.sh refuses a release that is not there: %d %r" % (code, asked))
# A draft signed before: what was signed over the files put there again goes first, the rest stays.
signed = ("Nebula-Setup.exe", "Nebula-Setup.exe.sig", "Nebula-Setup.exe.manifest", "Nebula-Setup.exe.manifest.sig", "Nebula-Android.apk",
          "Nebula-Android.apk.sig", "Nebula-macOS.zip.manifest.sig", "SHA256SUMS")
code, asked, out = with_gh('sh tools/release_upload.sh "$TAG" dist/Nebula-Setup.exe dist/Nebula-Setup.exe.manifest', "draft", signed)
gone = sorted(line.split()[3] for line in asked.splitlines() if line.startswith("release delete-asset"))
check(code == 0 and gone == ["Nebula-Setup.exe.manifest.sig", "Nebula-Setup.exe.sig", "SHA256SUMS"] and asked.rstrip().endswith("--clobber"),
      "planted: a Setup put in a signed draft again takes its stale signatures away first: %d %s %r" % (code, gone, out[-300:]))
code, asked, out = with_gh('sh tools/release_upload.sh "$TAG" dist/Nebula-Android-unsigned.apk', "draft", signed)
gone = sorted(line.split()[3] for line in asked.splitlines() if line.startswith("release delete-asset"))
check(code == 0 and gone == ["Nebula-Android.apk", "Nebula-Android.apk.sig", "SHA256SUMS"],
      "planted: a new unsigned app takes the signed app made from the old one away: %d %s %r" % (code, gone, out[-300:]))
# Two packages' jobs at once: both want SHA256SUMS gone, one of them finds it gone already.
code, asked, out = with_gh('sh tools/release_upload.sh "$TAG" dist/Nebula-Setup.exe', "draft", signed, taken="SHA256SUMS")
check(code == 0 and asked.rstrip().endswith("--clobber"), "a file another job took away in the same moment is gone: %d %s" % (code, out[-300:]))
code, asked, out = with_gh('sh tools/release_upload.sh "$TAG" dist/Nebula-Setup.exe', "draft", signed, stuck="Nebula-Setup.exe.sig")
check(code == 1 and "release upload v2.0.0" not in asked and "stays on" in out, "planted: a stale signature that cannot be taken away stops the upload: %d %s" % (code, out[-300:]))
# The notes are checked before the draft takes them: its own step, only for a release, ahead of the draft step.
def notes_faults(workflow):
    at = workflow.find("      - name: The notes are finished\n")
    draft = workflow.find("      - name: The draft release\n")
    step = workflow[at:draft] if 0 <= at < draft else ""
    wanted = ("ASKED: ${{ steps.what.outputs.publish == 'true' || inputs.version != '' }}\n", "shell: pwsh\n",
              '$notes = ".github/release-notes/$env:VERSION.md"\n', "./tools/release_check.ps1 -ReleaseNotes $notes\n", "exit $LASTEXITCODE\n")
    return [w.strip() for w in wanted if w not in step] + (["continue-on-error"] if "continue-on-error" in step else [])


check(not notes_faults(WORKFLOW), "release.yml checks the notes before the draft is made: %s" % notes_faults(WORKFLOW))
for planted, fault in (("no step", WORKFLOW.replace("name: The notes are finished", "name: Gone")),
                       ("a dropped exit code", WORKFLOW.replace("          exit $LASTEXITCODE\n      - name: The draft release",
                                                                "      - name: The draft release")),
                       ("no notes named", WORKFLOW.replace("-ReleaseNotes ", "-Path "))):
    check(notes_faults(fault), "planted: %s before the draft is refused" % planted)

def notes_step(asked, written, script=None):
    """The notes' step run on a planted folder whose release check refuses: whether it was asked (exit 3) or passed by."""
    with tempfile.TemporaryDirectory(prefix="release-notes-") as folder:
        folder = pathlib.Path(folder)
        (folder / "tools").mkdir()
        (folder / "tools" / "release_check.ps1").write_text("exit 3\n", encoding="utf-8")
        if written:
            (folder / ".github" / "release-notes").mkdir(parents=True)
            (folder / ".github" / "release-notes" / "2.0.0.md").write_text("TBD\n", encoding="utf-8")
        (folder / "step.ps1").write_text(script or step_script("The notes are finished"), encoding="utf-8")
        shell = shutil.which("pwsh") or shutil.which("powershell")
        done = subprocess.run([shell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "step.ps1"], cwd=folder,
                              env=dict(os.environ, VERSION="2.0.0", ASKED=asked), capture_output=True, text=True)
        return done.returncode


for asked, written, code in (("true", False, 3), ("true", True, 3), ("false", True, 3), ("false", False, 0)):
    got = notes_step(asked, written)
    check(got == code, "the notes' step, asked %s, notes written %s: %d" % (asked, written, got))
planted = step_script("The notes are finished").replace("$env:ASKED -ne 'true' -and -not (Test-Path -LiteralPath $notes)", "$env:ASKED -ne 'true'")
check(notes_step("false", True, planted) != 3, "planted: a dry run that passes written notes by is seen")

draft_step = step_script("The draft release")
code, asked, _ = with_gh(draft_step, "none")
check(code == 0 and "release create v2.0.0" in asked, "the draft step creates a missing release as a draft: %d %r" % (code, asked))
code, asked, _ = with_gh(draft_step, "draft")
check(code == 0 and "release create" not in asked, "the draft step uses a draft that is there: %d %r" % (code, asked))
EDITED = "release edit v2.0.0 --repo owner/repo --notes-file .github/release-notes/2.0.0.md"
check(EDITED in asked, "a draft that is there takes the notes as they are now: %r" % asked)
code, asked, _ = with_gh(draft_step.replace("gh release edit", ": gh release edit"), "draft")
check(EDITED not in asked, "planted: a draft step that leaves the old notes is seen")
code, asked, _ = with_gh(draft_step, "published")
check(code == 1 and "release create" not in asked, "planted: the draft step refuses a published release: %d %r" % (code, asked))


# ---- check.yml's unit tests are built without link-time code generation; the programs players get keep it.
CHECK = (TREE / ".github" / "workflows" / "check.yml").read_text(encoding="utf-8").replace("\r\n", "\n")


def ipo_faults(check_yml, release_yml):
    def job(text, name):
        match = re.search(r"^  %s:\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)" % re.escape(name), text, flags=re.S | re.M)
        # Without the comments: the next job's stand at the end of this one.
        return re.sub(r"(?m)^\s*#.*$", "", match.group(1)) if match else ""

    bad = [] if "-DNEBULA_HOST_IPO=OFF " in job(check_yml, "windows-unit") else ["the unit tests are linked with link-time code generation"]
    for where, text, name in (("check.yml", check_yml, "windows"), ("release.yml", release_yml, "windows-hosts")):
        if not job(text, name) or "NEBULA_HOST_IPO" in job(text, name):
            bad.append("%s %s: the programs are not built as shipped" % (where, name))
    return bad


check(not ipo_faults(CHECK, WORKFLOW), str(ipo_faults(CHECK, WORKFLOW)))
for what, planted in (("unit tests with it", (CHECK.replace(" -DNEBULA_HOST_IPO=OFF", ""), WORKFLOW)),
                      ("the check's programs without it", (CHECK.replace("-DNEBULA_D3D11=ON `", "-DNEBULA_D3D11=ON -DNEBULA_HOST_IPO=OFF `"), WORKFLOW)),
                      ("the release's programs without it", (CHECK, WORKFLOW.replace("'-DNEBULA_D3D11=ON', ", "'-DNEBULA_D3D11=ON', '-DNEBULA_HOST_IPO=OFF', ")))):
    check(planted != (CHECK, WORKFLOW) and ipo_faults(*planted), "planted: %s is refused" % what)


# ---- what the check keeps under a name, the release asks for under the same: another name is an entry nobody writes.
def kept_names(workflow):
    return set(re.findall(r"actions/luma-cache\n        with:\n          name: (\w+)\n          leg: \$\{\{ matrix\.(\w+) \}\}\n", workflow))


def name_faults(workflow):
    bad = [] if kept_names(workflow) == kept_names(CHECK) and len(kept_names(CHECK)) == 4 else ["luma-cache: %s, the check keeps %s" % (
        sorted(kept_names(workflow)), sorted(kept_names(CHECK)))]
    for line in ("stages: windows-${{ matrix.program }}\n", "restore-keys: metal-prebuilt-\n"):
        if line not in workflow or line not in CHECK:
            bad.append("%s is not in both workflows" % line.strip())
    return bad


check(not name_faults(WORKFLOW), "release.yml: %s" % name_faults(WORKFLOW))
for what, taken, given in (("another leg", "          leg: ${{ matrix.abi }}\n", ""),
                           ("one entry for three renderers", "stages: windows-${{ matrix.program }}", "stages: windows"),
                           ("the Mac's libraries compiled again", "restore-keys: metal-prebuilt-", "restore-keys: metal-")):
    planted = WORKFLOW.replace(taken, given, 1)
    check(planted != WORKFLOW and name_faults(planted), "planted: %s is refused" % what)


# ---- a command piped into tee fails its step, every download gives up on a stalled server, no figures fail a job.
def step_faults(workflow):
    bad = []
    for step in re.split(r"(?m)^      - ", workflow):
        lines = [line.strip() for line in step.split("\n") if not line.lstrip().startswith("#")]
        name = lines[0][:60]
        if any("| tee " in line for line in lines) and "set -o pipefail" not in lines:
            bad.append("%s: a pipe into tee without set -o pipefail" % name)
        for line in lines:
            if re.match(r"curl ", line) and not all(flag in line for flag in ("--retry-all-errors", "--connect-timeout ", "--speed-limit ", "--speed-time ")):
                bad.append("%s: a download that can hang or give up at once" % name)
            if line.startswith(("run: sccache --show-stats", "sccache --show-stats")) and not line.endswith("|| true") and "shell: pwsh" not in lines:
                bad.append("%s: the cache's figures can fail the job" % name)
        # GitHub ends a pwsh step with $LASTEXITCODE, which the cache's last command leaves behind.
        stops = [i for i, line in enumerate(lines) if "sccache --stop-server | Out-Null" in line]
        if stops and "$global:LASTEXITCODE = 0" not in lines[stops[-1]:]:
            bad.append("%s: the cache's server ending can fail the step" % name)
    return bad


check(not step_faults(WORKFLOW), "release.yml: %s" % step_faults(WORKFLOW))
for what, taken, given in (("a start check without pipefail", "          set -o pipefail\n", ""),
                           ("a bare curl", " --retry-all-errors", ""),
                           ("figures that can fail a job", "sccache --show-stats || true", "sccache --show-stats"),
                           ("a cache server's end that can fail a step", "          $global:LASTEXITCODE = 0\n", "")):
    planted = WORKFLOW.replace(taken, given, 1)
    check(planted != WORKFLOW and step_faults(planted), "planted: %s is refused" % what)


# ---- platform/linux/build_linux.sh -o pack: the program folder from the parts' tars, nothing compiled.
def pack(leave_out=None, script=TREE / "platform" / "linux" / "build_linux.sh"):
    with tempfile.TemporaryDirectory(prefix="release-pack-") as folder:
        folder = pathlib.Path(folder)
        parts = {"host": ["host/nebula", "host/libSDL3.so.0", "cargo/dist/nebula-import", "cargo/dist/libnebula_import.so"],
                 "game": ["game/libsmg_game_plain.so"], "game-v2": ["game-x86-64-v2/libsmg_game_plain.so"]}
        (folder / "work").mkdir()
        for part, names in parts.items():
            if part == leave_out:
                continue
            with tarfile.open(folder / "work" / ("part-%s.tar" % part), "w") as tar:
                for name in names:
                    info = tarfile.TarInfo(name)
                    info.size, info.mode = len(part), 0o755
                    tar.addfile(info, io.BytesIO(part.encode()))
        done = subprocess.run([bash(), "-c", 'uname() { echo x86_64; }; python3() { :; }; . "$0"', script.as_posix(),
                               "-o", "pack", "-n", "-w", (folder / "work").as_posix()], capture_output=True, text=True)
        made = sorted(p.relative_to(folder / "work" / "bin").as_posix() for p in (folder / "work" / "bin").rglob("*") if p.is_file())
        return done.returncode, made, done.stderr


code, made, said = pack()
check(code == 0 and made == ["libSDL3.so.0", "libnebula_import.so", "libsmg_game_plain.so", "nebula", "nebula-import",
                             "x86-64-v2/libsmg_game_plain.so"], "the parts make the program folder: %d %s %s" % (code, made, said[-300:]))
for part in ("host", "game", "game-v2"):
    code, made, said = pack(leave_out=part)
    check(code != 0 and not made and "no " in said, "planted: a program folder without the %s part is refused: %d %s" % (part, code, made))


# ---- the shader tools' key is the same in the release, whose Android job writes the diagnostics header first.
TOOLS_ACTION = (TREE / ".github" / "actions" / "shader-tools" / "action.yml").read_text(encoding="utf-8").replace("\r\n", "\n")


def tools_key_faults(action):
    key = re.search(r"(?m)^        key: (host-tools-.*)$", action)
    return [] if key and "'runtime/include/galaxy/**', '!runtime/include/galaxy/diag_endpoint_local.h'," in key.group(1) else [
        "the shader tools' key holds the release's diagnostics header"]


check(not tools_key_faults(TOOLS_ACTION), str(tools_key_faults(TOOLS_ACTION)))
planted = TOOLS_ACTION.replace("'!runtime/include/galaxy/diag_endpoint_local.h', ", "")
check(planted != TOOLS_ACTION and tools_key_faults(planted), "planted: a key with the diagnostics header is refused")

if failures:
    print("release_workflow_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_workflow_test.py: pass")
