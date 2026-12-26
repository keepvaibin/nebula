#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Packs a Linux build of Nebula for players: Nebula-Linux-<arch>.tar.gz (Nebula-Beta-Linux-<arch>.tar.gz for a beta). Unpacked, its install.sh asks for
# the player's disc image and installs for the user (~/.local/share/Nebula, a menu entry, .luma files and nebula://
# links opening in Nebula) or as a portable folder, in the layout LumaLink reads (current.json, versions/<version>,
# content/game.pak). The game ships no test parts (tools/release_check.ps1); LumaLink's Setup has the test kit.
# The unpacked folder holds what a person starts, install.sh and README.txt, and two folders: files (the program) and
# support (what install.sh copies to the install folder: nebula-launch, uninstall.sh, the menu entry and its icon).
# With --appimage it also makes Nebula-Linux-<machine>.AppImage (Nebula-Beta-Linux-<machine>.AppImage for a beta;
# machine x86_64 or aarch64), one file a person starts by a double click: the same program folder, started by AppRun
# (installer/linux/AppRun: the data folder install.sh installs to, the first start's import of the disc image), with the
# menu entry and the icon inside it. The game updates it in place (update_install_linux.cpp).
#
#   installer/package-linux.sh --bin <folder> --version <version> [--shipped <folder>] [--output <folder>] [--no-mods]
#                              [--appimage <appimagetool> [--runtime <file>]]
#
# --bin      a Linux build's program folder: nebula, libsmg_game.so, libsmg_game_plain.so, libSDL3.so.0,
#            nebula-import, libnebula_import.so, and the game's self-description (luma/ or the files it is made of);
#            on x86-64 also x86-64-v2/ with both modules built for a CPU without x86-64-v3 (platform/linux/build_linux.sh)
# --shipped  the mods the game comes with (*.luma: LumaKit), installed in luma/mods
# --output   where the package goes (default: dist/)
# --no-mods  a package with no mod support (also set by the environment variable NEBULA_MODS=OFF): no libsmg_game.so
#            (the game module that carries the mod rows), no luma/ folder (self-description, SDK, LumaKit), no .luma file
#            type and no nebula:// link in the menu entry
# --appimage the program that packs an AppDir as an AppImage (appimagetool); --runtime the AppImage runtime it puts in
#            front (else appimagetool fetches its own)
set -eu

bin=
version=
shipped=
output=
nomods=
appimagetool=
runtime=
[ "${NEBULA_MODS:-}" = OFF ] && nomods=1
while [ $# -gt 0 ]; do
    case $1 in
        --bin) bin=${2:?}; shift 2 ;;
        --version) version=${2:?}; shift 2 ;;
        --shipped) shipped=${2:?}; shift 2 ;;
        --output) output=${2:?}; shift 2 ;;
        --no-mods) nomods=1; shift ;;
        --appimage) appimagetool=${2:?}; shift 2 ;;
        --runtime) runtime=${2:?}; shift 2 ;;
        *) echo "package-linux.sh: unknown argument $1" >&2; exit 2 ;;
    esac
done
[ -n "$bin" ] && [ -n "$version" ] || { echo "package-linux.sh: --bin and --version are required" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
repo=$(cd "$here/.." && pwd)
bin=$(cd "$bin" && pwd)
[ -n "$output" ] || output=$repo/dist
mkdir -p "$output"
output=$(cd "$output" && pwd)

case $(file -b "$bin/nebula" 2>/dev/null) in
    *aarch64* | *ARM*) arch=arm64 ;;
    *) arch=x64 ;;
esac
name=Nebula-$version-linux-$arch
work=$(mktemp -d "${TMPDIR:-/tmp}/nebula-package.XXXXXX")
trap 'rm -rf "$work"' EXIT INT TERM
pkg=$work/$name
files=$pkg/files
mkdir -p "$files"

modules="libsmg_game.so libsmg_game_plain.so"
[ -z "$nomods" ] || modules=libsmg_game_plain.so
for f in nebula $modules nebula-import libnebula_import.so; do
    [ -f "$bin/$f" ] || { echo "package-linux.sh: $bin has no $f" >&2; exit 1; }
    cp "$bin/$f" "$files/"
done
# The modules are built for x86-64-v3; a CPU without it loads the x86-64-v2 build (host_main.cpp default_module_path).
if [ "$arch" = x64 ]; then
    mkdir -p "$files/x86-64-v2"
    for f in $modules; do
        [ -f "$bin/x86-64-v2/$f" ] || { echo "package-linux.sh: $bin has no x86-64-v2/$f" >&2; exit 1; }
        cp "$bin/x86-64-v2/$f" "$files/x86-64-v2/"
    done
fi
cp -P "$bin"/libSDL3.so* "$files/" 2>/dev/null || { echo "package-linux.sh: $bin has no libSDL3.so" >&2; exit 1; }
for f in libnebula_test_extension.so luma-test.so; do
    [ -f "$bin/$f" ] && echo "package-linux.sh: $f is a test part: left out"
