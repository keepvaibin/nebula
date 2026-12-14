#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# Builds Nebula for iPhone and iPad (or the iOS Simulator) and packs it as Nebula.app: the Metal renderer with the SDL
# host (platform/apple/metal.cmake nebula_metal; SDL's UIKit window, touch and lifecycle), the game module in the app's
# Frameworks folder. An iOS app loads no code from outside its bundle and none it makes itself: the module is a signed
# framework the program opens from Frameworks (game_module.h module_in_app), nothing is compiled to machine code at run
# time.
#
#   build_ios.sh -t <tools> -w <work folder> -H <host tools> [-p iphoneos|iphonesimulator] [-j <jobs>] [-x <Xcode>]
#                [-c <signing identity>] [-e <provisioning profile>] [-n] [-R <tracer SPIR-V>]
#
#   <tools>  holds toolchain/llvm (LLVM 19+), toolchain/libcxx (build_libcxx.sh's ios-arm64 or ios-simulator-arm64
#            output) and deps (the dependency checkouts platform/apple/CMakeLists.txt names). cmake, ninja and cargo are
#            taken from PATH.
#   -H       the host-tools folder of a macOS build made on this machine (build_macos.sh's
#            <work>/macos-<arch>/host/host-tools; or NEBULA_HOST_TOOLS): the shader tools run on the build machine.
#   -p       iphoneos (a device, arm64; the default) or iphonesimulator (the Simulator on Apple silicon, arm64).
#   -j       how many compiles run at once (default: the build tool's own choice).
#   -x       an Xcode's Contents/Developer folder, for its Metal compiler, when it is not the machine's selected one.
#   -c       the identity codesign signs with (default "-": an ad-hoc signature, which the Simulator runs; a device needs
#            an Apple Development identity and -e).
#   -e       the provisioning profile (embedded.mobileprovision) a device build carries; its entitlements are the
#            signature's. Give its App ID Extended Virtual Addressing: game.pak (3.7 GB) is mapped whole.
#   -n       an app with no mod support (CMake NEBULA_MODS=OFF; the environment variable NEBULA_MODS=OFF does the same):
#            only the plain game module, no .luma type or nebula: link in the Info.plist and no usage text.
#   -R       the tracer's SPIR-V at its Metal places (build_macos.sh -R's folder): the app's tracer MSL, made with the Mac
#            build's SPIRV-Cross (spirv_cross in the host tools) and checked by Apple's compiler for this platform. The
#            tracer starts on an iPhone or iPad that can trace (iOS 17, an Apple GPU with ray tracing). Its pbr folder,
#            where there is one, gives the enhanced picture's programs the same way.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
root=$(cd "$here/../.." && pwd)
apple="$root/platform/apple"
# Plan 2.9: every platform's release items (permissions, usage texts, file and link associations) are in the tree.
python3 "$root/tools/check_platform_items.py" "$root"
tools=
work=
host_tools=${NEBULA_HOST_TOOLS:-}
sdk_name=iphoneos
jobs=
xcode=
identity=-
profile=
nomods=
rt_spirv=
[ "${NEBULA_MODS:-}" = OFF ] && nomods=1
while getopts "t:w:H:p:j:x:c:e:nR:" option; do
    case "$option" in
    t) tools=$OPTARG ;;
    w) work=$OPTARG ;;
    H) host_tools=$OPTARG ;;
    p) sdk_name=$OPTARG ;;
    j) jobs="--parallel $OPTARG" ;;
    x) xcode=$OPTARG ;;
    c) identity=$OPTARG ;;
    e) profile=$OPTARG ;;
    n) nomods=1 ;;
    R) rt_spirv=$OPTARG ;;
    *) sed -n '9,30p' "$0" >&2; exit 2 ;;
    esac
done
if [ -z "$tools" ] || [ -z "$work" ] || [ -z "$host_tools" ]; then
    sed -n '9,30p' "$0" >&2
    exit 2
fi
rt_option=
if [ -n "$rt_spirv" ]; then
    [ -f "$rt_spirv/bound.tsv" ] || { echo "build_ios.sh: -R $rt_spirv has no bound.tsv (a whole translate_rt_shaders_msl.py bound run makes it)" >&2; exit 2; }
    [ -x "$host_tools/spirv_cross" ] || { echo "build_ios.sh: $host_tools has no spirv_cross: a build_macos.sh build makes it" >&2; exit 2; }
    rt_option="-DGALAXY_RT_SPIRV_FOR_METAL=$(cd "$rt_spirv" && pwd)"
    if [ -f "$rt_spirv/pbr/pbr_bound.tsv" ]; then
        rt_option="$rt_option -DGALAXY_PBR_SPIRV_FOR_METAL=$(cd "$rt_spirv/pbr" && pwd)"
    fi
