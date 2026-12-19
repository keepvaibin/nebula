#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# The Apple track's lab check on an Apple silicon Mac, about 23 minutes once the tools are built: everything GitHub's
# Mac runners cannot show (a real display, the GPU's own times, pacing, the water at Beach Bowl). No sudo.
#
#   sh docs/plan/apple/LAB-VERIFY.sh [-t <tools>] [-w <work>] [-o <output>] [-p <game.pak>] [-s <saves>] [-B]
#
#   -t  the build tools (default ~/nebula-tools): toolchain/llvm, toolchain/libcxx, libcxx-ios and deps, as the Apple
#       workflow makes them (.github/workflows/apple.yml). Missing ones are made here: LLVM is downloaded and libc++
#       built once (about 25 minutes, the only slow part). ninja comes from Homebrew; rustup and cmake must be there.
#   -w  the build folder (default ~/nebula-work).
#   -o  where the pictures, logs and summary.txt go (default ./lab-verify-<date>).
#   -p  a game.pak cooked from the disc: the runs that need the game (benchmark, Beach Bowl, MetalFX, HDR, pacing). Without
#       it they are SKIP.
#   -s  a saves folder for those runs (default: an empty one in the output).
#   -B  no build: the apps already in <work> are checked.
#
# Each check prints PASS, FAIL, SKIP or LOOK (a picture or number for a person to judge); summary.txt has them all.
# Exit 1 when any is FAIL. The pictures are the renderer's own (the test extension's harness): no Screen Recording.
set -u
root=$(cd "$(dirname "$0")/../../.." && pwd)
tools=$HOME/nebula-tools
work=$HOME/nebula-work
out=$PWD/lab-verify-$(date +%Y%m%d-%H%M%S)
pak=
saves=
build=1
while getopts "t:w:o:p:s:B" option; do
    case "$option" in
    t) tools=$OPTARG ;;
    w) work=$OPTARG ;;
    o) out=$OPTARG ;;
    p) pak=$OPTARG ;;
    s) saves=$OPTARG ;;
    B) build= ;;
    *) sed -n '6,22p' "$0" >&2; exit 2 ;;
    esac
done
mkdir -p "$out"
out=$(cd "$out" && pwd)
summary=$out/summary.txt
: > "$summary"
failed=0
say() {  # say <PASS|FAIL|SKIP|LOOK> <check> <detail>
    printf '%-5s %-28s %s\n' "$1" "$2" "$3" | tee -a "$summary"
    [ "$1" = FAIL ] && failed=1
    return 0
}
verdict() {  # verdict <check> <status 0 = PASS> <detail>
    if [ "$2" = 0 ]; then say PASS "$1" "$3"; else say FAIL "$1" "$3"; fi
}
app=$work/Nebula.app
nebula=$app/Contents/MacOS/Nebula
llvm_version=$(sed -n "s/^  LLVM_VERSION: '\(.*\)'$/\1/p" "$root/.github/workflows/apple.yml")
echo "Nebula lab check: $(git -C "$root" rev-parse --short HEAD 2> /dev/null) on $(sw_vers -productVersion) $(uname -m), output $out"

