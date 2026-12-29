#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Builds Nebula for macOS and packs it as Nebula.app: the Metal renderer and Apple's own
# host, the game module beside it. Nothing of another system's is in the app.
#
#   build_macos.sh -t <tools> -w <work folder> [-a "x86_64 arm64"] [-r] [-s <macOS SDK>] [-j <jobs>] [-x <Xcode>]
#                  [-m <shipped mods>] [-n] [-R <tracer SPIR-V>] [-T] [-S] [-o host|game]
#   build_macos.sh -P <folder of parts> -w <work folder> [-a "x86_64 arm64"] [-m <shipped mods>] [-n]
#
#   <tools>  holds toolchain/llvm (LLVM 19+), toolchain/libcxx (build_libcxx.sh's output) and deps (the dependency
#            checkouts platform/apple/CMakeLists.txt names). cmake, ninja and cargo are taken from PATH.
#   -a       the processors to build for (default: this machine's). Two make a universal app, which runs on Intel
#            Macs and on Apple silicon. The build machine's own comes first: its build makes the shader tools, which the other
#            one runs.
#   -j       how many compiles run at once (default: the build tool's own choice).
#   -x       an Xcode's Contents/Developer folder, for its Metal compiler, when it is not the machine's selected one:
#            the programs are then compiled into the app's Metal libraries.
#   -m       a folder of the .luma files that come with the game (LumaKit, installer/lumakit): the app carries them in
#            Contents/Resources/luma/mods, where the game installs them from at start.
#   -n       an app with no mod support (CMake NEBULA_MODS=OFF; the environment variable NEBULA_MODS=OFF does the same): only
#            the plain game module, no LumaKit (-m is refused), no .luma type, mod archive type or nebula: link in the
#            Info.plist, no microphone or camera entitlement and no usage text.
#   -R       the tracer's SPIR-V at its Metal places, for a Mac with no dxc: the WORK folder of
#            `tools/dev/translate_rt_shaders_msl.py bound DXC WORK` run where there is one (bound.tsv in it). The build
#            turns it into the tracer's MSL (SPIRV-Cross, then Apple's compiler over every shader): the app traces on a
#            Mac that can (macOS 14, Apple silicon or a GPU with ray tracing). Without it, or a dxc with SPIR-V code
#            generation on the PATH (the Vulkan SDK's), the app holds no tracer shaders and ray tracing does not start.
#   -S       the parts alone, no app: what each processor's build makes (the program, the game modules, the Metal libraries and the
#            shader tables they go with) in <work folder>/part-<processor>. Two Macs then build one processor each, at the same time.
#            A processor that is not this machine's needs no whole build of this machine's: only its shader tools are built.
#   -o       with -S, one half of each part, for a machine of its own: host (the program, the Metal libraries, the shader tables)
#            or game (the game modules). Both halves in one part folder make the whole part.
#   -P       the app from the parts in this folder (part-x86_64, part-arm64, made with -S from the same commit): nothing is
#            compiled. Every part -a names must be there, and the parts' shaders must be the same to the byte: a program finds its
#            Metal functions by their names in the libraries the app carries once.
#   -T       after the build, the tests on this Mac's GPU: the tracer's (galaxy_rt_mtl_context_tests: every pass and water
#            program made, none refused, a program run and timed on the GPU); a failure stops the build.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
# Plan 2.9: every platform's release items (permissions, usage texts, file and link associations) are in the tree.
python3 "$root/tools/check_platform_items.py" "$root"
tools=
work=
archs=$(uname -m)
sdk=
jobs=
xcode=
shipped=
nomods=
rt_spirv=
rt_test=
parts_only=
parts=
half=
[ "${NEBULA_MODS:-}" = OFF ] && nomods=1
while getopts "t:w:a:rs:j:x:m:nR:TSP:o:" option; do
    case "$option" in
    t) tools=$OPTARG ;;
    w) work=$OPTARG ;;
    a) archs=$OPTARG ;;
    s) sdk=$OPTARG ;;
    j) jobs="--parallel $OPTARG" ;;
    x) xcode=$OPTARG ;;
    m) shipped=$OPTARG ;;
    n) nomods=1 ;;
    R) rt_spirv=$OPTARG ;;
    T) rt_test=1 ;;
    S) parts_only=1 ;;
    P) parts=$OPTARG ;;
    o) half=$OPTARG ;;
    *) sed -n '6,36p' "$0" >&2; exit 2 ;;
    esac