fi
case "$sdk_name" in
iphoneos) platform=ios; plist_platform=iPhoneOS ;;
iphonesimulator) platform=ios-simulator; plist_platform=iPhoneSimulator ;;
*) echo "build_ios.sh: -p is iphoneos or iphonesimulator, not '$sdk_name'" >&2; exit 2 ;;
esac
if [ ! -x "$host_tools/galaxy_native_spirv" ] || [ ! -x "$host_tools/programs_msl" ]; then
    echo "build_ios.sh: $host_tools has no shader tools: build_macos.sh makes them (<work>/macos-<arch>/host/host-tools)" >&2
    exit 2
fi
if [ -n "$nomods" ]; then
    # Every CMake project reads this (cmake/nebula_options.cmake).
    NEBULA_MODS=OFF
    export NEBULA_MODS
fi
if [ "$sdk_name" = iphoneos ] && [ "$identity" = - ]; then
    echo "build_ios.sh: an ad-hoc signature does not install on an iPhone or iPad: give -c and -e for one" >&2
fi
sdk=$(xcrun --sdk "$sdk_name" --show-sdk-path)
arch=arm64

common="-G Ninja -DCMAKE_BUILD_TYPE=Release -DCMAKE_TOOLCHAIN_FILE=$apple/toolchain.cmake -DNEBULA_APPLE_LLVM=$tools/toolchain/llvm -DNEBULA_APPLE_LIBCXX=$tools/toolchain/libcxx -DNEBULA_APPLE_PLATFORM=$platform -DNEBULA_APPLE_ARCH=$arch -DNEBULA_APPLE_SDK=$sdk"
# The players' build, as on a Mac (build_macos.sh): ThinLTO for the game module with the Itanium ABI's profile.
# shellcheck disable=SC2086
cmake -S "$root/native" -B "$work/game" $common -DNEBULA_PGO=ON
if [ -n "$nomods" ]; then
    # shellcheck disable=SC2086
    cmake --build "$work/game" --target smg_game_plain $jobs
else
    # shellcheck disable=SC2086
    cmake --build "$work/game" --target smg_game smg_game_plain $jobs
fi
# The host: this build is for another system than the build machine's, so the shader tools are the Mac build's. The
# programs' MSL is this platform's own (programs_msl ... ios), made here.
# shellcheck disable=SC2086
cmake -S "$apple" -B "$work/host" $common "-DNEBULA_DEPS=$tools/deps" "-DNEBULA_HOST_TOOLS=$host_tools" \
    "-DNEBULA_METAL_DEVELOPER_DIR=$xcode" $rt_option
# shellcheck disable=SC2086
cmake --build "$work/host" --target nebula_metal $jobs

# The app: a flat bundle, the program at its top and the game module in Frameworks/smg_game.framework, which
# module_in_app names (galaxy/game_module.h); the plain module beside the rows module in it (plain_beside).
app="$work/Nebula.app"
framework="$app/Frameworks/smg_game.framework"
rm -rf "$app"
mkdir -p "$framework"
cp "$work/host/nebula-metal" "$app/Nebula"
if [ -z "$nomods" ]; then
    cp "$work/game/libsmg_game.dylib" "$framework/smg_game"
    install_name_tool -id @rpath/smg_game.framework/smg_game "$framework/smg_game"
fi
cp "$work/game/libsmg_game_plain.dylib" "$framework/smg_game_plain"
install_name_tool -id @rpath/smg_game.framework/smg_game_plain "$framework/smg_game_plain"
version=$(sed -n 's/^project(Nebula VERSION \([0-9.]*\).*/\1/p' "$root/CMakeLists.txt")
executable=smg_game
[ -z "$nomods" ] || executable=smg_game_plain
cat > "$framework/Info.plist" <<PLIST
<?xml version="1.0" encoding="UTF-8"?>
<!DOCTYPE plist PUBLIC "-//Apple//DTD PLIST 1.0//EN" "http://www.apple.com/DTDs/PropertyList-1.0.dtd">
<plist version="1.0">
<dict>
    <key>CFBundleExecutable</key>
    <string>$executable</string>
    <key>CFBundleIdentifier</key>
    <string>dev.nebula.galaxy.game</string>
    <key>CFBundleInfoDictionaryVersion</key>
    <string>6.0</string>
    <key>CFBundleName</key>
    <string>smg_game</string>
    <key>CFBundlePackageType</key>
    <string>FMWK</string>
    <key>CFBundleShortVersionString</key>
    <string>$version</string>
    <key>CFBundleVersion</key>
    <string>$version</string>
    <key>CFBundleSupportedPlatforms</key>
    <array>
        <string>$plist_platform</string>
    </array>
    <key>MinimumOSVersion</key>
    <string>16.0</string>
</dict>
</plist>
PLIST