# ---- the tools (as the Apple workflow makes them) ----
if [ -n "$build" ]; then
    command -v ninja > /dev/null || brew install ninja
    if [ ! -x "$tools/toolchain/llvm/bin/clang" ]; then
        mkdir -p "$tools/toolchain/llvm"
        curl -fsSL --retry 3 -o "$out/llvm.tar.xz" \
            "https://github.com/llvm/llvm-project/releases/download/llvmorg-$llvm_version/LLVM-$llvm_version-macOS-ARM64.tar.xz"
        tar -xJf "$out/llvm.tar.xz" -C "$tools/toolchain/llvm" --strip-components=1 && rm "$out/llvm.tar.xz"
    fi
    LLVM_ROOT=$tools/toolchain/llvm
    export LLVM_ROOT
    rustup target add aarch64-apple-darwin x86_64-apple-darwin aarch64-apple-ios aarch64-apple-ios-sim > /dev/null 2>&1
    if [ ! -d "$tools/toolchain/libcxx/macos-arm64" ] || [ ! -d "$tools/libcxx-ios" ]; then
        src=$out/llvm-src
        mkdir -p "$src"
        curl -fsSL --retry 3 -o "$out/llvm-project.tar.xz" \
            "https://github.com/llvm/llvm-project/releases/download/llvmorg-$llvm_version/llvm-project-$llvm_version.src.tar.xz"
        tar -xJf "$out/llvm-project.tar.xz" -C "$src" --strip-components 1 && rm "$out/llvm-project.tar.xz"
        for arch in arm64 x86_64; do
            sh "$root/platform/apple/build_libcxx.sh" "$src" "$tools/toolchain/llvm" "$tools/toolchain/libcxx" macos "$arch"
        done
        for platform in ios ios-simulator; do
            sh "$root/platform/apple/build_libcxx.sh" "$src" "$tools/toolchain/llvm" "$tools/libcxx-ios" "$platform" arm64
        done
        rm -rf "$src"
    fi
    sh "$root/tools/fetch_build_deps.sh" "$tools/deps" apple
    cp -Rn "$tools/libcxx-ios/." "$tools/toolchain/libcxx/" 2> /dev/null

    # ---- builds ----
    mkdir -p "$out/shipped"
    cp "$root/installer/lumakit/lumakit.luma" "$out/shipped/"
    sh "$root/platform/apple/build_macos.sh" -t "$tools" -w "$work" -a "x86_64 arm64" -m "$out/shipped" > "$out/build-macos.log" 2>&1
    verdict build-macos $? "$out/build-macos.log"
    sh "$root/platform/ios/build_ios.sh" -t "$tools" -w "$work/ios-sim" -H "$work/macos-arm64/host/host-tools" \
        -p iphonesimulator > "$out/build-ios-sim.log" 2>&1
    verdict build-ios-simulator $? "$out/build-ios-sim.log"
fi
if [ ! -x "$nebula" ]; then
    say FAIL app "no $nebula"
    echo "Lab check: FAIL"; exit 1
fi
archs=$(lipo -archs "$nebula")
case "$archs" in *x86_64*arm64*|*arm64*x86_64*) verdict universal 0 "$archs" ;; *) verdict universal 1 "$archs" ;; esac

# ---- unit tests ----
cmake -S "$root/tests/unit" -B "$work/unit" -G Ninja -DCMAKE_BUILD_TYPE=Release > "$out/unit.log" 2>&1 &&
    cmake --build "$work/unit" -- -k 0 >> "$out/unit.log" 2>&1 &&
    ctest --test-dir "$work/unit" --output-on-failure --timeout 600 >> "$out/unit.log" 2>&1
verdict unit-tests $? "$(grep -m1 'tests passed' "$out/unit.log")"
cmake --build "$work/macos-arm64/game" --target native_tests > "$out/game-tests.log" 2>&1 &&
    ctest --test-dir "$work/macos-arm64/game" --output-on-failure --timeout 600 >> "$out/game-tests.log" 2>&1
verdict game-unit-tests $? "$(grep -m1 'tests passed' "$out/game-tests.log")"

