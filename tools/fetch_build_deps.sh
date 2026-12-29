#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Fetches the dependency sources the SDL builds take from one folder (NEBULA_DEPS: platform/sdl/CMakeLists.txt for
# Linux and Android, platform/apple/CMakeLists.txt for Apple's systems), at the versions and under the folder names
# those files expect. The Windows build fetches its own (cmake/vulkan_deps.cmake).
#
#   tools/fetch_build_deps.sh <folder> [android] [apple]
#
#   android  also libadrenotools with linkernsbypass (the Android app's Vulkan driver loader)
#   apple    also SPIRV-Cross and MoltenVK's macOS release
#
# A folder already there is kept: the script fetches only what is missing. curl and tar are taken from PATH.
# Each fetched folder is checked before it is kept: the digest of what the archive unpacked to (tree_digest) must be the
# one pinned beside it, and MoltenVK's release archive must have its pinned SHA-256 (GitHub's digest of the asset). A
# changed or replaced download stops the script and keeps nothing. A new version is pinned from a folder fetched and
# read through, with the digest this script prints for it:
#
#   tools/fetch_build_deps.sh --digest <folder>
#
# NEBULA_DOWNLOADS names a folder that keeps the fetched archives (GitHub's jobs keep it between runs, .github/actions/
# downloads). An archive found there is unpacked and checked as one just fetched is; one that is not the pinned content is
# deleted and fetched.
set -eu

# The digest of an unpacked folder: SHA-256 over the sorted lines "<sha256> ./<path>" for each file and "link ./<path>
# <target>" for each symbolic link. A tag's source archive is made by GitHub on request and its bytes may change; what it
# unpacks to may not. (A build can leave files in a source folder, such as SPIRV-Tools' __pycache__: pin from a fresh one.)
tree_digest() {
    if command -v sha256sum > /dev/null 2>&1; then sum=sha256sum; else sum="shasum -a 256"; fi
    (
        cd "$1"
        find . -type f -exec $sum {} + | sed 's/^\([0-9a-f]*\) [ *]/\1 /'
        find . -type l -exec sh -c 'for f; do printf "link %s %s\n" "$f" "$(readlink "$f")"; done' sh {} +
    ) | LC_ALL=C sort | $sum | cut -c1-64
}