# The programs' and the renderer's own Metal libraries (NSBundle's resources: the bundle's top on iOS).
for library in programs_2_4.metallib programs_3_0.metallib utility.metallib; do
    if [ -f "$work/host/generated/$library" ]; then
        cp "$work/host/generated/$library" "$app/$library"
    fi
done

# The fonts that draw the game's text in its 14 languages, a file of their own beside their license (SIL OFL 1.1), where
# the game looks for them (galaxy/platform_paths.h package_directory: the bundle's top on iOS). Made by the importer on this Mac.
mkdir -p "$app/fonts"
cargo run --release --locked --manifest-path "$root/Cargo.toml" -p nebula-import --bin nebula-import -- text-fonts \
    "$root/localization/NebulaText.tsv" "$root/assets/fonts/nebula-text" --output "$app/fonts/nebula-fonts.pak"
cp "$root/assets/fonts/nebula-text/OFL.txt" "$app/fonts/"

# The Info.plist, with the version and the platform; its player texts in every language the game ships.
if [ -n "$nomods" ]; then
    sed -e "s/@NEBULA_VERSION@/$version/g" -e "s/@NEBULA_IOS_PLATFORM@/$plist_platform/g" "$here/Info.ios.plist.in" |
        sed '/<!-- mods:begin/,/<!-- mods:end -->/d' > "$app/Info.plist"
    python3 "$root/tools/package_text.py" apple "$app" --no-mods
else
    sed -e "s/@NEBULA_VERSION@/$version/g" -e "s/@NEBULA_IOS_PLATFORM@/$plist_platform/g" "$here/Info.ios.plist.in" \
        > "$app/Info.plist"
    python3 "$root/tools/package_text.py" apple "$app"
fi
plutil -lint "$app/Info.plist"
printf 'APPL????' > "$app/PkgInfo"
# Nebula's license and the notices of what the app carries.
python3 -I "$root/tools/package_notices.py" "$app"

# The icon: the asset catalog (platform/ios/Assets.xcassets, one 1024 px opaque picture, every size made from it)
# compiled by actool into Assets.car and the iPhone and iPad sizes, its Info.plist keys (CFBundleIcons,
# CFBundleIconName) merged into the app's.
icon="$root/installer/assets/nebula-ios-1024.png"
if [ ! -f "$icon" ]; then
    echo "build_ios.sh: no icon: installer/assets/nebula-ios-1024.png is missing" >&2
    exit 1
fi
rm -rf "$work/Assets.xcassets"
cp -R "$here/Assets.xcassets" "$work/Assets.xcassets"
cp "$icon" "$work/Assets.xcassets/AppIcon.appiconset/nebula-ios-1024.png"
xcrun actool "$work/Assets.xcassets" --compile "$app" --platform "$sdk_name" --minimum-deployment-target 16.0 \
    --target-device iphone --target-device ipad --app-icon AppIcon \
    --output-partial-info-plist "$work/assets-info.plist" --output-format human-readable-text --errors --warnings
/usr/libexec/PlistBuddy -c "Merge $work/assets-info.plist" "$app/Info.plist"
[ -f "$app/Assets.car" ] || { echo "build_ios.sh: actool made no Assets.car" >&2; exit 1; }

# The privacy manifest: the required-reason APIs the app calls, and that it tracks and collects nothing.
cp "$here/PrivacyInfo.xcprivacy" "$app/PrivacyInfo.xcprivacy"
plutil -lint "$app/PrivacyInfo.xcprivacy"

# The export-compliance answer (ITSAppUsesNonExemptEncryption false: TLS only, through the system and BoringSSL) is
# the owner's legal call, so it goes in only when the build is told to (NEBULA_IOS_EXEMPT_ENCRYPTION=1); without it
# App Store Connect asks at each upload.
if [ "${NEBULA_IOS_EXEMPT_ENCRYPTION:-}" = 1 ]; then
    /usr/libexec/PlistBuddy -c "Add :ITSAppUsesNonExemptEncryption bool false" "$app/Info.plist"
fi
plutil -lint "$app/Info.plist"

# Signed from the inside out: each module in the framework, the framework, then the app (which seals the rest).
if [ -n "$profile" ]; then
    cp "$profile" "$app/embedded.mobileprovision"
fi
[ -n "$nomods" ] || codesign --force --sign "$identity" "$framework/smg_game_plain"
codesign --force --sign "$identity" "$framework"
if [ -n "$profile" ]; then
    # A device build's entitlements are its profile's (the application identifier and team the system checks).
    entitlements="$work/entitlements.plist"
    security cms -D -i "$profile" > "$work/profile.plist"
    /usr/libexec/PlistBuddy -x -c "Print :Entitlements" "$work/profile.plist" > "$entitlements"
    codesign --force --sign "$identity" --entitlements "$entitlements" "$app"
else
    codesign --force --sign "$identity" "$app"
fi
codesign --verify --deep --strict "$app"
echo "$app"
