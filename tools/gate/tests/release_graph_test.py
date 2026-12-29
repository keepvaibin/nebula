"""release_graph_test.py: which of the release workflow's jobs waits for which, and what goes on a release when one fails.

python -X utf8 -I tools/gate/tests/release_graph_test.py

- `needs:` and `if:` of every job of .github/workflows/release.yml are read and played through as GitHub does: a release, a
  pre-release (no mod support: the LumaKit check is left out), a dry run, and each of them with each job failing in turn.
- Everything waits for the release job, whose first steps are the source check (tools/preflight.py), which compiles nothing, and the
  guard; and no package waits for another system's, nor for the LumaKit check: a package job waits for the jobs whose files it packs and no other.
- The Mac app's halves, the Android app's processors and halves and the Linux package's parts are built at the same time, and one
  that failed leaves no package. A job that takes another's steps (a YAML alias) is held to that job's steps through the alias.
- The LumaKit check waits for the AVX2 game module alone.
- A newer dry run ends the older one of its branch; nothing ends a tag's run.
- A package goes on a release when its own job passed and the LumaKit check passed, or the release has no mod support and it was
  left out; whatever else failed. The Mac app also waits for its start check on an Intel Mac. A LumaKit check that failed, or was left out because the game module failed, holds all four.
- What the release was checked with before the jobs were taken apart (12-26) is still there: KEPT names each check, gate and pin
  with the job or action it is in. One that is taken out of the workflow is taken out here, with a line in
  docs/plan/strictness-log.tsv that says who allowed it.
- A tag's run writes no cache (it reads main's), and no job has more than the workflow's own permissions.
Every rule is also run on a workflow with the fault planted, which it must refuse.
"""
import pathlib
import re
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
WORKFLOW = (TREE / ".github" / "workflows" / "release.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
ACTIONS = {p.parent.name: p.read_text(encoding="utf-8").replace("\r\n", "\n") for p in (TREE / ".github" / "actions").glob("*/action.yml")}
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


class Job:
    def __init__(self, name, text):
        self.name, self.text = name, text
        self.head = text.partition("\n    steps:\n")[0]
        needs = re.search(r"(?m)^    needs: (?:\[([^\]]*)\]|(\S+))$", self.head)
        self.needs = [n.strip() for n in (needs.group(1) or needs.group(2)).split(",")] if needs else []
        when = re.search(r"(?m)^    if: (.*)$", self.head)
        self.when = re.sub(r"^\$\{\{(.*)\}\}$", r"\1", when.group(1)).strip() if when else ""


def jobs_of(workflow):
    body = workflow.partition("\njobs:\n")[2]
    return {m.group(1): Job(m.group(1), m.group(2)) for m in re.finditer(r"(?ms)^  ([a-z0-9-]+):\n(.*?)(?=^  [a-z0-9-]+:\n|\Z)", body)}


def before(jobs, name):
    """Every job this one waits for, through others too."""
    found, waiting = set(), list(jobs[name].needs)
    while waiting:
        at = waiting.pop()
        if at not in found:
            found.add(at)
            waiting += jobs[at].needs
    return found


def play(jobs, outputs, failing=()):
    """{job: success, failure or skipped} as GitHub would have it. outputs: {job: {name: value}} of the jobs that pass."""
    done = {}
    while len(done) < len(jobs):
        ready = [j for j in jobs.values() if j.name not in done and all(n in done for n in j.needs)]
        if not ready:
            raise ValueError("jobs that wait for each other: %s" % sorted(set(jobs) - set(done)))
        for job in ready:
            # success(), which a condition without a status function has in front: every job before this one passed.
            passed = all(done[n] == "success" for n in before(jobs, job.name))
            words = {"!cancelled()": "True", "always()": "True", "success()": str(passed), "failure()": str(not passed)}
            text = job.when or "success()"
            if not any(w.strip("!") in text for w in words):
                text = "success() && (%s)" % text
            for word, value in words.items():
                text = text.replace(word, value)
            text = re.sub(r"needs\.([\w-]+)\.result", lambda m: repr(done[m.group(1)] if m.group(1) in job.needs else ""), text)
            text = re.sub(r"needs\.([\w-]+)\.outputs\.(\w+)", lambda m: repr(
                outputs.get(m.group(1), {}).get(m.group(2), "") if m.group(1) in job.needs and done[m.group(1)] == "success" else ""), text)
            text = text.replace("&&", " and ").replace("||", " or ")
            if re.sub(r"'[^']*'|True|False|and|or|==|!=|[()\s]", "", text):
                raise ValueError("%s: a condition this test does not read: %s" % (job.name, job.when))
            done[job.name] = ("failure" if job.name in failing else "success") if eval(text, {"__builtins__": {}}) else "skipped"
    return done


# package job -> (its check job, the only jobs it may wait for)
# What holds a package back besides its own job and LumaKit.
ALSO = {"macos": ("macos-intel",)}
PACKAGES = {
    "windows-setup": ("check-windows", {"release", "rt-dxil", "rt-spirv-linux", "windows-hosts", "windows-game", "windows-game-v2",
                                        "windows-importer"}),
    "linux": ("check-linux", {"release", "ffx-shaders", "rt-spirv-linux", "linux-part", "linux-game"}),
    "macos": ("check-macos", {"release", "rt-spirv", "macos-part"}),
    "android": ("check-android", {"release", "ffx-shaders", "android-part", "android-game"}),
}
# What a package job takes files from: it waits for each by name.
TAKES = {
    "windows-setup": {"windows-hosts", "windows-game", "windows-game-v2", "windows-importer"},
    "linux": {"linux-part", "linux-game"},
    "android": {"android-part", "android-game"},
    "windows-hosts": {"rt-dxil", "rt-spirv-linux"},
}
RELEASE = {"release": {"publish": "true", "mods": "ON", "tag": "v2.1.0"}, "denoiser-plan": {"build": "false"}}
BETA = {"release": {"publish": "true", "mods": "OFF", "tag": "v2.1.0-beta.1"}, "denoiser-plan": {"build": "true"}}
DRY = {"release": {"publish": "false", "mods": "ON", "tag": ""}, "denoiser-plan": {"build": "true"}}


def graph_faults(workflow):
    bad = []
    try:
        jobs = jobs_of(workflow)
        for package, (checks, allowed) in PACKAGES.items():
            more = before(jobs, package) - allowed
            if more:
                bad.append("%s waits for %s" % (package, ", ".join(sorted(more))))
            if not {"lumakit", package, "release", *ALSO.get(package, ())} <= set(jobs[checks].needs):
                bad.append("%s does not wait for its package and the LumaKit check" % checks)
        for name in ("windows-game", "windows-game-v2", "windows-importer", "ffx-shaders", "rt-dxil", "rt-spirv", "rt-spirv-linux",
                     "linux-game", "android-game"):
            if before(jobs, name) != {"release"}:
                bad.append("%s could start at once and waits for more than the release job" % name)
        for name, taken in TAKES.items():
            if not taken <= set(jobs[name].needs):
                bad.append("%s does not wait for %s" % (name, ", ".join(sorted(taken - set(jobs[name].needs)))))
        if before(jobs, "windows-hosts") - {"release", "rt-dxil", "rt-spirv-linux"}:
            bad.append("the Windows programs wait for more than the tracer's shaders")
        if before(jobs, "lumakit") != {"release", "windows-game"}:
            bad.append("the LumaKit check waits for more than the AVX2 game module")
        source = jobs["release"].text.find("run: python3 -X utf8 -I tools/preflight.py\n")
        if before(jobs, "release") or jobs["release"].when or not 0 <= source < jobs["release"].text.find("gh release create"):
            bad.append("the source check does not come first")
        for name, legs in (("macos-part", "processor: [arm64, x86_64]"), ("macos-part", "build: [game, host]"),
                           ("linux-part", "part: [host]"), ("linux-game", "part: [game, game-v2]"),
                           ("windows-hosts", "program: [Nebula, NebulaVk, NebulaD11]"),
                           ("windows-game", "level: [avx2]"), ("windows-game-v2", "level: [x86-64-v2]"),
                           ("android-part", "abi: [arm64-v8a, x86_64]"), ("android-game", "abi: [arm64-v8a, x86_64]")):
            if "        %s\n" % legs not in jobs[name].text or "      fail-fast: false\n" not in jobs[name].text:
                bad.append("%s does not build its parts at the same time" % name)
        if before(jobs, "macos-part") - {"release", "rt-spirv"} or before(jobs, "android-part") - {"release", "ffx-shaders"}:
            bad.append("a processor's part waits for another build")
        head = workflow.partition("\njobs:\n")[0]
        if ("  group: release-${{ inputs.dry_run && 'dry-run-' || '' }}${{ !inputs.dry_run && inputs.tag || github.ref_name }}\n"
                "  cancel-in-progress: ${{ github.event_name == 'workflow_dispatch' && inputs.dry_run }}\n") not in head:
            bad.append("a run waits behind one nobody needs, or a tag's run can be ended")
        for kind, outputs in (("a release", RELEASE), ("a pre-release", BETA), ("a dry run", DRY)):
            mods = outputs["release"]["mods"] == "ON"
            for failing in [()] + [(name,) for name in jobs]:
                done = play(jobs, outputs, failing)
                what = kind + (" whose job %s fails" % failing if failing else "")
                kit = done["lumakit"] == "success" or (not mods and done["lumakit"] == "skipped")
                if done["lumakit"] == "success" and not mods:
                    bad.append("%s: LumaKit is checked for no mod support" % what)
                for package, (checks, _) in PACKAGES.items():
                    ready = done[package] == "success" and kit and all(done[n] == "success" for n in ALSO.get(package, ()))
                    if (done[checks] != "skipped") != ready:
                        bad.append("%s: %s is %s with the package %s and the LumaKit check %s" % (
                            what, checks, done[checks], done[package], done["lumakit"]))
                    if done[package] == "skipped" and not set(failing) & before(jobs, package):
                        bad.append("%s: %s is not built" % (what, package))
                if done["release"] == "success" and done["denoiser-check"] == "skipped":
                    bad.append("%s: nobody asks for the denoiser's archives" % what)
                if done["release"] != "success" and set(done.values()) - {"failure", "skipped"}:
                    bad.append("%s: something goes on without the release job" % what)
                built = outputs["denoiser-plan"]["build"] == "true" and done["denoiser-plan"] == "success"
                if (done["denoiser-windows"] != "skipped") != built:
                    bad.append("%s: the denoiser's plug-in is %s" % (what, done["denoiser-windows"]))
                if failing and done["macos-intel"] != "skipped" and done["macos"] != "success":
                    bad.append("%s: the Intel Mac starts no app" % what)
    except (KeyError, ValueError) as wrong:
        bad.append("%s: %s" % (type(wrong).__name__, wrong))
    return bad


check(not graph_faults(WORKFLOW), "release.yml: %s" % graph_faults(WORKFLOW)[:6])
KIT = "(needs.lumakit.result == 'success' || (needs.lumakit.result == 'skipped' && needs.release.outputs.mods == 'OFF'))"
for what, taken, given in (
        ("a Linux package that waits for LumaKit", "needs: [release, ffx-shaders, rt-spirv-linux]", "needs: [release, lumakit, ffx-shaders, rt-spirv-linux]"),
        ("a Linux build without its x86-64-v2 part", "part: [game, game-v2]", "part: [game]"),
        ("a Linux package that does not wait for its game modules", "needs: [release, linux-part, linux-game]", "needs: [release, linux-part]"),
        ("an Android app that does not wait for its game modules", "needs: [release, android-part, android-game]", "needs: [release, android-part]"),
        ("a Setup that does not wait for the x86-64-v2 game module", "windows-game, windows-game-v2, windows-importer]",
         "windows-game, windows-importer]"),
        ("a LumaKit check that waits for both game modules", "    needs: [release, windows-game]\n",
         "    needs: [release, windows-game, windows-game-v2]\n"),
        ("Windows programs that do not wait for their tracer", "    needs: [release, rt-dxil, rt-spirv-linux]\n", "    needs: release\n"),
        ("a game module job that waits for a shader", "    needs: release\n    runs-on: ubuntu-24.04\n    timeout-minutes: 240\n",
         "    needs: [release, ffx-shaders]\n    runs-on: ubuntu-24.04\n    timeout-minutes: 240\n"),
        ("Windows programs without one of the three", "program: [Nebula, NebulaVk, NebulaD11]", "program: [Nebula, NebulaVk]"),
        ("a Mac app without its game modules' half", "build: [game, host]", "build: [host]"),
        ("an Android app that waits for the Windows programs", "    needs: [release, ffx-shaders]\n    runs-on: ubuntu-24.04\n",
         "    needs: [release, ffx-shaders, windows-hosts]\n    runs-on: ubuntu-24.04\n"),
        ("a release without the source check", "run: python3 -X utf8 -I tools/preflight.py\n", "run: true\n"),
        ("a release job that runs whatever happened", "    name: Release\n", "    name: Release\n    if: ${{ always() }}\n"),
        ("a Mac app built for one processor", "processor: [arm64, x86_64]", "processor: [arm64]"),
        ("a Mac app put together without its halves", "needs: [release, rt-spirv, macos-part]", "needs: [release, rt-spirv]\n    if: ${{ !cancelled() }}"),
        ("an importer that waits for the programs", "    name: Windows importer\n    needs: release\n", "    name: Windows importer\n    needs: [release, windows-hosts]\n"),
        ("a tag's run that another ends", "github.event_name == 'workflow_dispatch' && inputs.dry_run }}", "true }}"),
        ("a dry run held behind an old one", "  cancel-in-progress: ${{ github.event_name == 'workflow_dispatch' && inputs.dry_run }}", "  cancel-in-progress: false"),
        ("an upload with a LumaKit check that was left out by a failure", KIT, "(needs.lumakit.result == 'success' || needs.lumakit.result == 'skipped')"),
        ("an upload with a failed LumaKit check", " && " + KIT, ""),
        ("a pre-release nothing of goes up", KIT, "needs.lumakit.result == 'success'"),
        ("an upload of a package that failed", "needs.linux.result == 'success' && ", ""),
        ("one package that holds back the others", "needs: [release, lumakit, linux]\n    if: ${{ !cancelled() && ",
         "needs: [release, lumakit, linux, macos]\n    if: ${{ !cancelled() && needs.macos.result == 'success' && "),
        ("a check job that waits for every job's success", "needs: [release, lumakit, macos, macos-intel]\n    if: ${{ !cancelled() && ",
         "needs: [release, lumakit, macos, macos-intel, denoiser-check]\n    if: ${{ success() && "),
        ("a Mac app that goes up with its Intel start check failed", "needs.macos-intel.result == 'success' && ", ""),
        ("a Mac app whose release does not wait for the Intel Mac", "needs: [release, lumakit, macos, macos-intel]", "needs: [release, lumakit, macos]"),
        ("a release whose denoiser archives nobody asks for", "    if: ${{ !cancelled() && needs.release.result == 'success' }}\n", ""),
        ("a denoiser built against the plan", "    if: ${{ needs.denoiser-plan.outputs.build == 'true' }}\n", ""),
        ("jobs that go on without the guard", "    needs: [release, rt-spirv]\n", "    needs: [rt-spirv]\n    if: ${{ always() }}\n")):
    planted = WORKFLOW.replace(taken, given)
    check(planted != WORKFLOW and graph_faults(planted), "planted: %s is refused" % what)

# ---- every check, gate and pin of the workflow, where it is: (job, or "actions/<name>"; its text)
KEPT = (
    ("release", "run: python3 -X utf8 -I tools/preflight.py"),
    ("release", 'tools/release_guard.py --repo "$GITHUB_REPOSITORY" --commit "$(git rev-parse HEAD)" $only'),
    ("release", '[ "$PUBLISH" = true ] && only='),
    ("release", "is not the version in CMakeLists.txt"),
    ("release", "is missing: write the release notes before tagging"),
    ("release", '$notes = ".github/release-notes/$env:VERSION.md"'),
    ("release", "./tools/release_check.ps1 -ReleaseNotes $notes"),
    ("release", "is published already: a release is built once"),
    ("release", "--verify-tag --draft"),
    ("windows-hosts", "NEBULA_REQUIRE_FSR3: 'ON'"),
    ("windows-hosts", "name: ${{ format('{0}-{1}', matrix.cache, matrix.program) }}"),
    ("windows-hosts", "Nebula    = @('-DNEBULA_VULKAN=OFF', '-DNEBULA_D3D11=OFF', \"-DGALAXY_RT_SHADER_DIR_DXIL=$headers\""),
    ("windows-hosts", "NebulaVk  = @('-DNEBULA_VULKAN=ON', '-DNEBULA_D3D11=OFF', \"-DGALAXY_RT_SHADER_DIR_SPIRV=$headers\""),
    ("windows-hosts", "NebulaD11 = @('-DNEBULA_VULKAN=OFF', '-DNEBULA_D3D11=ON', '-DNEBULA_FSR3=OFF', '-DNEBULA_REQUIRE_FSR3=OFF')"),
    ("windows-hosts", "\"-DNEBULA_FFX_PREBUILT=$env:NEBULA_FFX_PREBUILT\""),
    ("windows-hosts", "uses: ./.github/actions/ffx-prebuilt"),
    ("windows-hosts", "name: rt-dxil\n"),
    ("windows-hosts", "name: rt-spirv-linux\n"),
    ("windows-hosts", "-eq 'avx2 NebulaVk'"),
    ("windows-hosts", "$targets += 'nebula_glslang'"),
    ("windows-hosts", "sccache --start-server"),
    ("windows-hosts", "sccache --show-stats; sccache --stop-server"),
    ("rt-dxil", "uses: ./.github/actions/rt-spirv\n        with:\n          target: dxil"),
    ("windows-hosts", "bash tools/diag_endpoint_local.sh"),
    ("windows-hosts", '"-DGALAXY_DXC=$env:GALAXY_DXC" "-DGALAXY_FXC=$env:GALAXY_FXC"'),
    ("windows-hosts", "python -X utf8 -I tools/windows_shader_compilers.py use $build\n            if ($LASTEXITCODE -ne 0) { exit $LASTEXITCODE }"),
    ("windows-hosts", "uses: ./.github/actions/shader-compilers"),
    ("windows-hosts", "level: x86-64-v2"),
    ("windows-hosts", "cmake --build $build --target $targets"),
    ("windows-hosts", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("windows-hosts", "uses: ./.github/actions/nasm"),
    ("windows-game", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("linux-part", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("macos-part", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("android-part", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("actions/nasm", '"$NASM_SHA256" "$RUNNER_TEMP/nasm.zip"'),
    ("windows-game", "-Pgo -Llvm $llvm"),
    ("windows-game", "python -X utf8 -I tools/gate/pgo.py check $log"),
    ("windows-game", "else { exit $LASTEXITCODE }"),
    ("windows-game", "level: [avx2]"),
    ("windows-game", "steps: &windows-game-steps"),
    ("windows-game", "uses: ./.github/actions/luma-cache"),
    ("windows-game", "size: 1600M"),
    ("windows-game-v2", "level: [x86-64-v2]"),
    ("windows-game-v2", "steps: *windows-game-steps"),
    ("windows-game-v2", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("linux-part", "steps: &linux-part-steps"),
    ("linux-part", "uses: ./.github/actions/luma-cache"),
    ("linux-part", 'build_linux.sh -o "${{ matrix.part }}" -l "$RUNNER_TEMP/llvm" -w "$RUNNER_TEMP/work"\n'),
    ("linux-game", "steps: *linux-part-steps"),
    ("linux-game", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("macos-part", "uses: ./.github/actions/luma-cache"),
    ("android-part", "steps: &android-part-steps"),
    ("android-part", "uses: ./.github/actions/luma-cache"),
    ("android-part", "-Only host "),
    ("android-part", "-Only game "),
    ("android-part", "HALF: host"),
    ("android-game", "HALF: game"),
    ("android-game", "steps: *android-part-steps"),
    ("android-game", "NEBULA_REQUIRE_NASM: 'ON'"),
    ("windows-game", "uses: ./.github/actions/llvm"),
    ("lumakit", "--verify installer/lumakit/lumakit.luma"),
    ("lumakit", "tools/lumacore/lumalink.commit"),
    ("lumakit", "cargo build --release --locked -p lumalink"),
    ("windows-importer", "-ImporterOnly (Join-Path $env:RUNNER_TEMP 'importer')"),
    ("windows-setup", "-Importer (Join-Path $temp 'importer')"),
    ("windows-setup", "uses: ./.github/actions/start-check-windows"),
    ("windows-setup", "programs: Nebula NebulaVk NebulaD11 Nebula-x86-64-v2 NebulaVk-x86-64-v2 NebulaD11-x86-64-v2"),
    ("windows-setup", ".\\installer\\tests\\run-setup-ci.ps1"),
    ("windows-setup", "tools/check_fsr3_package.py \"$RUNNER_TEMP/bin/Nebula.exe\" \"$RUNNER_TEMP/bin/NebulaVk.exe\" "
                      "\"$RUNNER_TEMP/bin/Nebula-x86-64-v2.exe\" \"$RUNNER_TEMP/bin/NebulaVk-x86-64-v2.exe\""),
    ("windows-setup", "tools/check_mod_support_package.py"),
    ("windows-setup", "tools/release_manifest.py"),
    ("windows-setup", "-SigningKey ''"),
    ("linux-part", "NEBULA_REQUIRE_FSR3: 'ON'"),
    ("linux-part", "NEBULA_REQUIRE_RT: 'ON'"),
    ("linux-part", "bash tools/diag_endpoint_local.sh"),
    ("linux-part", '-s "$RUNNER_TEMP/ffx-vk-shaders" -r "$RUNNER_TEMP/rt-header"'),
    ("linux", 'platform/linux/build_linux.sh -o pack'),
    ("linux", '"$APPIMAGETOOL_SHA256" "$RUNNER_TEMP/appimagetool"'),
    ("linux", '"$APPIMAGE_RUNTIME_SHA256" "$RUNNER_TEMP/appimage-runtime"'),
    ("linux", 'tools/check_fsr3_package.py "$RUNNER_TEMP"/dist/*.tar.gz'),
    ("linux", "the package's top folder holds"),
    ("linux", "- name: Start check (the package as unpacked"),
    ("linux", "- name: Start check with FSR 3 chosen"),
    ("linux", "'the swap chain is 1920 x 1080, the window 1920 x 1080 pixels: the same'"),
    ("linux", "tools/check_fsr3_start_log.py"),
    ("linux", "the AppImage's program is not the archive's"),
    ("linux", "APPIMAGE_EXTRACT_AND_RUN=1"),
    ("linux", "tools/check_mod_support_package.py"),
    ("linux", "tools/release_manifest.py"),
    ("macos-part", "bash tools/diag_endpoint_local.sh"),
    ("macos-part", 'echo "$LLVM_SHA256_SOURCE  $RUNNER_TEMP/llvm-project.tar.xz" | shasum -a 256 -c -'),
    ("macos-part", "uses: ./.github/actions/llvm"),
    ("macos-part", '-R "$RUNNER_TEMP/rt-spirv" -S'),
    ("macos", '-P "$RUNNER_TEMP/parts"'),
    ("macos", "tools/check_macos_app.py"),
    ("macos", "- name: Start check (the app as unpacked, Metal)"),
    ("macos", "from utility\\.metallib, 0 compiled from their text, 0 failed"),
    ("macos", "grep -q 'renderer shader compiled from its text' \"$d/start.log\""),
    ("macos", "grep -E '^start check: display clock: ' \"$d/start.log\""),
    ("macos", "sh platform/apple/check_module.sh"),
    ("macos", "- name: Start check (the Intel half, through Rosetta; told, not judged)"),
    ("macos", "tools/check_mod_support_package.py"),
    ("macos", "tools/release_manifest.py"),
    ("macos-intel", "--start-check 300"),
    ("macos-intel", "sh platform/apple/check_module.sh"),
    ("android-part", "NEBULA_REQUIRE_FSR3: 'ON'"),
    ("android-part", "bash tools/diag_endpoint_local.sh"),
    ("android", "-Unsigned -ReleaseKey ''"),
    ("android", 'tools/check_fsr3_package.py "$RUNNER_TEMP"/dist/*.apk'),
    ("android", "tools/check_mod_support_package.py"),
    ("android-part", "uses: ./.github/actions/shader-tools"),
    ("actions/shader-tools", '"$PWD/platform/linux/llvm-toolchain.cmake" '.replace('"$PWD', "$PWD")),
    ("actions/shader-tools", "--target galaxy_native_spirv galaxy_utility_spirv"),
    ("actions/ffx-sdk", "25c46398a656150397597f78d44bf7cb445e9e177dd116b309bbfdf50d50cc9f"),
    ("denoiser-windows", "tools/nrd_plugin/pack.py selftest"),
    ("denoiser-windows", "ctest --test-dir"),
    ("denoiser", "ctest --test-dir"),
    ("denoiser-check", 'tools/nrd_plugin/pack.py check "$RUNNER_TEMP/asked"'),
    ("denoiser-check", "if: needs.denoiser-plan.result != 'success' || (needs.denoiser-plan.outputs.build == 'true' && "
                       "(needs.denoiser-windows.result != 'success' || needs.denoiser.result != 'success'))"),
    ("actions/release-check", ".\\tools\\release_check.ps1 -Path"),
    ("actions/release-check", "-SkipDefender -NoPrivateTerms -SkipSource\n        exit $LASTEXITCODE"),
    ("actions/compiler-cache-save", 'tools/ci_cache.py closing "$RUNNER_TEMP" "${{ job.status }}"'),
    ("actions/release-check", 'bash tools/release_upload.sh "$TAG" "${files[@]}"'),
    ("actions/llvm", 'tools/llvm_toolchain.py get "$RUNNER_TEMP/llvm"'),
    ("actions/llvm", '" = "$LLVM_VERSION"'),
    ("actions/shader-compilers", 'tools/windows_shader_compilers.py get "$dir"'),
    ("actions/dxc", '"$DXC_SHA256" "$RUNNER_TEMP/dxc.zip"'),
    ("actions/cargo-cache", 'tools/ci_cache.py crates ~/.cargo "$LOCK"'),
)


def missing(workflow, actions):
    jobs, bad = jobs_of(workflow), []
    for where, text in KEPT:
        inside = actions.get(where[8:], "") if where.startswith("actions/") else jobs[where].text if where in jobs else ""
        # A line that is a comment does nothing.
        inside = "\n".join(line for line in inside.split("\n") if not line.lstrip().startswith("#"))
        if text not in inside:
            bad.append("%s lacks: %s" % (where, text[:90]))
    return bad


check(not missing(WORKFLOW, ACTIONS), "taken out of the release: %s" % missing(WORKFLOW, ACTIONS))
for where, text in KEPT:
    name = where[8:] if where.startswith("actions/") else ""
    workflow, actions = WORKFLOW, dict(ACTIONS)
    if name:
        actions[name] = actions[name].replace(text, "true")
    else:
        part = jobs_of(WORKFLOW)[where].text
        workflow = WORKFLOW.replace(part, part.replace(text, "true"))
    check(missing(workflow, actions), "planted: %s without '%s' is refused" % (where, text[:60]))


# ---- caches and permissions
def cache_faults(workflow, actions):
    """What writes a cache in a tag's run, or takes one that nothing of the tree checks."""
    bad = []
    steps = [("release.yml %s" % job.name, s) for job in jobs_of(workflow).values() for s in re.split(r"(?m)^      - ", job.text)]
    steps += [("actions/%s" % name, s) for name, text in actions.items() for s in re.split(r"(?m)^    - ", text)]
    for where, step in steps:
        writes = re.search(r"uses: actions/cache(?:/save)?@", step)
        if writes and "github.ref == 'refs/heads/main'" not in (re.search(r"(?m)^\s*(?:- )?if: (.*)$", step) or [""])[0]:
            bad.append("%s writes a cache in any run" % where)
        if "uses: ./.github/actions/compiler-cache-save" in step and "if: always() && steps.cache.outputs.key != ''" not in step:
            bad.append("%s keeps a cache it did not take" % where)
    if re.search(r"Swatinem|cache: true", workflow):
        bad.append("release.yml takes a cache that checks nothing")
    head = workflow.partition("\njobs:\n")[0]
    if not re.search(r"\npermissions:\n  contents: write\n  # [^\n]*\n  actions: read\n\n", head) or re.search(r"(?m)^    permissions:", workflow):
        bad.append("the permissions are others than contents: write and actions: read")
    if "secrets." in workflow + "".join(actions.values()):
        bad.append("a secret is used")
    return bad


check(not cache_faults(WORKFLOW, ACTIONS), "release.yml and the actions: %s" % cache_faults(WORKFLOW, ACTIONS))
for what, name in (("the compiler cache", "compiler-cache-save"), ("LLVM", "llvm"), ("the downloads", "downloads"), ("the crates", "cargo-cache")):
    planted = {**ACTIONS, name: ACTIONS[name].replace("github.ref == 'refs/heads/main'", "github.ref != ''")}
    check(planted != ACTIONS and cache_faults(WORKFLOW, planted), "planted: %s written by a tag's run is refused" % what)
for what, planted in (("more permissions", WORKFLOW.replace("  actions: read\n", "  actions: write\n", 1)),
                      ("a job with its own permissions", WORKFLOW.replace("    timeout-minutes: 60\n", "    timeout-minutes: 60\n    permissions:\n      packages: write\n", 1)),
                      ("a secret", WORKFLOW.replace("${{ github.token }}", "${{ secrets.KEY }}", 1))):
    check(planted != WORKFLOW and cache_faults(planted, ACTIONS), "planted: %s is refused" % what)

if failures:
    print("release_graph_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_graph_test.py: pass (%d checks of the release in their places, %d jobs played through)" % (len(KEPT), len(jobs_of(WORKFLOW))))