if [ "${1:-}" = --digest ]; then
    [ $# -eq 2 ] || { echo "usage: fetch_build_deps.sh --digest <folder>" >&2; exit 2; }
    tree_digest "$2"
    exit 0
fi
[ $# -ge 1 ] || { sed -n '7,12p' "$0" >&2; exit 2; }
here=$(cd "$(dirname "$0")" && pwd)
deps=$1
shift
mkdir -p "$deps"
deps=$(cd "$deps" && pwd)

SDL=3.4.18
VULKAN_SDK=vulkan-sdk-1.4.350.1
GLSLANG=16.6.0
VMA=3.4.0
MOLTENVK=v1.4.2
MOLTENVK_SHA256=f95765a6229cb7b915990a2890ce12ebe36a730b021545d3d52ae69ce4c4024e
ADRENOTOOLS=8fae8ce254dfc1344527e05301e43f37dea2df80
LINKERNSBYPASS=aa3975893d83ef1bc84c321ec60c65fbf1287887

# fetch <url> <folder the archive unpacks to> <folder it is kept as> <its tree_digest>
fetch() {
    # An empty folder is not a checkout (a source archive keeps a submodule's folder empty).
    if [ -d "$deps/$3" ] && [ -n "$(ls -A "$deps/$3")" ]; then
        return 0
    fi
    rm -rf "${deps:?}/$3"
    work=$(mktemp -d "$deps/.fetch.XXXXXX")
    kept=${NEBULA_DOWNLOADS:+$NEBULA_DOWNLOADS/$4.tar.gz}
    got=
    # Relative paths: on Windows, Git's tar reads "D:\..." as a remote host.
    if [ -n "$kept" ] && [ -f "$kept" ]; then
        cp "$kept" "$work/archive.tar.gz"
        if (cd "$work" && tar -xzf archive.tar.gz) && [ -d "$work/$2" ]; then got=$(tree_digest "$work/$2"); fi
        if [ "$got" = "$4" ]; then
            echo "kept from an earlier run: $1"
        else
            echo "the kept archive of $1 is not the pinned one: fetched again"
            rm -rf "${work:?}/$2" "$kept"
        fi
    fi
    if [ "$got" != "$4" ]; then
        echo "fetching $1"
        curl -fsSL --retry 3 --retry-all-errors --connect-timeout 30 --speed-limit 10240 --speed-time 60 "$1" -o "$work/archive.tar.gz"
        (cd "$work" && tar -xzf archive.tar.gz)
        got=$(tree_digest "$work/$2")
        if [ "$got" = "$4" ] && [ -n "$kept" ]; then mkdir -p "$NEBULA_DOWNLOADS" && cp "$work/archive.tar.gz" "$kept"; fi
    fi
    if [ "$got" != "$4" ]; then
        rm -rf "$work"
        echo "fetch_build_deps.sh: $1 unpacked to a folder of digest $got, not the pinned $4: nothing kept" >&2
        exit 1
    fi
    mkdir -p "$(dirname "$deps/$3")"
    mv "$work/$2" "$deps/$3"
    rm -rf "$work"
}

github=https://github.com
fetch "$github/libsdl-org/SDL/releases/download/release-$SDL/SDL3-$SDL.tar.gz" "SDL3-$SDL" "SDL3-$SDL" \
    c31816616819644509a800ddd38c8a90a1149c68a93d562384f0c2e20fef771b
fetch "$github/KhronosGroup/Vulkan-Headers/archive/refs/tags/$VULKAN_SDK.tar.gz" "Vulkan-Headers-$VULKAN_SDK" \
    "Vulkan-Headers-$VULKAN_SDK" 0b12e58eb857baf11c4c94ad1e43bf3081d473b6ab8197c5116dd6e9daa915d6
fetch "$github/zeux/volk/archive/refs/tags/$VULKAN_SDK.tar.gz" "volk-$VULKAN_SDK" "volk-$VULKAN_SDK" \
    8d17ceb221ce0fc12ba07975cdccc94c71f3ad1b06b98ad41363017279d49858
fetch "$github/GPUOpen-LibrariesAndSDKs/VulkanMemoryAllocator/archive/refs/tags/v$VMA.tar.gz" \
    "VulkanMemoryAllocator-$VMA" "VulkanMemoryAllocator-v$VMA" 6109b8cf7b5e4a471cef084b03cc3d5480f92079a0b10c3d1a5f05bca1546404
# glslang with the SPIR-V tools and headers of the same Vulkan SDK in the folders its build looks in.
fetch "$github/KhronosGroup/glslang/archive/refs/tags/$GLSLANG.tar.gz" "glslang-$GLSLANG" glslang-src \
    32d079b97def9be38f34520eec672210b7e5fa1018324b70045fc37859af5d15
fetch "$github/KhronosGroup/SPIRV-Tools/archive/refs/tags/$VULKAN_SDK.tar.gz" "SPIRV-Tools-$VULKAN_SDK" \
    glslang-src/External/spirv-tools bcd052a87e760ab8e88b4fcaa12d23ee8f1fcf7d95e23bc4aed38f83f622cc85
fetch "$github/KhronosGroup/SPIRV-Headers/archive/refs/tags/$VULKAN_SDK.tar.gz" "SPIRV-Headers-$VULKAN_SDK" \
    glslang-src/External/spirv-tools/external/spirv-headers b4e3f48f51d162402b510660434aaa64308fd7caca7729c49684936734538f10

for extra in "$@"; do
    case $extra in
    android)
        fetch "$github/bylaws/libadrenotools/archive/$ADRENOTOOLS.tar.gz" "libadrenotools-$ADRENOTOOLS" \
            "libadrenotools-$(echo "$ADRENOTOOLS" | cut -c1-7)" a32cbabe97d10fec33d0f5fff7e461053525b87abd72651b8dde9909175a294e
        fetch "$github/bylaws/liblinkernsbypass/archive/$LINKERNSBYPASS.tar.gz" "liblinkernsbypass-$LINKERNSBYPASS" \
            "libadrenotools-$(echo "$ADRENOTOOLS" | cut -c1-7)/lib/linkernsbypass" \
            1ccf70f11ded455b96f88f830ed371e85e360f3791d13fa2c9bc901823b69b11
        ;;
    apple)
        fetch "$github/KhronosGroup/SPIRV-Cross/archive/refs/tags/$VULKAN_SDK.tar.gz" "SPIRV-Cross-$VULKAN_SDK" \
            "SPIRV-Cross-$VULKAN_SDK" be66d26159989ab08850bfb05ca28c7dd766f08a2d1f686dde1ee765d6588fd8
        if [ ! -d "$deps/MoltenVK" ]; then
            work=$(mktemp -d "$deps/.fetch.XXXXXX")
            sh "$here/pinned_download.sh" "$github/KhronosGroup/MoltenVK/releases/download/$MOLTENVK/MoltenVK-macos.tar" \
                "$MOLTENVK_SHA256" "$work/MoltenVK-macos.tar" || { rm -rf "$work"; exit 1; }
            mkdir -p "$work/MoltenVK"
            tar -xf "$work/MoltenVK-macos.tar" -C "$work/MoltenVK"
            mv "$work/MoltenVK" "$deps/MoltenVK"
            rm -rf "$work"
        fi
        ;;
    *)
        echo "fetch_build_deps.sh: unknown extra $extra (android or apple)" >&2
        exit 2
        ;;
    esac
done
echo "$deps"
