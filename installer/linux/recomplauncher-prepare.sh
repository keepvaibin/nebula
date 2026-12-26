#!/bin/sh
# SPDX-License-Identifier: GPL-3.0-only
# RecompLauncher's setup step (installer/recomplauncher.json "prepare"): prepares the game from the player's disc image
# into <data>/content, as install.sh and AppRun do, where the launcher's game folder keeps it.
#
#   recomplauncher-prepare.sh <disc image or folder> <data folder>
#
# The launcher runs this step again after every new release. When <data>/content/game.pak is already of the form this
# release's importer writes (files/STORE_VERSION, bytes 8 to 11 of game.pak) and was prepared from the same disc image
# (<data>/game-source.txt: its path and size), it prints "progress 1 Already built" and changes nothing.
# It speaks the launcher's protocol: "progress <0-1> <text>" lines, "wrong-input game <reason>" and a non-zero exit for a
# disc that is not Super Mario Galaxy; on any other failure the reason is the last line printed.
set -eu
self=$(readlink -f "$0" 2>/dev/null || printf '%s' "$0")
here=$(cd "$(dirname "$self")" && pwd)
# The importer: in ../files from the archive's support/, beside this script in the AppImage's folder.
files=$here/../files
[ -x "$files/nebula-import" ] || files=$here
files=$(cd "$files" && pwd)
importer=$files/nebula-import

[ $# -eq 2 ] || { echo "usage: recomplauncher-prepare.sh <disc image or folder> <data folder>"; exit 2; }
disc=$1
data=$2
[ -x "$importer" ] || { echo "This Nebula download has no nebula-import. Install it again."; exit 1; }
[ -f "$disc" ] || [ -d "$disc" ] || { echo "wrong-input game $disc is not a disc image or folder."; exit 1; }
disc=$(cd "$(dirname "$disc")" && pwd)/$(basename "$disc")
if [ -d "$disc" ]; then size=folder; else size=$(wc -c < "$disc" | tr -d ' '); fi

store_of() { od -An -tu4 -j8 -N4 "$1" 2>/dev/null | tr -d ' \n'; }
pak=$data/content/game.pak
if [ -f "$pak" ] && [ -f "$data/game-source.txt" ] &&
    [ "$(sed -n 1p "$data/game-source.txt")" = "$disc" ] && [ "$(sed -n 2p "$data/game-source.txt")" = "$size" ]; then
    if [ ! -f "$files/STORE_VERSION" ] || [ "$(store_of "$pak")" = "$(tr -d ' \r\n' < "$files/STORE_VERSION")" ]; then
        echo "progress 1 Already built"
        exit 0
    fi
fi

# What a cancelled run left.
rm -rf "$data/content.new"
mkdir -p "$data"
echo "progress 0 Reading the disc image"
if ! "$importer" identify "$disc" > "$data/identify.log" 2>&1; then
    cat "$data/identify.log"
    rm -f "$data/identify.log"
    echo "wrong-input game That isn't a Super Mario Galaxy disc (RMGE01, RMGP01 or RMGJ01) that Nebula can read."
    exit 1
fi
rm -f "$data/identify.log"
echo "progress 0.05 Preparing the game. This takes a few minutes."
# The old game.pak's source is forgotten first, so a build cut short never looks finished.
rm -f "$data/game-source.txt"
# The importer's "PROGRESS <read> <total>" lines become the launcher's progress; the rest is passed on. The pipeline's
# status is awk's, which ends with the importer's.
if ! { "$importer" import "$disc" --output "$data/content.new" 2>&1; echo "nebula-import-exit $?"; } | awk '
    /^PROGRESS [0-9]+ [0-9]+$/ { if ($3 > 0) { printf "progress %.3f Preparing the game\n", 0.05 + 0.9 * $2 / $3; fflush() } next }
    /^nebula-import-exit [0-9]+$/ { code = $2; next }
    { print; fflush() }
    END { exit code }' || [ ! -f "$data/content.new/game.pak" ]; then
    rm -rf "$data/content.new"
    echo "The disc image could not be prepared (the importer's message is above)."
    exit 1
fi
rm -rf "$data/content"
mv "$data/content.new" "$data/content"
printf '%s\n%s\n' "$disc" "$size" > "$data/game-source.txt"
echo "progress 1 The game is ready"
