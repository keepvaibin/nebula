# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# The prepared game of a Linux install: the one way it is locked, prepared, put in place and put back. Read by nebula-launch (from the
# version folder), by install.sh (from the package) and by AppRun (from the image): `. nebula-game.sh`. Nothing runs when it is read.
# The folder is always the first argument: the one that holds content/, saves/ and game-source.txt.

# Version $1 is newer than $2: the three numbers, then a release after its pre-releases, then the pre-release's number
# (installer/native/release_channel.h CompareReleaseVersions).
game_version_key() {
    printf '%s\n' "$1" | awk '{
        numbers = $0; label = ""; dash = index($0, "-")
        if (dash) { numbers = substr($0, 1, dash - 1); label = substr($0, dash + 1) }
        split(numbers, n, ".")
        number = 0; if (match(label, /\.[0-9]+$/)) number = substr(label, RSTART + 1) + 0
        printf "%010d%010d%010d%d%010d\n", n[1], n[2], n[3], (dash ? 0 : 1), number
    }'
}
game_newer() {
    first=$(game_version_key "$1")
    second=$(game_version_key "$2")
    [ "$first" != "$second" ] && [ "$(printf '%s\n%s\n' "$first" "$second" | LC_ALL=C sort | tail -n 1)" = "$first" ]
}
# The newest version whose program lies in versions/ of the install $1, for one whose current.json says none; else nothing.
game_installed_version() {
    newest=
    for folder in "$1"/versions/*; do
        [ -f "$folder/nebula" ] || continue
        case $folder in *.new | *.old) continue ;; esac
        [ -n "$newest" ] && ! game_newer "${folder##*/}" "$newest" || newest=${folder##*/}
    done
    printf '%s' "$newest"
}

# The files of a version folder, one path a line, as the list written when it is installed names them (nebula-files.txt).
game_list() { (cd "$1" && find . \( -type f -o -type l \) | sed 's:^\./::'); printf 'nebula-files.txt\n'; }
# Takes from folder $1 the files the list $2 names, then the folders that left empty and $1 itself when it is empty. Nothing else is
# touched, whatever folder it is in: a path out of $1, or through a link to another folder, is left.
game_remove_listed() {
    [ -d "$1" ] && [ -f "$2" ] || return 0
    listed=$(cat "$2")  # the list may lie in the folder, and go with it
    printf '%s\n' "$listed" | while IFS= read -r path; do
        case $path in "" | /* | .. | ../* | */.. | */../*) continue ;; esac
        parent=$path
        linked=0
        while [ "$parent" != "${parent%/*}" ]; do
            parent=${parent%/*}
            [ ! -L "$1/$parent" ] || linked=1
        done
        [ "$linked" = 0 ] || continue
        [ -d "$1/$path" ] && [ ! -L "$1/$path" ] || rm -f "${1:?}/${path:?}"
    done
    printf '%s\n' "$listed" | sed -n 's:/[^/]*$::p' | sort -ur | while IFS= read -r folder; do
        while [ -n "$folder" ] && rmdir "${1:?}/${folder:?}" 2>/dev/null; do
            case $folder in */*) folder=${folder%/*} ;; *) folder= ;; esac
        done
    done
    rmdir "${1:?}" 2>/dev/null || true
}
# A version folder of Nebula taken away: by its own list, else (one installed before there was a list) by the list $2, and only
# when the program and the importer are in it. A folder that is neither stays as it is.
game_remove_version() {
    if [ -f "$1/nebula-files.txt" ]; then
        game_remove_listed "$1" "$1/nebula-files.txt"
    elif [ -f "$1/nebula" ] && [ -f "$1/nebula-import" ]; then
        game_remove_listed "$1" "$2"
    fi
}

# The files an import writes into a game folder (installer/native/ownership.cpp RemoveContent names the same). No other file in one
# is taken: the folder goes when it is empty.
game_drop() {
    rm -f "${1:?}/game.pak" "${1:?}/game.pak.rahash" "${1:?}/content.json" "${1:?}/.game.pak.importing" "${1:?}/.game.pak.importing.lock" 2>/dev/null || true
    rmdir "${1:?}" 2>/dev/null || true
}
# A game folder out of the way of a new one: its game files go; with anything else in it, it is renamed instead.
game_clear() {
    game_drop "$1"
    [ ! -e "$1" ] || mv "$1" "$1.kept-$(date +%Y%m%d-%H%M%S)"
}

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
    game_clear "$1/content" && mv "$1/content.old" "$1/content"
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
game_path() { printf '%s/%s' "$(cd "$(dirname "$1")" && pwd)" "$(basename "$1")"; }
game_remember() {
    disc=$(game_path "$2")
    if [ -d "$disc" ]; then size=folder; else size=$(wc -c < "$disc" | tr -d ' '); fi
    printf '%s\n%s\n' "$disc" "$size" > "$1/game-source.txt" 2>/dev/null || true
}

# content.new in the place of content, whole: what was there is content.old until the new one is in its place, and goes back when that
# fails. The new files are on the disk first.
game_place() {
    sync "$1/content.new/game.pak" 2>/dev/null || sync
    game_clear "$1/content.old" || return 1
    if [ -e "$1/content" ]; then
        mv "$1/content" "$1/content.old" || return 1
    fi
    if ! mv "$1/content.new" "$1/content"; then
        [ ! -e "$1/content.old" ] || mv "$1/content.old" "$1/content" || true
        return 1
    fi
    # What else lay in the game folder goes along to the new one.
    for left in "$1"/content.old/* "$1"/content.old/.[!.]* "$1"/content.old/..?*; do
        [ -e "$left" ] || [ -L "$left" ] || continue
        case ${left##*/} in game.pak | game.pak.rahash | content.json | .game.pak.importing | .game.pak.importing.lock) continue ;; esac
        [ -e "$1/content/${left##*/}" ] || mv "$left" "$1/content/" || true
    done
    game_drop "$1/content.old"
}

