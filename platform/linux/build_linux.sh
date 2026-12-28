#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Builds Nebula for Linux into the program folder installer/package-linux.sh packs: the SDL host with the Vulkan
# renderer (nebula, libSDL3.so), the game module with and without the function rows (libsmg_game.so,
# libsmg_game_plain.so) and its self-description, and the game importer (nebula-import, libnebula_import.so).
#
#   platform/linux/build_linux.sh -d <deps> -l <llvm> -w <work folder> [-s <FSR 3 shaders>] [-r <SPIR-V headers>] [-j <jobs>] [-n] [-o <part>]
#   platform/linux/build_linux.sh -o pack -w <work folder> [-n]
#
#   -o       one part of the build, for a machine of its own (the workflows): host (the program and the importer), game (the game
#            module), game-v2 (the module for x86-64-v2). Each leaves <work>/part-<part>.tar. pack unpacks every part-*.tar of the
#            work folder and makes the program folder of them, compiling nothing.
#   <deps>   the dependency checkouts platform/sdl/CMakeLists.txt names (SDL3, glslang-src, Vulkan-Headers, volk,
#            VulkanMemoryAllocator)
#   <llvm>   LLVM 21 or later, whose clang and lld build everything (platform/linux/llvm-toolchain.cmake): the game
#            module's row generator needs its libclang
#   -s       FidelityFX's Vulkan shader headers, made on Windows (cmake/ffx-vk-shaders, the workflows' step
#            .github/actions/ffx-vk-shaders): with them the program holds AMD's FSR 3. Without them it does not, and says so once.
#            A build that makes a package (the environment variable NEBULA_REQUIRE_FSR3=ON, as release.yml and check.yml set it)
#            stops without them.
#   -r       the folder of rt_shaders_spirv.h, the ray tracer's programs (tools/dev/compile_rt_shaders.py spirv; dxc makes
#            them on any system). Without -r they are made here by a dxc on PATH that writes SPIR-V; with neither the
#            program holds no tracer, and says so. A build that makes a package with ray tracing (NEBULA_REQUIRE_RT=ON, as
#            release.yml sets it) stops without them.
#   -j       how many compiles run at once (default: the build tool's own choice)
#   -n       a build with no mod support (CMake NEBULA_MODS=OFF; the environment variable NEBULA_MODS=OFF does the same): only
#            the plain game module (libsmg_game_plain.so), no function rows, no self-description
#
# The program folder is <work>/bin. The host and the game module are the players' builds, with ThinLTO
# (platform/sdl/CMakeLists.txt NEBULA_HOST_IPO), the module with the Itanium ABI's profile (native/CMakeLists.txt
# NEBULA_PGO; ThinLTO alone without it).
# cmake, ninja, python3 and cargo are taken from PATH.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
deps=
llvm=
work=
jobs=
shaders=
spirv=
nomods=
part=
[ "${NEBULA_MODS:-}" = OFF ] && nomods=1
while getopts "d:l:w:s:r:j:no:" option; do
    case "$option" in
    d) deps=$OPTARG ;;
    l) llvm=$OPTARG ;;
    w) work=$OPTARG ;;
    s) shaders=$OPTARG ;;
    r) spirv=$OPTARG ;;
    j) jobs="--parallel $OPTARG" ;;
    n) nomods=1 ;;
    o) part=$OPTARG ;;
    *) sed -n '7,24p' "$0" >&2; exit 2 ;;
    esac
done
case "$part" in
'' | host | game | game-v2 | pack) ;;
*) echo "build_linux.sh: -o $part: host, game, game-v2 or pack" >&2; exit 2 ;;
esac
# Whether this run does the named part's work: a run with no -o does all of them.
does() { [ -z "$part" ] || [ "$part" = "$1" ]; }
if [ -z "$work" ] || { [ "$part" != pack ] && [ -z "$llvm" ]; } || { does host && [ -z "$deps" ]; }; then
    sed -n '7,24p' "$0" >&2
    exit 2
fi
# Every CMake project reads this (cmake/nebula_options.cmake).
if [ -n "$nomods" ]; then NEBULA_MODS=OFF; export NEBULA_MODS; fi
if [ "$part" != pack ]; then
    for tool in clang clang++ ld.lld; do
        [ -x "$llvm/bin/$tool" ] || { echo "build_linux.sh: no $tool in $llvm/bin" >&2; exit 2; }
    done