done
# The self-description LumaLink and the game read from luma/ (a package with no mod support has none of it).
if [ -z "$nomods" ]; then
    mkdir -p "$files/luma"
    if [ -d "$bin/luma" ]; then
        # Only the function rows and the JSON descriptions, each in its folder: beside each .rows the build keeps the
        # unit's instrumented copy and nine side files (MODQA-013), which neither the game nor LumaLink reads.
        (cd "$bin/luma" && find . -type f \( -name '*.rows' -o -name '*.json' \) -exec cp --parents {} "$files/luma/" \;)
    else
        for f in luma_types.json luma_functions.json luma_numbers.json smg_game.luma-placement.json smg_game.luma-self.json luma_services.json; do
            [ -f "$bin/$f" ] && cp "$bin/$f" "$files/luma/"
        done
    fi
    rm -rf "$files/luma/test"
    mkdir -p "$files/luma/sdk"
    cp "$repo"/native/include/luma*.h "$repo"/native/include/luma*.ld "$files/luma/sdk/" 2>/dev/null || cp "$repo"/native/include/luma*.h "$files/luma/sdk/"
    if [ -n "$shipped" ]; then
        mkdir -p "$files/luma/mods"
        cp "$shipped"/*.luma "$files/luma/mods/"
    fi
    # What LumaLink matches this Nebula by (luma/target.json) and what it serves (luma/capabilities.json), read from the
    # luma folder's own self-description and services list by the package's importer.
    "$files/nebula-import" luma-target "$files/luma" "$version"
    # luma/ holds rows, JSON, the SDK and the shipped mods, nothing else (no source, no build inputs).
    stray=$(cd "$files/luma" && find . -type f ! -name '*.rows' ! -name '*.json' ! -path './sdk/*' ! -path './mods/*' | head -1)
    if [ -n "$stray" ]; then
        echo "package-linux: luma/ would ship a file that is no rows, description, SDK or mod: $stray" >&2
        exit 1
    fi
fi
cp "$repo/README.md" "$files/"
# Nebula's license, the notices with the license texts they name, and the license lists they link to (docs/licenses):
# the package holds none of the repository's other files, so they have to be in it. The check refuses a package without
# one of them.
python3 -I "$repo/tools/package_notices.py" "$files"
python3 -I "$repo/tools/package_notices.py" --check "$files"
# The form of the game.pak this importer writes (galaxy/store_version.inc): nebula-launch, install.sh and AppRun prepare
# a game of another form again (an update), as the game cannot read it.
tr -d ' \r\n' < "$repo/runtime/include/galaxy/store_version.inc" > "$files/STORE_VERSION"
printf '\n' >> "$files/STORE_VERSION"
# What install.sh, nebula-launch and AppRun share.
cp "$here/linux/nebula-game.sh" "$files/nebula-game.sh"

support=$pkg/support
mkdir -p "$support"
cp "$here/linux/install.sh" "$pkg/"
cp "$here/linux/uninstall.sh" "$here/linux/nebula-launch" "$here/linux/recomplauncher-prepare.sh" "$support/"
# RecompLauncher installs the archive as a folder it manages and reads recomplauncher.json at its top: the game prepared
# from the player's disc by support/recomplauncher-prepare.sh, started as files/nebula with the launcher's data folder.
cp "$here/recomplauncher.json" "$pkg/"
chmod 755 "$pkg/install.sh" "$support/uninstall.sh" "$support/nebula-launch" "$support/recomplauncher-prepare.sh" \
    "$files/nebula" "$files/nebula-import"
if [ -z "$nomods" ]; then
    cp "$repo/platform/linux/dev.nebula.galaxy.desktop" "$repo/platform/linux/dev.nebula.galaxy.xml" "$support/"
else
    # The menu entry without the .luma type and the nebula:// link (and no type file to install).
    sed -e 's#^Exec=nebula-launch --import %u#Exec=nebula-launch#' -e '/^MimeType=/d' -e '/^#/d' \
        "$repo/platform/linux/dev.nebula.galaxy.desktop" > "$support/dev.nebula.galaxy.desktop"
fi
printf '%s\n' "$version" > "$support/VERSION"
# The processor family the programs are built for: install.sh refuses a computer of another.
printf '%s\n' "$arch" > "$support/ARCH"
# What install.sh downloads the ray tracing denoiser by; there is one for x64.
[ "$arch" != x64 ] || python3 -I "$repo/tools/nrd_plugin/pack.py" list linux64 > "$support/denoiser"
# The icon: the largest picture in installer/assets/nebula.ico (each is a PNG or a BMP; the PNG is taken).
python3 - "$repo/installer/assets/nebula.ico" "$support/dev.nebula.galaxy.png" <<'EOF'
import struct, sys
data = open(sys.argv[1], "rb").read()
count = struct.unpack_from("<H", data, 4)[0]
best = None
for i in range(count):
    w, h, _, _, _, _, size, offset = struct.unpack_from("<BBBBHHII", data, 6 + 16 * i)
    png = data[offset:offset + size]
    if png[:8] == b"\x89PNG\r\n\x1a\n" and (best is None or (w or 256) > best[0]):
        best = (w or 256, png)
if best is None:
    sys.exit("nebula.ico has no PNG picture")
open(sys.argv[2], "wb").write(best[1])
EOF
cat > "$pkg/README.txt" <<EOF
START HERE: open a terminal in this folder and run   ./install.sh

Nebula $version for Linux ($arch)

1. Open this folder in a terminal (in most file managers: right-click the empty space, then "Open in Terminal").
2. Type   ./install.sh   and press Enter.
3. It asks for your Super Mario Galaxy disc image (.iso, .rvz or .wbfs), then whether to install for your account (with a
   menu entry) or as a portable folder. Preparing the game takes a few minutes.
4. Start Nebula from your app menu (Nebula), or run   nebula-launch   in a terminal.

If ./install.sh says it cannot run, type   sh install.sh   instead. If zenity or kdialog is installed, install.sh also works
when it is started from the file manager, and then asks and answers in windows.

Needs: a 64-bit Linux with a graphics driver that supports Vulkan, glibc 2.39 or newer (for example Ubuntu 24.04 or
Fedora 40) and your own Super Mario Galaxy disc image.

If the game does not start, its log is ~/.local/share/Nebula/logs/game.log (a portable folder: data/logs/game.log inside it).
Attach that file when you report the fault. ./install.sh --help lists the options. To remove Nebula later, run uninstall.sh in
the folder it was installed to.
EOF

# One name per channel and architecture, as the game's update check looks for it (update_install_linux.cpp).
case $version in
    *-beta*) archive=$output/Nebula-Beta-Linux-$arch.tar.gz ;;
    *) archive=$output/Nebula-Linux-$arch.tar.gz ;;
esac
tar -C "$work" -czf "$archive" "$name"
if command -v sha256sum >/dev/null; then sum=$(sha256sum "$archive"); else sum=$(shasum -a 256 "$archive"); fi
echo "$archive  $(wc -c < "$archive" | tr -d ' ') bytes  SHA-256 ${sum%% *}"

# The AppImage: the archive's files/ as the AppDir, AppRun to start it, the menu entry (its program is the image: Exec
# names AppRun's game, which a desktop's AppImage integration replaces by the image's path) and the icon. Named as the
# game's update looks for it (update_install_linux.cpp platform_asset: the machine's name).
if [ -n "$appimagetool" ]; then
    case $arch in
        arm64) machine=aarch64 ;;
        *) machine=x86_64 ;;
    esac
    case $version in
        *-beta*) image=$output/Nebula-Beta-Linux-$machine.AppImage ;;
        *) image=$output/Nebula-Linux-$machine.AppImage ;;
    esac
    appdir=$work/Nebula.AppDir
    cp -R "$files" "$appdir"
    cp "$here/linux/AppRun" "$appdir/AppRun"
    chmod 755 "$appdir/AppRun"
    # RecompLauncher reads /recomplauncher.json inside an AppImage (its programs: nebula and the setup step at the top).
    cp "$here/recomplauncher.json" "$appdir/recomplauncher.json"
    cp "$here/linux/recomplauncher-prepare.sh" "$appdir/recomplauncher-prepare.sh"
    chmod 755 "$appdir/recomplauncher-prepare.sh"
    sed -e 's#^Exec=nebula-launch#Exec=nebula#' -e '/^#/d' "$support/dev.nebula.galaxy.desktop" > "$appdir/dev.nebula.galaxy.desktop"
    cp "$support/dev.nebula.galaxy.png" "$appdir/dev.nebula.galaxy.png"
    ln -s dev.nebula.galaxy.png "$appdir/.DirIcon"
    rm -f "$image"
    # APPIMAGE_EXTRACT_AND_RUN: appimagetool is itself an AppImage, and a build machine may have no FUSE.
    if [ -n "$runtime" ]; then
        ARCH=$machine APPIMAGE_EXTRACT_AND_RUN=1 "$appimagetool" --no-appstream --runtime-file "$runtime" "$appdir" "$image"
    else
        ARCH=$machine APPIMAGE_EXTRACT_AND_RUN=1 "$appimagetool" --no-appstream "$appdir" "$image"
    fi
    [ -x "$image" ] || chmod 755 "$image"
    if command -v sha256sum >/dev/null; then sum=$(sha256sum "$image"); else sum=$(shasum -a 256 "$image"); fi
    echo "$image  $(wc -c < "$image" | tr -d ' ') bytes  SHA-256 ${sum%% *}"
fi
