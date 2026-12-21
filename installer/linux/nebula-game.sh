# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The prepared game of a Linux install: the one way it is locked, prepared, put in place and put back. Read by nebula-launch (from the
# version folder), by install.sh (from the package) and by AppRun (from the image): `. nebula-game.sh`. Nothing runs when it is read.
# The folder is always the first argument: the one that holds content/, saves/ and game-source.txt.

# Takes the folder for this program: 0 when nobody else prepares, replaces or updates there. An import lasts minutes, and a person
# who sees nothing starts Nebula again: the second one must not work in the same content.new. The lock is the open file's, so it ends
# with the program whatever ends it, and lives on in an importer that outlived the script that started it. Where flock is not
# installed there is no lock, as there was none before.
game_lock() {
    command -v flock >/dev/null 2>&1 || return 0
    (: >> "$1/.preparing") 2>/dev/null || return 0  # a folder that cannot be written: nothing is prepared there either
    exec 9>> "$1/.preparing"
    held=0
    flock -n 9 2>/dev/null || held=$?
    [ "$held" = 0 ] || exec 9>&-
    [ "$held" != 1 ]  # 1: another program has it; anything else is a flock that cannot work here, which is as none
}
game_unlock() {
    command -v flock >/dev/null 2>&1 && flock -u 9 2>/dev/null || true
    exec 9>&- || true
}

# A start that ended between the two moves of game_place: the game that was there goes back. Under the lock.
game_put_back() {
    [ ! -f "$1/content/game.pak" ] && [ -f "$1/content.old/game.pak" ] || return 0
    rm -rf "$1/content"
    mv "$1/content.old" "$1/content"
}

# The form of a prepared game: bytes 8 to 11 of game.pak, a little-endian number (galaxy/asset_store.h kStoreVersion).
game_form() { od -An -tu4 -j8 -N4 "$1" 2>/dev/null | tr -d ' \n'; }
# Whether the game of folder $1 is of another form than the version whose folder is $2 reads (its STORE_VERSION).
game_stale() {
    [ -f "$1/content/game.pak" ] && [ -f "$2/STORE_VERSION" ] &&
        [ "$(game_form "$1/content/game.pak")" != "$(tr -d ' \r\n' < "$2/STORE_VERSION")" ]
}

# The disc image the game was last prepared from, when it is where it was and of the size it had; else nothing.
game_source() {
    [ -f "$1/game-source.txt" ] || return 0
    remembered=$(sed -n 1p "$1/game-source.txt")
    size=$(sed -n 2p "$1/game-source.txt")
    if { [ -d "$remembered" ] && [ "$size" = folder ]; } ||
        { [ -f "$remembered" ] && [ "$(wc -c < "$remembered" | tr -d ' ')" = "$size" ]; }; then
        printf '%s' "$remembered"
    fi
}
game_remember() {
    disc=$(cd "$(dirname "$2")" && pwd)/$(basename "$2")
    if [ -d "$disc" ]; then size=folder; else size=$(wc -c < "$disc" | tr -d ' '); fi
    printf '%s\n%s\n' "$disc" "$size" > "$1/game-source.txt" 2>/dev/null || true
}

# content.new in the place of content, whole: what was there is content.old until the new one is in its place, and goes back when that
# fails. The new files are on the disk first.
game_place() {
    sync "$1/content.new/game.pak" 2>/dev/null || sync
    rm -rf "$1/content.old"
    if [ -e "$1/content" ]; then
        mv "$1/content" "$1/content.old" || return 1
    fi
    if ! mv "$1/content.new" "$1/content"; then
        [ ! -e "$1/content.old" ] || mv "$1/content.old" "$1/content" || true
        return 1
    fi
    rm -rf "$1/content.old"
}

# Prepares the game in $1 from the disc image $2 with the importer $4, which gets the libraries $3. Sets game_why where it fails; the
# game that was there is then still there. Under the lock.
game_prepare() {
    rm -rf "$1/content.new"
    if ! LD_LIBRARY_PATH="$3" "$4" import "$2" --output "$1/content.new" > "$1/import.log" 2>&1 || [ ! -f "$1/content.new/game.pak" ]; then
        rm -rf "$1/content.new"
        game_why="The disc image could not be read (is it Super Mario Galaxy?). What the import wrote is in $1/import.log."
        return 1
    fi
    if ! game_place "$1"; then
        rm -rf "$1/content.new"
        game_why="The prepared game could not be put in $1/content."
        return 1
    fi
    rm -f "$1/import.log"  # kept only when the import fails
    game_remember "$1" "$2"
}

# The saves, the settings and the mods' small files, copied to <data>/update-backup/<version> before another version takes over: as the
# game's own update and Setup on Windows do (runtime/src/update/update.cpp keep_player_data). $1 the data folder, $2 the version that was there.
game_keep_player_data() {
    case $2 in "" | .* | */*) return 0 ;; esac
    kept=$1/update-backup/$2
    [ -d "$1" ] && [ ! -e "$kept" ] || return 0
    rm -rf "$kept.partial"
    mkdir -p "$kept.partial" 2>/dev/null || return 0
    copied=0
    for part in saves settings nand; do
        [ -d "$1/$part" ] || continue
        cp -R -P -p "$1/$part" "$kept.partial/" || copied=-1000
        copied=$((copied + 1))
    done
    for file in "$1"/*; do
        [ -f "$file" ] && [ ! -L "$file" ] && [ "$(wc -c < "$file")" -le 1048576 ] || continue
        cp -p "$file" "$kept.partial/" || copied=-1000
        copied=$((copied + 1))
    done
    if [ -d "$1/mods" ]; then
        (cd "$1/mods" && find . -type f -size -2049 | while IFS= read -r file; do
            mkdir -p "$kept.partial/mods/$(dirname "$file")" && cp -p "$file" "$kept.partial/mods/$file"
        done) || true
    fi
    if [ "$copied" -le 0 ] || ! mv "$kept.partial" "$kept"; then
        rm -rf "$kept.partial"
        [ "$copied" = 0 ] || printf '%s\n' "The saves and settings could not be copied aside; they are not touched by the update." >&2
        return 0
    fi
    sync "$kept" 2>/dev/null || true
    # The two newest copies stay.
    ls -1dt "$1"/update-backup/*/ 2>/dev/null | sed -n '3,$p' | while IFS= read -r old; do rm -rf "$old"; done
    return 0
}