fi
# FSR 3 (cmake/fidelityfx_android.cmake): its shader headers come from the Windows step of the workflow's run.
case "${NEBULA_REQUIRE_FSR3:-}" in
ON | on | 1 | TRUE | true | YES | yes | Y | y) require_fsr3=1 ;;
*) require_fsr3= ;;
esac
if [ -n "$shaders" ] && [ ! -f "$shaders/nebula-luma16.txt" ]; then
    echo "build_linux.sh: $shaders holds no nebula-luma16.txt: it is not FidelityFX's shader folder (cmake/ffx-vk-shaders)" >&2
    exit 2
fi
if does host && [ -z "$shaders" ] && [ -n "$require_fsr3" ]; then
    echo "build_linux.sh: this build makes a package, which holds AMD's FSR 3, and no -s <FidelityFX shader headers> was given (they are made on Windows: .github/actions/ffx-vk-shaders)" >&2
    exit 2
fi
if [ -n "$spirv" ]; then
    [ -f "$spirv/rt_shaders_spirv.h" ] || { echo "build_linux.sh: $spirv holds no rt_shaders_spirv.h (-r: the tracer's SPIR-V)" >&2; exit 2; }
fi
# The ray tracer (platform/sdl/CMakeLists.txt): a build that must hold it stops here, before anything is built.
case "${NEBULA_REQUIRE_RT:-}" in
ON | on | 1 | TRUE | true | YES | yes | Y | y)
    if does host && [ -z "$spirv" ] && ! command -v dxc >/dev/null 2>&1; then
        echo "build_linux.sh: this build makes a package with ray tracing, and no -r <SPIR-V headers> was given and no dxc is on PATH" >&2
        exit 2
    fi
    ;;
esac
mkdir -p "$work"
! does host || deps=$(cd "$deps" && pwd)
[ -z "$shaders" ] || shaders=$(cd "$shaders" && pwd)
[ -z "$llvm" ] || llvm=$(cd "$llvm" && pwd)
work=$(cd "$work" && pwd)
# The tracer's programs: the folder -r names, else made here by a dxc that writes SPIR-V.
if [ -n "$spirv" ]; then
    spirv=$(cd "$spirv" && pwd)
elif does host && command -v dxc >/dev/null 2>&1; then
    spirv="$work/spirv"
    mkdir -p "$spirv"
    python3 -X utf8 -I "$root/tools/dev/compile_rt_shaders.py" spirv "$(command -v dxc)" "$spirv/rt_shaders_spirv.h"
elif does host; then
    echo "build_linux.sh: no -r and no dxc on PATH: this build holds no ray tracer" >&2
fi

# Every platform's release items (permissions, usage texts, file and link associations) are in the tree.
python3 "$root/tools/check_platform_items.py" "$root"
# The SDL build holds the shared shading, the water and the tracer's sources the Windows renderers build from.
python3 "$root/platform/sdl/check_sdl_sources.py" "$root"

export NEBULA_LLVM="$llvm"
toolchain="-DCMAKE_TOOLCHAIN_FILE=$here/llvm-toolchain.cmake"

if does host; then
# The host: the SDL program, which makes its shader tools first (platform/sdl/CMakeLists.txt NEBULA_HOST_TOOLS).
# shellcheck disable=SC2086
cmake -S "$root/platform/sdl" -B "$work/host" -G Ninja -DCMAKE_BUILD_TYPE=Release $toolchain "-DNEBULA_DEPS=$deps" ${shaders:+"-DNEBULA_FFX_VK_SHADERS=$shaders"} \
    ${spirv:+"-DGALAXY_RT_SHADER_DIR_SPIRV=$spirv"}
# shellcheck disable=SC2086
cmake --build "$work/host" --target main $jobs
fi

# The game module: both builds of it, the self-description and the services list (no mod support: the plain build only).
# On x86-64 the module is built for x86-64-v3 (native/CMakeLists.txt NEBULA_CPU_LEVEL) and again for x86-64-v2 into
# game-x86-64-v2, which the host loads on a CPU without x86-64-v3.
if does game; then
# shellcheck disable=SC2086
cmake -S "$root/native" -B "$work/game" -G Ninja -DCMAKE_BUILD_TYPE=Release $toolchain -DNEBULA_PGO=ON
if [ -n "$nomods" ]; then
    # shellcheck disable=SC2086
    cmake --build "$work/game" --target smg_game_plain $jobs
else
    # shellcheck disable=SC2086
    cmake --build "$work/game" --target smg_game smg_game_plain luma_self_description luma_services_file $jobs