# ---- one run of the app: run <name> <seconds at most> <config.ini lines> [-- arguments] ----
# Its own data and settings folders; the config written first. The output is <out>/<name>.log.
run() {
    name=$1 most=$2 config=$3
    shift 3
    [ "${1:-}" = -- ] && shift
    d=$out/runs/$name
    rm -rf "$d"
    mkdir -p "$d/data" "$d/settings"
    printf '%b' "$config" > "$d/settings/config.ini"
    # Started through LaunchServices (open), so the game is the active app as a player's is. Started from a shell its window
    # shows with the Terminal still active, and macOS paces it worse: on an M1 Max at 60 Hz with VSync on, 0.82 of the
    # pictures were within 1 ms of their animation time against 1.00 as the active app, and an app beneath the Terminal
    # presents nothing (the renderer's unseen window). open passes no environment: the run's variables go with --env.
    log=$out/$name.log
    : > "$log"
    set -- --args --data "$d/data" --settings "$d/settings" --crash-dumps "$d" "$@"
    for variable in HOME MTL_DEBUG_LAYER MTL_DEBUG_LAYER_ERROR_MODE NEBULA_METAL_AS_INTEL NEBULA_WORK NEBULA_SETTINGS \
                    NEBULA_APPDATA NEBULA_SAVES LUMA_HARNESS_PLAN; do
        eval "given=\${$variable+set} value=\${$variable-}"
        [ -n "$given" ] && set -- --env "$variable=$value" "$@"
    done
    open -n -W -o "$log" --stderr "$log" -a "$app" "$@" &
    opener=$!
    # The game's own process (its settings folder is the run's): the time limit is its.
    pid=
    waited=0
    while [ -z "$pid" ] && [ "$waited" -lt 20 ]; do
        sleep 1
        waited=$((waited + 1))
        pid=$(pgrep -n -f "$d/settings")
    done
    while [ -n "$pid" ] && kill -0 "$pid" 2> /dev/null && [ "$waited" -lt "$most" ]; do
        sleep 1
        waited=$((waited + 1))
    done
    if [ -n "$pid" ] && kill -0 "$pid" 2> /dev/null; then
        kill "$pid" 2> /dev/null
        sleep 2
        kill -9 "$pid" 2> /dev/null
        echo "[lab] stopped after $most s" >> "$log"
    fi
    wait "$opener" 2> /dev/null
    return 0
}
gpu_errors() {  # the validation layer's and Metal's own faults in a log
    grep -E -i 'validation (error|failed)|failed assertion|device lost' "$1"
}

# ---- starts with Metal's validation layer: the Apple GPU, the Intel paths, the Intel program ----
# Each run that sets variables has its own subshell: sh (bash 3.2 on macOS) keeps an assignment before a function's
# name set after the function returns, so NEBULA_METAL_AS_INTEL and the validation layer reached every later run.
(MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=nslog run start 120 '' -- --start-check 300)
grep -E -q '^\[metal\] renderer shaders: [1-9][0-9]* from utility\.metallib, 0 compiled from their text, 0 failed' "$out/start.log" &&
    ! gpu_errors "$out/start.log" > /dev/null
verdict start-validation $? "$(grep -m1 '^\[metal\] renderer shaders' "$out/start.log")"
(NEBULA_METAL_AS_INTEL=1 MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=nslog run start-intel 120 '' -- --start-check 300)
grep -q '^\[metal\] .*as an Intel Mac' "$out/start-intel.log" && grep -q '^start check: [0-9]* frames drawn' "$out/start-intel.log" &&
    ! gpu_errors "$out/start-intel.log" > /dev/null
verdict intel-caps-switch $? "$(grep -m1 'as an Intel Mac' "$out/start-intel.log")"
if arch -x86_64 /usr/bin/true 2> /dev/null; then
    d=$out/runs/start-x86
    mkdir -p "$d/data" "$d/settings"
    arch -x86_64 "$nebula" --start-check 300 --data "$d/data" --settings "$d/settings" --crash-dumps "$d" > "$out/start-x86.log" 2>&1
    grep -q '^start check: [0-9]* frames drawn' "$out/start-x86.log"
    verdict intel-program-rosetta $? "$(grep -m1 '^start check: [0-9]* frames drawn' "$out/start-x86.log")"
else
    say SKIP intel-program-rosetta "Rosetta is not installed (softwareupdate --install-rosetta needs an administrator)"
fi

# ---- with the game ----
if [ -z "$pak" ] || [ ! -f "$pak" ]; then
    for check in benchmark-gpu-times memory-stages beach-bowl-pictures beach-bowl-water msaa-4x metalfx-temporal hdr-edr \
                 pacing-vsync-on pacing-vsync-off lod-bias; do
        say SKIP "$check" "no game.pak (-p)"
    done