done
case "$half" in
'') ;;
host | game) [ -n "$parts_only" ] || { echo "build_macos.sh: -o $half goes with -S" >&2; exit 2; } ;;
*) echo "build_macos.sh: -o $half: host or game" >&2; exit 2 ;;
esac
if [ -z "$work" ] || { [ -z "$tools" ] && [ -z "$parts" ]; } || { [ -n "$parts" ] && [ -n "$parts_only" ]; }; then
    sed -n '6,36p' "$0" >&2
    exit 2
fi
rt_option=
if [ -n "$rt_spirv" ]; then
    [ -f "$rt_spirv/bound.tsv" ] || { echo "build_macos.sh: -R $rt_spirv has no bound.tsv (a whole translate_rt_shaders_msl.py bound run makes it)" >&2; exit 2; }
    rt_option="-DGALAXY_RT_SPIRV_FOR_METAL=$(cd "$rt_spirv" && pwd)"
fi
if [ -n "$nomods" ]; then
    # Every CMake project reads this (cmake/nebula_options.cmake).
    NEBULA_MODS=OFF
    export NEBULA_MODS
    [ -z "$shipped" ] || { echo "build_macos.sh: -n (no mod support) and -m (the shipped mods) do not go together" >&2; exit 2; }
fi
if [ -n "$shipped" ] && ! ls "$shipped"/*.luma > /dev/null 2>&1; then
    echo "the shipped mods folder has no .luma file: $shipped" >&2
    exit 2
fi
[ -n "$sdk" ] || [ -n "$parts" ] || sdk=$(xcrun --sdk macosx --show-sdk-path)

host_arch=$(uname -m)
# The build machine's own processor first.
ordered=
for arch in $archs; do
    [ "$arch" = "$host_arch" ] && ordered="$arch"
done
for arch in $archs; do
    [ "$arch" = "$host_arch" ] || ordered="$ordered $arch"
done

# The source paths Rust keeps (panic texts) name no build machine's folders, as in build_linux.sh.
cargo_home=${CARGO_HOME:-$HOME/.cargo}
rustup_home=${RUSTUP_HOME:-$HOME/.rustup}
export RUSTFLAGS="--remap-path-prefix=$cargo_home=cargo --remap-path-prefix=$rustup_home=rustup --remap-path-prefix=$root=nebula"

# A build for one processor: `common` is what every CMake project of it takes.
set_common() {
    common="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$here/toolchain.cmake -DNEBULA_APPLE_LLVM=$tools/toolchain/llvm -DNEBULA_APPLE_LIBCXX=$tools/toolchain/libcxx -DNEBULA_APPLE_PLATFORM=macos -DNEBULA_APPLE_ARCH=$1 -DNEBULA_APPLE_SDK=$sdk"
}

# The host's build tree for one processor, configured. This machine's own makes the shader tools (host-tools in it); another
# processor's runs them, so they are built first when no whole build of this machine's came before it.
prepare_host() {
    set_common "$1"
    if [ "$1" = "$host_arch" ]; then
        # shellcheck disable=SC2086
        cmake -S "$here" -B "$work/macos-$1/host" $common "-DNEBULA_DEPS=$tools/deps" "-DNEBULA_METAL_DEVELOPER_DIR=$xcode" $rt_option
        return
    fi
    if [ -z "$host_built" ]; then
        (prepare_host "$host_arch")
        # shellcheck disable=SC2086
        cmake --build "$work/macos-$host_arch/host" --target nebula_apple_host_tools $jobs
    fi
    # shellcheck disable=SC2086
    cmake -S "$here" -B "$work/macos-$1/host" $common "-DNEBULA_DEPS=$tools/deps" \
        "-DNEBULA_HOST_TOOLS=$work/macos-$host_arch/host/host-tools" "-DNEBULA_METAL_DEVELOPER_DIR=$xcode" $rt_option
}

host_built=
preparing=
trap '[ -z "$preparing" ] || kill "$preparing" 2>/dev/null || true' EXIT
[ -z "$parts" ] || building=
for arch in ${building-$ordered}; do
    mkdir -p "$work/macos-$arch"
    # The host is configured while the game compiles: minutes of one core's work. Its output comes after the game's.
    if [ "$half" != game ]; then
        (prepare_host "$arch") > "$work/macos-$arch/host-prepare.log" 2>&1 &
        preparing=$!
    fi
    set_common "$arch"
    # The players' build: ThinLTO for the game module with the Itanium ABI's profile (native/CMakeLists.txt NEBULA_PGO;
    # ThinLTO alone without it; no ThinLTO where the linker cannot).
    # shellcheck disable=SC2086
    [ "$half" = host ] || cmake -S "$root/native" -B "$work/macos-$arch/game" $common -DNEBULA_PGO=ON
    # shellcheck disable=SC2086
    # Both game modules: the host loads libsmg_game_plain.dylib unless a mod's code needs the rows (no mod support: the
    # plain one only).
    if [ "$half" = host ]; then
        :
    elif [ -n "$nomods" ]; then
        cmake --build "$work/macos-$arch/game" --target smg_game_plain $jobs
    else
        cmake --build "$work/macos-$arch/game" --target smg_game smg_game_plain $jobs
    fi
    tree="$work/macos-$arch/host"
    if [ "$half" != game ]; then
        prepared=0
        wait "$preparing" || prepared=$?
        preparing=
        cat "$work/macos-$arch/host-prepare.log"
        [ "$prepared" = 0 ] || { echo "build_macos.sh: the $arch host could not be prepared (exit $prepared, above)" >&2; exit 1; }
        # shellcheck disable=SC2086
        cmake --build "$tree" --target nebula_native $jobs
        [ "$arch" != "$host_arch" ] || host_built=1
    fi
    if [ -n "$rt_test" ] && [ "$arch" = "$host_arch" ]; then
        # shellcheck disable=SC2086
        cmake --build "$tree" --target galaxy_rt_mtl_context_tests $jobs
        "$tree/galaxy_rt_mtl_context_tests"
    fi
    # Its part: what the app takes of this build, and in shaders/ what has to be the same in every part.
    part="$work/part-$arch"
    rm -rf "$part"
    mkdir -p "$part/shaders"
    if [ "$half" != host ]; then
        cp "$work/macos-$arch/game/libsmg_game_plain.dylib" "$part/"
        [ -n "$nomods" ] || cp "$work/macos-$arch/game/libsmg_game.dylib" "$part/"
    fi
    [ "$half" != game ] || continue
    cp "$tree/Nebula" "$part/"
    for file in programs_2_4.metallib programs_3_0.metallib utility.metallib programs_metal.bin programs_msl.bin utility_msl/utility_msl.bin \
        rt_shaders/rt_shaders_msl.h; do
        [ ! -f "$tree/generated/$file" ] || cp "$tree/generated/$file" "$part/shaders/"
    done
done
if [ -n "$parts_only" ]; then
    for arch in $ordered; do echo "$work/part-$arch"; done
    exit 0
fi

# The app: the program, and in Contents/Frameworks the game module.
app="$work/Nebula.app"
rm -rf "$app"
mkdir -p "$app/Contents/MacOS" "$app/Contents/Frameworks" "$app/Contents/Resources"
[ -n "$parts" ] || parts=$work
first=
for arch in $ordered; do
    part="$parts/part-$arch"
    for file in Nebula libsmg_game_plain.dylib $([ -n "$nomods" ] || echo libsmg_game.dylib); do
        [ -f "$part/$file" ] || { echo "build_macos.sh: the $arch part has no $file: $part" >&2; exit 1; }
        [ "$(lipo -archs "$part/$file")" = "$arch" ] || { echo "build_macos.sh: $part/$file is not for $arch: $(lipo -archs "$part/$file")" >&2; exit 1; }
    done
    # Two parts were made from the same commit with the same Metal compiler, or the second program asks for functions the libraries
    # do not have under those names.
    if [ -z "$first" ]; then
        first=$part
    elif ! diff -r "$first/shaders" "$part/shaders" > /dev/null; then
        echo "build_macos.sh: the parts' shaders differ: they are not from one commit and one Metal compiler" >&2
        diff -rq "$first/shaders" "$part/shaders" >&2 || true
        exit 1
    fi
done
# One file for every processor of the app, this machine's first.
join() {
    files=
    for arch in $ordered; do files="$files $parts/part-$arch/$1"; done
    # shellcheck disable=SC2086
    set -- "$2" $files
    # shellcheck disable=SC2086
    if [ $# -gt 2 ]; then lipo -create $files -output "$1"; else cp "$2" "$1"; fi
    chmod 755 "$1"  # a part that came through a zip has lost it
}
join Nebula "$app/Contents/MacOS/Nebula"
[ -n "$nomods" ] || join libsmg_game.dylib "$app/Contents/Frameworks/libsmg_game.dylib"
join libsmg_game_plain.dylib "$app/Contents/Frameworks/libsmg_game_plain.dylib"

# The debug map names the build machine's object files: out, before the signature. The symbol table stays (a crash report
# reads it).
strip -S "$app/Contents/MacOS/Nebula" "$app/Contents/Frameworks/"*.dylib

# The programs' and the renderer's own Metal libraries, when the build machine had Apple's compiler to make them (the
# same for every processor: held against each other above).
for library in programs_2_4.metallib programs_3_0.metallib utility.metallib; do
    if [ -f "$first/shaders/$library" ]; then
        cp "$first/shaders/$library" "$app/Contents/Resources/$library"
    fi
done

# The mods that come with the game (the game installs them from here at start: galaxy/platform_paths.h
# package_directory).
if [ -n "$shipped" ]; then
    mkdir -p "$app/Contents/Resources/luma/mods"
    cp "$shipped"/*.luma "$app/Contents/Resources/luma/mods/"
fi

version=$(sed -n 's/^project(Nebula VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
# The system reads the three numbers as the app's version (a pre-release label is no part of CFBundleShortVersionString);
# the game's own version, with the label, is in the program (NEBULA_VERSION).
if [ -n "$nomods" ]; then
    # No mod support: the Info.plist has no .luma type, mod archive type, nebula: link or usage text.
    sed "s/@NEBULA_VERSION@/$version/g" "$here/Info.macos.plist.in" | sed '/<!-- mods:begin/,/<!-- mods:end -->/d' > "$app/Contents/Info.plist"
    python3 "$root/tools/package_text.py" apple "$app/Contents/Resources" --no-mods
else
    sed "s/@NEBULA_VERSION@/$version/g" "$here/Info.macos.plist.in" > "$app/Contents/Info.plist"
    # The Info.plist's player texts in every language the game ships.
    python3 "$root/tools/package_text.py" apple "$app/Contents/Resources"
fi
# Nebula's license and the notices of what the app carries, with the license texts they name (BoringSSL's, FidelityFX FSR
# 1's, ...): the app holds none of the repository's other files. Before the signature, which covers them.
python3 -I "$root/tools/package_notices.py" "$app/Contents/Resources"
python3 -I "$root/tools/package_notices.py" --check "$app/Contents/Resources"

# The icon: every size of the iconset from the 1024 px picture.
iconset="$work/Nebula.iconset"
rm -rf "$iconset"
mkdir -p "$iconset"
icon="$root/installer/assets/nebula-1024.png"
if [ -f "$icon" ]; then
    for size in 16 32 128 256 512; do
        sips -z $size $size "$icon" --out "$iconset/icon_${size}x${size}.png" >/dev/null
        double=$((size * 2))
        sips -z $double $double "$icon" --out "$iconset/icon_${size}x${size}@2x.png" >/dev/null
    done
    iconutil -c icns "$iconset" -o "$app/Contents/Resources/Nebula.icns" || echo "no icon: iconutil could not write it" >&2
else
    echo "no icon: installer/assets/nebula-1024.png is missing" >&2
fi

# Signed for this machine (an ad-hoc signature, which Apple silicon requires of every program it runs). An app given
# to someone else is opened the first time from System Settings > Privacy & Security ("Open Anyway"), or signed with
# a Developer ID and notarized instead.
# The hardened runtime, with Nebula.entitlements: the app is refused everything the system guards that it does not
# name there, without the player being asked (the microphone above all, which macOS otherwise asks for whenever the
# sound goes to a device that also has inputs).
[ -n "$nomods" ] || codesign --force --options runtime --sign - "$app/Contents/Frameworks/libsmg_game.dylib"
codesign --force --options runtime --sign - "$app/Contents/Frameworks/libsmg_game_plain.dylib"
entitlements="$here/Nebula.entitlements"
[ -z "$nomods" ] || entitlements="$here/Nebula-no-mods.entitlements"
codesign --force --options runtime --entitlements "$entitlements" --sign - "$app"
# A signature that does not hold over every file is what makes macOS call a downloaded app "damaged".
codesign --verify --deep --strict "$app"

# What is given to another Mac: the app zipped by ditto, which keeps the bundle and its signature as they are, and
# how to open it the first time.
package="$work/Nebula-macOS"
rm -rf "$package" "$work/Nebula-macOS.zip"
mkdir -p "$package"
ditto --norsrc --noextattr "$app" "$package/Nebula.app"
cp "$here/recomplauncher.json" "$package/recomplauncher.json"  # RecompLauncher reads it from beside the app
case " $ordered " in
    *" arm64 "*" x86_64 "* | *" x86_64 "*" arm64 "*) macs="Intel and Apple silicon" ;;
    *" arm64 "*) macs="Apple silicon" ;;
    *) macs="Intel" ;;
esac
echo "Nebula for Mac ($macs, macOS 12 or later)" > "$package/How to open Nebula.txt"
cat >> "$package/How to open Nebula.txt" <<'TEXT'

1. Unzip the download by opening it in the Finder (macOS's own unzip), and move Nebula.app to your Applications folder.
   Another program's unzip can break the app's signature.
2. Open it. macOS says it cannot check the app for malicious software (it is not from the App Store or a registered
   developer): choose Done, then open System Settings > Privacy & Security, scroll down, and choose "Open Anyway"
   next to Nebula. On macOS 14 or earlier you can instead Control-click the app and choose Open.
3. The first start asks for your Super Mario Galaxy disc image (.iso, or a folder it was extracted to) and sets the
   game up from it, once. Then the game prepares its graphics for your Mac (a bar shows how far) and starts.

The game's data, saves and settings are in ~/Library/Application Support/Nebula.

If macOS will not open Nebula, or Nebula says that the system refused a part of it: macOS marks every downloaded file as
coming from the internet, and it can refuse files with that mark that are not signed by Apple. Open Terminal and run the
next line (change the folder if Nebula.app is not in Applications), then open Nebula again:

    xattr -dr com.apple.quarantine /Applications/Nebula.app

It only removes that mark from Nebula's files. If Nebula still does not start, send us the file
~/Library/Application Support/Nebula/logs/game.log
TEXT
# No file's extended attributes go in: an unzip tool other than macOS's own writes them as "._" files inside the app,
# which breaks its signature. The signature needs none of them.
xattr -cr "$package"
ditto -c -k --norsrc --noextattr --keepParent "$package" "$work/Nebula-macOS.zip"
codesign --verify --deep --strict "$package/Nebula.app"
echo "$app"
echo "$work/Nebula-macOS.zip"