fi
fi
baseline=
if [ "$(uname -m)" = x86_64 ]; then
    baseline="$work/game-x86-64-v2"
fi
if [ -n "$baseline" ] && does game-v2; then
    # shellcheck disable=SC2086
    cmake -S "$root/native" -B "$baseline" -G Ninja -DCMAKE_BUILD_TYPE=Release $toolchain -DNEBULA_PGO=ON \
        -DNEBULA_CPU_LEVEL=x86-64-v2 -DNEBULA_NATIVE_TESTS=OFF
    if [ -n "$nomods" ]; then
        # shellcheck disable=SC2086
        cmake --build "$baseline" --target smg_game_plain $jobs
    else
        # shellcheck disable=SC2086
        cmake --build "$baseline" --target smg_game smg_game_plain $jobs
    fi
fi

# The importer: the program Setup's import runs and the library the game cooks mods' files with. The source paths it
# keeps (panic texts) name no build machine's folders.
if does host; then
cargo_home=${CARGO_HOME:-$HOME/.cargo}
rustup_home=${RUSTUP_HOME:-$HOME/.rustup}
(
    cd "$root"
    export CARGO_TARGET_DIR="$work/cargo"
    export RUSTFLAGS="--remap-path-prefix=$cargo_home=cargo --remap-path-prefix=$rustup_home=rustup --remap-path-prefix=$root=nebula"
    cargo build --profile dist --locked -p nebula-import --bin nebula-import --lib
)
fi

# One part's files, in a tar beside the build folders (a tar keeps the libraries' links and the modes), for -o pack.
case "$part" in
host) files="host/nebula $(cd "$work" && ls -d host/libSDL3.so*) cargo/dist/nebula-import cargo/dist/libnebula_import.so" ;;
game)
    files="game/libsmg_game_plain.so"
    [ -n "$nomods" ] || files="$files game/libsmg_game.so game/luma game/luma_types/luma_types.json game/luma_types/luma_functions.json game/luma_types/luma_numbers.json game/luma_types/luma_services.json game/smg_game.luma-placement.json game/smg_game.luma-self.json"
    ;;
game-v2)
    files="game-x86-64-v2/libsmg_game_plain.so"
    [ -n "$nomods" ] || files="$files game-x86-64-v2/libsmg_game.so"
    ;;
*) files= ;;
esac
if [ -n "$files" ]; then
    # shellcheck disable=SC2086
    tar -C "$work" -cf "$work/part-$part.tar" $files
    echo "$work/part-$part.tar"
    exit 0
fi
if [ "$part" = pack ]; then
    for tar in "$work"/part-host.tar "$work"/part-game.tar; do
        [ -f "$tar" ] || { echo "build_linux.sh: -o pack: no $tar" >&2; exit 1; }
    done
    [ "$(uname -m)" != x86_64 ] || [ -f "$work/part-game-v2.tar" ] || { echo "build_linux.sh: -o pack: no $work/part-game-v2.tar" >&2; exit 1; }
    for tar in "$work"/part-*.tar; do tar -C "$work" -xf "$tar"; done
fi

# The program folder, as installer/package-linux.sh reads it.
bin="$work/bin"
rm -rf "$bin"
mkdir -p "$bin/luma"
cp "$work/host/nebula" "$bin/nebula"
# SDL's library is built beside the program (platform/sdl/CMakeLists.txt), which finds it in its own folder.
[ -e "$work/host/libSDL3.so.0" ] || { echo "build_linux.sh: the host build has no libSDL3.so.0" >&2; exit 1; }
cp -P "$work/host"/libSDL3.so* "$bin/"
cp "$work/game/libsmg_game_plain.so" "$bin/"
if [ -n "$baseline" ]; then
    mkdir -p "$bin/x86-64-v2"
    cp "$baseline/libsmg_game_plain.so" "$bin/x86-64-v2/"
    [ -n "$nomods" ] || cp "$baseline/libsmg_game.so" "$bin/x86-64-v2/"
fi
cp "$work/cargo/dist/nebula-import" "$work/cargo/dist/libnebula_import.so" "$bin/"
if [ -z "$nomods" ]; then
    cp "$work/game/libsmg_game.so" "$bin/"
    cp -R "$work/game/luma/." "$bin/luma/"
    for file in luma_types/luma_types.json luma_types/luma_functions.json luma_types/luma_numbers.json \
        luma_types/luma_services.json smg_game.luma-placement.json smg_game.luma-self.json; do
        cp "$work/game/$file" "$bin/luma/"
    done
fi
echo "$bin"