else
    if [ -z "$saves" ]; then
        saves=$out/saves
        mkdir -p "$saves"
    fi

    # The benchmark: its stages to the end, the GPU's own times. Its pictures are the renderer's own, kept by the test
    # extension's harness (tools/test_driver/apple) every 5 s of the game's clock from the title: no Screen Recording, which
    # a managed Mac may not grant. Those taken in Beach Bowl (HeavenlyBeachGalaxy, from its [benchmark] line to the next
    # stage's) are kept as beach-bowl-<frame>.png. The harness's end step lies past the benchmark's own end, which quits.
    extension=$work/test-extension/libnebula_test_extension.so
    if [ -n "$build" ] || [ ! -f "$extension" ]; then
        { cmake -S "$root/tools/test_driver/apple" -B "$work/test-extension" -G Ninja -DCMAKE_BUILD_TYPE=Release &&
            cmake --build "$work/test-extension"; } > "$out/build-test-extension.log" 2>&1
    fi
    harness=$out/benchmark-harness
    rm -rf "$harness"
    mkdir -p "$harness/pictures" "$out/runs/benchmark-home" "$out/runs/benchmark-saves"
    {
        printf 'harness 1\nout %s\nbare 1\nclock title\ntime real\n' "$harness"
        frame=300
        while [ "$frame" -le 9000 ]; do
            printf 'step %d picture p%d\n' "$frame" "$frame"
            frame=$((frame + 300))
        done
        printf 'step 1000000 end\n'
    } > "$out/benchmark-plan.txt"
    # The extension's data guard: every folder of the run, the saves and the home folder inside NEBULA_WORK.
    (
        NEBULA_WORK=$out NEBULA_SETTINGS=$out/runs/benchmark/settings NEBULA_APPDATA=$out/runs/benchmark/data
        NEBULA_SAVES=$out/runs/benchmark-saves HOME=$out/runs/benchmark-home LUMA_HARNESS_PLAN=$out/benchmark-plan.txt
        export NEBULA_WORK NEBULA_SETTINGS NEBULA_APPDATA NEBULA_SAVES HOME LUMA_HARNESS_PLAN
        run benchmark 900 'display_mode=borderless\n' -- --pak "$pak" --saves "$out/runs/benchmark-saves" --benchmark 1 \
            --benchmark-out "$out/benchmark.json" --extension "$extension"
    )
    times=$(sed -n 's/.*GPU times for \([0-9]*\).*/\1/p' "$out/benchmark.log" | head -1)
    [ -n "$times" ] && [ "$times" -gt 0 ]
    verdict benchmark-gpu-times $? "$(grep -m1 'GPU times for' "$out/benchmark.log")"
    ! gpu_errors "$out/benchmark.log" > /dev/null
    verdict benchmark-no-gpu-errors $? ""
    # P-302: one stage loaded twelve times with the same settings (a benchmark.tsv beside a link to the pak). The process's
    # own memory at the end of each load (benchmark.json process_mb: Apple's physical footprint, own_memory.h), judged as the
    # soak judges a run: the lowest of the last three less the lowest of the first three, at most 32 MB, the very first load
    # not counted (what the game keeps from a stage is not there yet). The benchmark's own probe is no measure of this: each
    # of its loads has other settings (MSAA, SMAA, the enhanced picture), whose own memory rose or fell by 70 MB and more
    # between runs of one build. Not the resident size (process_peak_mb), which grows by the mapped pak's pages.
    mkdir -p "$out/runs/memory-pak" "$out/runs/memory-saves"
    { ln "$pak" "$out/runs/memory-pak/game.pak" || ln -s "$pak" "$out/runs/memory-pak/game.pak"; } 2> /dev/null
    {
        load=0
        while [ "$load" -lt 12 ]; do
            printf 'BattleShipGalaxy\t1\tstage\t8\n'
            load=$((load + 1))
        done
        printf 'BattleShipGalaxy\t1\tprobe\t1\n'
    } > "$out/runs/memory-pak/benchmark.tsv"
    run memory 900 'display_mode=borderless\n' -- --pak "$out/runs/memory-pak/game.pak" --saves "$out/runs/memory-saves" \
        --benchmark 1 --benchmark-out "$out/memory.json"
    rm -f "$out/runs/memory-pak/game.pak"
    memory=$(/usr/bin/python3 -I -c '
import json, sys
own = [s.get("process_mb") for r in json.load(open(sys.argv[1])).get("runs") or [] for s in r.get("scenes") or []]
if len(own) != 12 or not all(isinstance(m, int) and m > 0 for m in own):
    print("none %d loads, own memory %s: twelve wanted" % (len(own), own))
else:
    rose = min(own[-3:]) - min(own[1:4])
    print("%d rose %d MB over loads 2 to 12 of one stage, the settings the same (own memory %s MB)" % (rose, rose, " ".join(map(str, own))))
' "$out/memory.json" 2> /dev/null)
    case "$memory" in
        none*|'') say FAIL memory-stages "${memory:-memory.json not read}" ;;
        *) [ "${memory%% *}" -le 32 ]; verdict memory-stages $? "${memory#* }" ;;
    esac
    awk '/^\[benchmark\] [0-9]+\/[0-9]+ / { beach = /HeavenlyBeachGalaxy/ }
         beach && /^\[snapshot\] / { print $2 }' "$out/benchmark.log" | while read -r picture; do
        name=$(basename "$picture" .ppm)
        sips -s format png "$picture" --out "$out/beach-bowl-${name#p}.png" > /dev/null 2>&1
    done
    shots=$(ls "$out"/beach-bowl-*.png 2> /dev/null | wc -l | tr -d ' ')
    if [ "$shots" -gt 0 ]; then
        say LOOK beach-bowl-pictures "$shots pictures: $out/beach-bowl-*.png (the shallow water at the spawn: blue to turquoise)"
        # The bottom third's colour, a hint only: the water over the sand reads bluer than it is red.
        for shot in "$out"/beach-bowl-*.png; do
            sips -s format bmp "$shot" --out "$shot.bmp" > /dev/null 2>&1
            python3 -X utf8 -I - "$shot.bmp" << 'EOF' >> "$out/beach-bowl-colour.txt"