# Prepares the game in $1 from the disc image $2 with the importer $4, which gets the libraries $3. Sets game_why where it fails; the
# game that was there is then still there. Under the lock.
game_prepare() {
    game_clear "$1/content.new" || true
    if ! LD_LIBRARY_PATH="$3" "$4" import "$2" --output "$1/content.new" > "$1/import.log" 2>&1 || [ ! -f "$1/content.new/game.pak" ]; then
        game_clear "$1/content.new" || true
        game_why="The disc image could not be read (is it Super Mario Galaxy?). What the import wrote is in $1/import.log."
        return 1
    fi
    if ! game_place "$1"; then
        game_clear "$1/content.new" || true
        game_why="The prepared game could not be put in $1/content."
        return 1
    fi
    rm -f "$1/import.log"  # kept only when the import fails
    game_remember "$1" "$2"
}

# The saves, the settings and the mods' small files, copied to <data>/update-backup/<version>_<yyyyMMdd-HHmmss> before every update or
# going back: as the game's own update and Setup on Windows do (runtime/src/update/update.cpp keep_player_data). $1 the data folder,
# $2 the version that was there. The three newest copies stay; a copy with the same files as the one before it takes that one's place.
# Afterwards game_kept names the copy made (nothing: none was), game_copies the copies there.
game_copies_of() { ls -1dt "$1"/[0-9]*/ 2>/dev/null | sed -n 's:/$::; /\.partial$/!p'; }
game_keep_player_data() {
    game_kept=
    game_copies=
    case $2 in "" | .* | */*) return 0 ;; esac
    [ -d "$1" ] || return 0
    stamped=$1/update-backup/$2_$(date +%Y%m%d-%H%M%S)
    kept=$stamped
    again=2
    while [ -e "$kept" ]; do
        kept=$stamped-$again
        again=$((again + 1))
    done
    rm -rf "${1:?}"/update-backup/*.partial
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
    before=$(game_copies_of "$1/update-backup" | head -n 1)
    if [ "$copied" -le 0 ] || ! mv "$kept.partial" "$kept"; then
        rm -rf "${kept:?}.partial"
        [ "$copied" = 0 ] || printf '%s\n' "The saves and settings could not be copied aside; they are not touched by the update." >&2
        return 0
    fi
    sync "$kept" 2>/dev/null || true
    # Nothing changed since the copy before: this one takes its place, so that copies of one state push no others out.
    if [ -n "$before" ] && diff -r "$before" "$kept" >/dev/null 2>&1; then rm -rf "${before:?}"; fi
    game_copies_of "$1/update-backup" | sed -n '4,$p' | while IFS= read -r old; do rm -rf "${old:?}"; done
    game_kept=$kept
    game_copies=$(game_copies_of "$1/update-backup" | sed 's:.*/::' | tr '\n' ' ')
    return 0
}