import struct, sys
data = open(sys.argv[1], "rb").read()
offset, width, height, bits = struct.unpack_from("<I", data, 10)[0], *struct.unpack_from("<iiHH", data, 18)[:2], struct.unpack_from("<H", data, 28)[0]
step = bits // 8
row = (width * step + 3) & ~3
r = g = b = n = 0
rows = abs(height)
# Rows run bottom-up where the height is positive: the picture's bottom third is then the first rows.
picked = range(0, rows // 3, 4) if height > 0 else range(rows - rows // 3, rows, 4)
for y in picked:
    base = offset + y * row
    for x in range(0, width, 8):
        p = base + x * step
        b += data[p]; g += data[p + 1]; r += data[p + 2]; n += 1
print("%s red %.0f green %.0f blue %.0f" % (sys.argv[1].rsplit("/", 1)[1][:-4], r / n, g / n, b / n))
EOF
            rm -f "$shot.bmp"
        done
        bluest=$(awk '$3 + $5 + $7 > 0 { if (line == "" || $7 - $3 > best) { best = $7 - $3; line = $0 } } END { print line }' "$out/beach-bowl-colour.txt")
        say LOOK beach-bowl-water "bottom third, the bluest: $bluest"
    else
        say FAIL beach-bowl-pictures "no picture kept in Beach Bowl: $out/benchmark.log, $harness"
    fi

    # MSAA 4x with the validation layer: the scene's samples resolved where the scene ends.
    (MTL_DEBUG_LAYER=1 MTL_DEBUG_LAYER_ERROR_MODE=nslog run msaa4 60 'msaa_samples=4\nupscaler=bilinear\n' -- --pak "$pak" --saves "$saves" --seconds 40)
    ! gpu_errors "$out/msaa4.log" > /dev/null && grep -q '^\[pace\]' "$out/msaa4.log"
    verdict msaa-4x $? "$(grep -m1 '^\[msaa-store\]' "$out/msaa4.log")"

    # MetalFX temporal at 720 lines: the reactive mask read (macOS 14.4 and later).
    run metalfx 60 'upscaler=metalfx\ninternal_height=720\nmsaa_samples=1\n' -- --pak "$pak" --saves "$saves" --seconds 40
    grep -q '^\[Renderer\] MetalFX.* reactive=1' "$out/metalfx.log" && ! gpu_errors "$out/metalfx.log" > /dev/null
    verdict metalfx-temporal $? "$(grep -m1 '^\[Renderer\] MetalFX' "$out/metalfx.log")"

    # HDR: a PQ layer with extended range where the display has it (an XDR or HDR display); else the setting is offered not.
    run hdr 60 'hdr=1\nten_bit_output=1\n' -- --pak "$pak" --saves "$saves" --seconds 30
    if grep -q '^\[metal\] layer .* PQ edr=1' "$out/hdr.log"; then
        verdict hdr-edr 0 "$(grep -m1 '^\[metal\] layer .* PQ' "$out/hdr.log")"
    else
        say LOOK hdr-edr "no PQ layer: an SDR display? $(grep -m1 '^\[metal\] layer' "$out/hdr.log")"
    fi

    # The samplers' level-of-detail bias: Metal's own (macOS 26) or the program's.
    say LOOK lod-bias "$(grep -m1 '^\[samplers\] lod bias' "$out/benchmark.log" "$out/msaa4.log" 2> /dev/null | head -1)"

    # Pacing, full screen, 40 s each: VSync on at the display's rate, and VSync off unlimited. The [pace] windows after the
    # first (the start's) are read.
    for kind in on off; do
        if [ "$kind" = on ]; then config='display_mode=borderless\nvsync_interval=1\nmax_fps=0\n'
        else config='display_mode=borderless\nvsync_interval=0\nmax_fps=unlimited\n'; fi
        run "pace-$kind" 60 "$config" -- --pak "$pak" --saves "$saves" --seconds 45 --diagnostics present-stats
        share=$(sed -n 's/^\[pace\].* animation_within_1ms=\([0-9.]*\).*/\1/p' "$out/pace-$kind.log" | sed 1d |
                awk '{ s += $1; n++ } END { if (n) printf "%.3f", s / n }')
        gpu=$(grep -o 'gpu-samples=[0-9]*' "$out/pace-$kind.log" | tail -1)
        if [ -z "$share" ]; then
            say FAIL "pacing-vsync-$kind" "no [pace] line"
        elif awk "BEGIN { exit !($share >= 0.95) }"; then
            say PASS "pacing-vsync-$kind" "within 1 ms $share, $gpu"
        else
            say FAIL "pacing-vsync-$kind" "within 1 ms $share (0.95 wanted), $gpu"
        fi
    done
fi

# ---- the iOS app in the Simulator: the touch controls drawn and given UIKit's touches ----
if [ -d "$work/ios-sim/Nebula.app" ]; then
    sh "$root/docs/plan/apple/sim_start_check.sh" "$work/ios-sim/Nebula.app" "$out/simulator" > "$out/simulator.log" 2>&1
    verdict ios-simulator-touch $? "$(tail -1 "$out/simulator.log"), picture $out/simulator/simulator.png"
else
    say SKIP ios-simulator-touch "no $work/ios-sim/Nebula.app"
fi

echo
if [ "$failed" = 0 ]; then
    echo "Lab check: PASS (LOOK lines are for a person: $summary)" | tee -a "$summary"
else
    echo "Lab check: FAIL ($summary)" | tee -a "$summary"
fi
exit "$failed"
