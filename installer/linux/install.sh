#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Installs Nebula, or updates an installed copy.
#
#   ./install.sh [--disc <image or folder>] [--portable <folder>] [--yes] [--allow-older] [--no-denoiser]
#                [--import-workers <number>]
#
# --disc      Your Super Mario Galaxy disc image (.iso, .rvz, .wbfs and others) or extracted game folder. Not
#             needed when updating an install that already has the game.
# --portable  Install into this folder. Saves and settings are kept in the folder.
#             Without --portable, Nebula installs to ~/.local/share/Nebula and adds a menu entry.
# --yes       Do not ask questions.
# --allow-older  Install over a newer Nebula without asking: the older one may not read what the newer one saved.
# --no-denoiser  Do not download the ray tracing denoiser, NVIDIA NRD. A first install downloads it otherwise, and by
#             downloading it you accept the NVIDIA RTX SDKs License. Without it, or without an internet connection,
#             Nebula is complete and offers the download when ray tracing is turned on.
# --import-workers  How many files of the disc are prepared at once, 1 to 64. Without it, NEBULA_IMPORT_WORKERS, else
#             every processor but one.
#
# Started in a terminal, it asks there. Started without one (a file manager, a launcher), it asks and answers in windows
# of the desktop (zenity or kdialog, and notify-send or xmessage for answers): whether to install for the account or as a
# portable folder, the disc image, and with zenity a window that shows how far the import is (closing it stops the
# import); with none of those it writes its answer to nebula-message.txt beside this file. It never ends without saying
# why. An install for the account adds "Uninstall Nebula" to the menu entry's actions.
set -eu

here=$(cd "$(dirname "$0")" && pwd)
support=$here/support
told=0

# Says `$2` where the person will see it: `$1` is "error" or "info". In a terminal: there. Else in a window of the desktop
# (zenity, then kdialog; then notify-send or xmessage); else in nebula-message.txt beside this file (or in the home folder).
# NEBULA_TERMINAL=1 says there is a terminal (the package's own test).
terminal() { [ -t 0 ] || [ -t 1 ] || [ -t 2 ] || [ -n "${NEBULA_TERMINAL:-}" ]; }
has_screen() { [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; }
has_window_tool() { has_screen && { command -v zenity >/dev/null 2>&1 || command -v kdialog >/dev/null 2>&1; }; }
tell() {
    told=1
    if terminal; then
        if [ "$1" = error ]; then printf '%s\n' "$2" >&2; else printf '%s\n' "$2"; fi
        return 0
    fi
    if has_screen; then
        if command -v zenity >/dev/null 2>&1; then
            status=0
            zenity "--$1" --no-markup --title=Nebula --text="$2" >/dev/null 2>&1 || status=$?
            if [ "$status" -gt 1 ]; then
                status=0
                zenity "--$1" --title=Nebula --text="$2" >/dev/null 2>&1 || status=$?
            fi
            [ "$status" -le 1 ] && return 0
        fi
        if command -v kdialog >/dev/null 2>&1; then
            if [ "$1" = error ]; then kind=--error; else kind=--msgbox; fi
            kdialog --title Nebula "$kind" "$2" >/dev/null 2>&1 && return 0
        fi
        if command -v notify-send >/dev/null 2>&1; then
            notify-send Nebula "$2" >/dev/null 2>&1 && return 0
        fi
        if command -v xmessage >/dev/null 2>&1; then
            xmessage -center "$2" >/dev/null 2>&1 && return 0
        fi
    fi
    file=$here/nebula-message.txt
    printf '%s\n' "$2" > "$file" 2>/dev/null || { file=${HOME:-/tmp}/nebula-message.txt; printf '%s\n' "$2" > "$file" 2>/dev/null || true; }
    return 0
}
# A note while something takes long, where a person without a terminal can see it (it does not wait for an answer).
announce() {
    if terminal; then printf '%s\n' "$1"; return 0; fi
    has_screen || return 0
    if command -v notify-send >/dev/null 2>&1; then notify-send Nebula "$1" >/dev/null 2>&1 || true
    elif command -v kdialog >/dev/null 2>&1; then kdialog --title Nebula --passivepopup "$1" 15 >/dev/null 2>&1 &
    elif command -v zenity >/dev/null 2>&1; then zenity --info --no-wrap --title=Nebula --text="$1" --timeout=15 >/dev/null 2>&1 &
    fi
    return 0
}
say() { printf '%s\n' "$*"; }
fail() { tell error "Nebula was not installed: $*"; exit 1; }
# A command that ended the script with no word of its own: the person is told it stopped.
trap 'code=$?; if [ "$code" != 0 ] && [ "$told" = 0 ]; then told=1; tell error "Nebula was not installed: the installer stopped with an error (code $code). Run ./install.sh in a terminal to see why."; fi' EXIT

[ -f "$support/VERSION" ] || fail "this is not the whole download: the folder support is missing beside install.sh. Unpack the archive again and run install.sh from the folder it made."
version=$(cat "$support/VERSION")
disc=
portable=
ask=0
windows=0
older=0
denoiser=1
if [ -t 0 ]; then
    ask=1
elif has_window_tool; then
    ask=1
    windows=1
fi
while [ $# -gt 0 ]; do
    case $1 in
        --disc) [ $# -ge 2 ] || fail "--disc needs a disc image or folder after it"; disc=$2; shift 2 ;;
        --portable) [ $# -ge 2 ] || fail "--portable needs a folder after it"; portable=$2; shift 2 ;;
        --yes) ask=0; shift ;;
        --allow-older) older=1; shift ;;
        --no-denoiser) denoiser=0; shift ;;
        --import-workers)
            [ $# -ge 2 ] || fail "--import-workers needs a number after it"
            case $2 in
                [1-9] | [1-5][0-9] | 6[0-4]) export NEBULA_IMPORT_WORKERS="$2" ;;
                *) fail "--import-workers takes a whole number from 1 to 64, not $2" ;;
            esac
            shift 2 ;;
        -h | --help) sed -n '4,20p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) fail "unknown option $1 (see ./install.sh --help)" ;;
    esac
done

# The package is built for one processor family (support/ARCH, x64 or arm64): the computer must be of it.
[ -f "$support/ARCH" ] || fail "this is not the whole download: support/ARCH is missing. Unpack the archive again and run install.sh from the folder it made."
arch=$(cat "$support/ARCH")
case $(uname -m) in
    x86_64 | amd64) machine=x64 ;;
    aarch64 | arm64) machine=arm64 ;;
    *) machine=$(uname -m) ;;
esac
[ "$arch" = "$machine" ] || fail "this download is for $arch computers and this computer is $machine. Download the Linux $machine package of Nebula instead."

# A file chooser when the desktop has one, else the terminal.
choose_disc() {
    if has_screen && command -v zenity >/dev/null 2>&1; then
        zenity --file-selection --title="Choose your Super Mario Galaxy disc image" 2>/dev/null || true
    elif has_screen && command -v kdialog >/dev/null 2>&1; then
        kdialog --getopenfilename "$HOME" "*.iso *.rvz *.wbfs *.ciso *.gcz *.wia|Disc images" 2>/dev/null || true
    elif [ -t 0 ]; then
        printf 'Path to your Super Mario Galaxy disc image (.iso, .rvz, .wbfs) or extracted game folder: ' >&2
        read -r answer
        printf '%s' "$answer"
    fi
}

# A yes or no, in a window or the terminal: $1 says why it is asked, $2 is the question. Anything but yes is no.
confirm() {
    if [ "$windows" = 1 ] && command -v zenity >/dev/null 2>&1; then
        status=0
        zenity --question --no-markup --default-cancel --title=Nebula --text="$1 $2" >/dev/null 2>&1 || status=$?
        if [ "$status" -gt 1 ]; then
            status=0
            zenity --question --title=Nebula --text="$1 $2" >/dev/null 2>&1 || status=$?
        fi
        [ "$status" = 0 ]
    elif [ "$windows" = 1 ] && command -v kdialog >/dev/null 2>&1; then
        kdialog --title Nebula --warningyesno "$1 $2" >/dev/null 2>&1
    else
        printf '%s\n%s [y/N]: ' "$1" "$2"
        read -r answer || return 1
        case $answer in [Yy] | [Yy][Ee][Ss]) return 0 ;; *) return 1 ;; esac
    fi
}
# Install for the account or portable, asked in a window (zenity, else kdialog). Prints install or portable; OK with
# nothing chosen is the recommended one; a closed window is an error.
choose_mode() {
    if command -v zenity >/dev/null 2>&1; then
        answer=$(zenity --list --radiolist --title=Nebula --text="How do you want to install Nebula?" --hide-header \
            --column=Choice --column=Key --column=Way --hide-column=2 --print-column=2 \
            TRUE install "Install for your account (recommended)" FALSE portable "Portable (choose a folder)" 2>/dev/null) || return 1
    else
        answer=$(kdialog --title Nebula --radiolist "How do you want to install Nebula?" \
            install "Install for your account (recommended)" on portable "Portable (choose a folder)" off 2>/dev/null) || return 1
    fi
    case $answer in
        portable*) echo portable ;;
        *) echo install ;;
    esac
}
# The folder a portable Nebula goes in, chosen in a window: its folder Nebula. Prints nothing when none was chosen.
choose_portable() {
    if command -v zenity >/dev/null 2>&1; then
        chosen=$(zenity --file-selection --directory --title="Choose where the portable Nebula folder goes" 2>/dev/null) || true
    else
        chosen=$(kdialog --title Nebula --getexistingdirectory "${HOME:-/}" 2>/dev/null) || true
    fi
    [ -z "$chosen" ] || printf '%s/Nebula' "${chosen%/}"
}
# How far the import is, for zenity --progress, read from its log ($1) while it runs (its process $2): the step's name
# ("# <text>") and the part done (0 to 99); 100 once it ended.
import_progress() {
    while kill -0 "$2" 2>/dev/null; do
        step=$(grep '^STEP ' "$1" 2>/dev/null | tail -n 1 | cut -d ' ' -f 3-) || true
        [ -z "$step" ] || printf '# %s\n' "$step"
        grep '^PROGRESS ' "$1" 2>/dev/null | tail -n 1 | awk '$3 > 0 { p = int($2 * 100 / $3); if (p > 99) p = 99; print p }' || true
        sleep 1
    done
    echo 100
}
# The importer: the disc image $1 into the folder $2. Without a terminal, a window shows how far it is (zenity's, else
# kdialog's driven through D-Bus by qdbus); its lines then go to <install folder>/import.log, and closing the window
# (Cancel in kdialog's) stops it: the end is then 2.
run_import() {
    if [ "$windows" = 1 ] && command -v zenity >/dev/null 2>&1; then
        LD_LIBRARY_PATH="$target${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$target/nebula-import" import "$1" --output "$2" > "$root/import.log" 2>&1 &
        worker=$!
        if ! import_progress "$root/import.log" "$worker" |
            zenity --progress --title=Nebula --text="Preparing the game from the disc image" --percentage=0 --auto-close 2>/dev/null; then
            kill "$worker" 2>/dev/null || true
            wait "$worker" 2>/dev/null || true
            return 2
        fi
        wait "$worker"
        return
    fi
    bus=
    dialog=
    if [ "$windows" = 1 ] && command -v kdialog >/dev/null 2>&1; then
        bus=$(command -v qdbus6 2>/dev/null || command -v qdbus 2>/dev/null || true)
        [ -z "$bus" ] || dialog=$(kdialog --title Nebula --progressbar "Preparing the game from the disc image" 100 2>/dev/null) || dialog=
    fi
    if [ -n "$dialog" ]; then
        service=${dialog%% *}
        object=${dialog#* }
        LD_LIBRARY_PATH="$target${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$target/nebula-import" import "$1" --output "$2" > "$root/import.log" 2>&1 &
        worker=$!
        stopped=0
        import_progress "$root/import.log" "$worker" | while read -r line; do
            case $line in
                "# "*) "$bus" "$service" "$object" setLabelText "${line#\# }" >/dev/null 2>&1 || true ;;
                *) "$bus" "$service" "$object" Set "" value "$line" >/dev/null 2>&1 || true ;;
            esac
            [ "$("$bus" "$service" "$object" wasCancelled 2>/dev/null)" != true ] || exit 3
        done || stopped=1
        "$bus" "$service" "$object" close >/dev/null 2>&1 || true
        if [ "$stopped" = 1 ]; then
            kill "$worker" 2>/dev/null || true
            wait "$worker" 2>/dev/null || true
            return 2
        fi
        wait "$worker"
        return
    fi
    LD_LIBRARY_PATH="$target${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}" "$target/nebula-import" import "$1" --output "$2"
}

# `$1` as one argument of a desktop entry's Exec (the Desktop Entry Specification, "The Exec key"): in double quotes, with ",
# `, $ and \ escaped by a backslash for the quoting, every backslash then doubled for the string the value is (so a backslash
# is four, a quote \\"), and % doubled (a field code otherwise).
desktop_quoted() {
    printf '"%s"' "$(printf '%s' "$1" | sed -e 's/\\/\\\\\\\\/g' -e 's/["`$]/\\\\&/g' -e 's/%/%%/g')"
}

# The ray tracing denoiser: NVIDIA's NRD in a library of its own, which this package cannot hold. It is downloaded into plugins/nrd
# beside the saves, where updates leave it. support/denoiser names it (installer/package-linux.sh): the archive's address, SHA-256
# and size, then a line a file with its name, SHA-256 and size, the library first. A package without that file has none.
denoiser_whole() {
    sed 1d "$support/denoiser" | while read -r name hash size; do
        [ "$(sha256sum "$1/$name" 2>/dev/null | cut -d ' ' -f 1)" = "$hash" ] || exit 1
    done
}
# Downloads it into the folder $1, whole or not at all; `reason` says why not. Three seconds for a connection, a minute in all.
denoiser_fetch() {
    work=$1/.download
    rm -rf "${work:?}"
    reason="$1 cannot be written"
    mkdir -p "$work/files" || return 1
    read -r url hash size < "$support/denoiser"
    status=0
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL --connect-timeout 3 --max-time 60 -o "$work/nrd.zip" "$url" 2>/dev/null || status=$?
        offline="6 7 28"
    elif command -v wget >/dev/null 2>&1; then
        wget -q --tries=1 --timeout=3 -O "$work/nrd.zip" "$url" 2>/dev/null || status=$?
        offline=4
    else
        reason="neither curl nor wget is installed"
        return 1
    fi
    if [ "$status" != 0 ]; then
        reason="the download failed"
        case " $offline " in *" $status "*) reason="there is no internet connection" ;; esac
        return 1
    fi
    reason="the download does not match its checksum"
    [ "$(sha256sum "$work/nrd.zip" | cut -d ' ' -f 1)" = "$hash" ] || return 1
    reason="unzip, bsdtar or python3 is needed to unpack it"
    unzip -q -o "$work/nrd.zip" -d "$work/files" >/dev/null 2>&1 || bsdtar -xf "$work/nrd.zip" -C "$work/files" 2>/dev/null ||
        python3 -I -m zipfile -e "$work/nrd.zip" "$work/files" >/dev/null 2>&1 || return 1
    reason="the download does not match its checksum"
    denoiser_whole "$work/files" || return 1
    # The library last: with it there, the rest is.
    reason="$1 cannot be written"
    for name in $(sed '1,2d' "$support/denoiser" | cut -d ' ' -f 1) $(sed -n 2p "$support/denoiser" | cut -d ' ' -f 1); do
        mv -f "$work/files/$name" "$1/$name" || return 1
    done
}
# Whether the person wants it, with NVIDIA's licence named: yes unless they say no. Nobody to ask: a first install has it, an update
# has it when the version before had it.
denoiser_wanted() {
    words="Nebula cleans ray traced light with NVIDIA NRD, a download of its own ($(sed -n 1p "$support/denoiser" | awk '{ printf "%.1f", $3 / 1048576 }') MB). By downloading, you accept the NVIDIA RTX SDKs License: https://github.com/NVIDIA-RTX/NRD/blob/v4.18.0/LICENSE.txt"
    if [ "$ask" = 0 ]; then
        [ -z "$previous" ] || [ -f "$1/$(sed -n 2p "$support/denoiser" | cut -d ' ' -f 1)" ] || return 1
        say "$words"
    elif [ "$windows" = 1 ] && command -v zenity >/dev/null 2>&1; then
        zenity --question --title=Nebula --text="$words" --ok-label=Download --cancel-label="Not now" >/dev/null 2>&1
    elif [ "$windows" = 1 ]; then
        kdialog --title Nebula --yes-label Download --no-label "Not now" --yesno "$words" >/dev/null 2>&1
    else
        printf '%s\nDownload it? [Y/n]: ' "$words"
        read -r answer || return 1
        case $answer in [Nn] | [Nn][Oo]) return 1 ;; esac
    fi
}

say "Nebula $version"
if [ -z "$portable" ] && [ "$ask" = 1 ] && [ "$windows" = 0 ]; then
    say ""
    say "How do you want to install Nebula?"
    say "  1) Install (recommended)"
    say "  2) Portable (choose a folder)"
    printf 'Choose 1 or 2 [1]: '
    read -r mode
    if [ "${mode:-1}" = 2 ]; then
        printf 'Folder for portable Nebula [%s]: ' "$PWD/Nebula"
        read -r portable
        [ -n "$portable" ] || portable=$PWD/Nebula
    fi
fi
if [ -z "$portable" ] && [ "$ask" = 1 ] && [ "$windows" = 1 ]; then
    mode=$(choose_mode) || fail "no choice was made. Run install.sh again and choose how to install Nebula."
    if [ "$mode" = portable ]; then
        portable=$(choose_portable)
        [ -n "$portable" ] || fail "no folder was chosen for portable Nebula. Run install.sh again and choose one."
    fi
fi

if [ -n "$portable" ]; then
    mkdir -p "$portable" || fail "the folder $portable cannot be made"
    root=$(cd "$portable" && pwd)
    # An existing install for this user is not a portable folder.
    if [ -f "$root/current.json" ] && [ ! -f "$root/portable.txt" ]; then
        fail "$root holds an installed Nebula, not a portable one: choose another folder"
    fi
    # Only into an empty folder or a portable Nebula: what an update or uninstall.sh later takes away is then what was put there.
    if [ ! -f "$root/portable.txt" ] && [ -n "$(ls -A "$root")" ]; then
        fail "$root is not empty and holds no portable Nebula: choose an empty folder, or a new one"
    fi
else
    root=${XDG_DATA_HOME:-$HOME/.local/share}/Nebula
    [ -f "$root/portable.txt" ] && fail "$root is a portable Nebula: give --portable $root to update it"
    mkdir -p "$root" || fail "the folder $root cannot be made"
fi

previous=
[ -f "$root/current.json" ] && previous=$(sed -n 's/.*"version": *"\([^"]*\)".*/\1/p' "$root/current.json")
# One program at a time prepares, replaces or updates the game here, and a replacement that ended half way is mended first (nebula-game.sh).
[ -f "$here/files/nebula-game.sh" ] || fail "this is not the whole download: files/nebula-game.sh is missing. Unpack the archive again and run install.sh from the folder it made."
. "$here/files/nebula-game.sh"
saved=$root
[ -z "$portable" ] || saved=$root/data
[ -n "$previous" ] || previous=$(game_installed_version "$root")
# An older version over a newer one may not read what the newer one saved: never without saying so.
if [ "$older" = 0 ] && [ -n "$previous" ] && game_newer "$previous" "$version"; then
    words="Nebula $previous is installed there, and this download is the older Nebula $version. The older version may not be able to read saves and settings made by the newer one. Nothing is deleted, and a copy of the saves and settings is kept in $saved/update-backup."
    [ "$ask" = 1 ] || fail "$words To install the older version all the same, run: ./install.sh --allow-older"
    confirm "$words" "Install the older Nebula $version?" || fail "you chose to keep Nebula $previous."
fi
if [ -n "$portable" ]; then
    # The list uninstall.sh goes by for the folder itself, written when Nebula takes it: data/ is Nebula's when nothing else than
    # Nebula's own was in the folder before.
    if [ ! -f "$root/nebula-files.txt" ]; then
        own_data=1
        for entry in "$root"/* "$root"/.[!.]*; do
            [ -e "$entry" ] || continue
            case ${entry##*/} in
                versions | current.json | current.json.new | nebula-launch | uninstall.sh | portable.txt | content | content.new | \
                    content.old | data | update-backup | game-source.txt | import.log | nebula-message.txt | .preparing) ;;
                *) own_data=0 ;;
            esac
        done
        printf 'current.json\nnebula-launch\nuninstall.sh\n' > "$root/nebula-files.txt"
        [ "$own_data" = 0 ] || printf 'data\n' >> "$root/nebula-files.txt"
    fi
    printf 'Portable Nebula. Saves and settings are in the data folder.\n' > "$root/portable.txt"
fi
game_lock "$root" || fail "Nebula is being installed in $root already, or its game files are being prepared there. Run install.sh again when that is done."
game_put_back "$root" || fail "the prepared game in $root/content.old could not be put back in $root/content"
have_game=0
[ -f "$root/content/game.pak" ] && have_game=1
# A game prepared by an older version, of another form than this one's importer writes: prepared again, from the disc image it was made
# from when that is where it was, as the game cannot read it.
if game_stale "$root" "$here/files"; then
    have_game=0
    [ -n "$disc" ] || disc=$(game_source "$root")
    say "This version of Nebula reads the game files in a newer form: they are prepared again from your disc image."
fi
if [ -z "$disc" ] && [ "$have_game" = 0 ]; then
    [ "$ask" = 1 ] || fail "give your disc image or extracted game folder with --disc (./install.sh --disc <file>), or run ./install.sh in a terminal to be asked"
    say ""
    say "Choose your Super Mario Galaxy disc image."
    disc=$(choose_disc)
    [ -n "$disc" ] || fail "no disc image was chosen. Run install.sh again and choose your Super Mario Galaxy disc image (.iso, .rvz or .wbfs)."
fi
if [ -n "$disc" ]; then
    [ -f "$disc" ] || [ -d "$disc" ] || fail "$disc is not a disc image or folder"
    disc=$(cd "$(dirname "$disc")" && pwd)/$(basename "$disc")
fi

# The saves and settings of the version that was there are copied aside, as the update in the game does.
game_kept=
[ -z "$previous" ] || game_keep_player_data "$saved" "$previous"

# Room on the drive first (C-32): the program's copy beside the one there, and with a disc the prepared game beside
# the one there (what the importer says it needs), with 256 MB to spare. df -P's fourth column is what an ordinary user
# may still write.
need_kb=$(( $(du -sk "$here/files" | cut -f1) + 262144 ))
if [ -n "$disc" ]; then
    room=$("$here/files/nebula-import" room) || fail "The importer in this package does not start; download it again."
    need_kb=$(( need_kb + room / 1024 ))
fi
free_kb=$(df -Pk "$root" 2>/dev/null | awk 'NR == 2 { print $4 }')
if [ -n "$free_kb" ] && [ "$free_kb" -lt "$need_kb" ]; then
    fail "$root has $(( free_kb / 1024 )) MB free; Nebula needs $(( need_kb / 1024 )) MB there. Free some room, or choose another folder, and run install.sh again."
fi

# The program: versions/<version>, the running one named by current.json. Its list of files is written with it: an update and
# uninstall.sh take away what it names and nothing else.
target=$root/versions/$version
game_list "$here/files" > "$root/.nebula-list"
for folder in "$target.new" "$target.old"; do
    [ ! -d "$folder" ] || game_remove_listed "$folder" "$root/.nebula-list"
done
mkdir -p "$target.new"
cp "$root/.nebula-list" "$target.new/nebula-files.txt"
cp -R "$here/files/." "$target.new/" || fail "the files could not be copied to $target"
if [ -d "$target" ]; then
    # The same version again: the one there is put aside whole, and what in it is not Nebula's goes into the new one.
    [ ! -e "$target.old" ] || fail "$target.old holds files that are not Nebula's: move it away and run install.sh again"
    mv "$target" "$target.old" || fail "the files could not be copied to $target"
fi
mv "$target.new" "$target" || { [ ! -d "$target.old" ] || mv "$target.old" "$target"; fail "the files could not be copied to $target"; }
if [ -d "$target.old" ]; then
    game_remove_version "$target.old" "$root/.nebula-list"
    if [ -d "$target.old" ]; then
        (cd "$target.old" && find . ! -type d | sed 's:^\./::') | while IFS= read -r left; do
            mkdir -p "$target/$(dirname "$left")"
            [ -e "$target/$left" ] || mv "$target.old/$left" "$target/$left"
        done
        find "$target.old" -depth -type d -exec rmdir {} + 2>/dev/null || true
    fi
fi
chmod 755 "$target/nebula" "$target/nebula-import"

# The game, cooked from the disc image (the Windows Setup's import).
if [ -n "$disc" ]; then
    say ""
    announce "Reading the disc image and preparing the game. This takes a few minutes. Nebula tells you when it is done."
    # Into content.new (the importer makes it and refuses one that is there), then in place of the game before, whole: a
    # failed import leaves the game that was there.
    game_clear "$root/content.new" || fail "$root/content.new could not be moved out of the way"
    status=0
    run_import "$disc" "$root/content.new" || status=$?
    if [ "$status" = 2 ] && [ "$windows" = 1 ]; then
        game_clear "$root/content.new" || true
        fail "the import was stopped when its window was closed. Run install.sh again to prepare the game."
    fi
    if [ "$status" != 0 ] || [ ! -f "$root/content.new/game.pak" ]; then
        game_clear "$root/content.new" || true
        if [ -f "$root/import.log" ]; then
            fail "the disc image could not be read (is it Super Mario Galaxy?). What the import wrote is in $root/import.log."
        fi
        fail "the disc image could not be read (is it Super Mario Galaxy?)"
    fi
    rm -f "$root/import.log"
    game_place "$root" || { game_clear "$root/content.new" || true; fail "the prepared game could not be put in $root/content"; }
    # The disc image the game was prepared from, with its size: an update whose game is of another form prepares it
    # again from it without a question (nebula-launch, the next install.sh).
    game_remember "$root" "$disc"
fi
[ -f "$root/content/game.pak" ] || fail "there is no game in $root/content"

# The files are on the disk before current.json names them, and it is replaced whole.
sync
current=$root/current.json.new
if [ -n "$previous" ] && [ "$previous" != "$version" ]; then
    printf '{\n  "version": "%s",\n  "previous": "%s"\n}\n' "$version" "$previous" > "$current"
else
    printf '{\n  "version": "%s",\n  "previous": null\n}\n' "$version" > "$current"
fi
for script in nebula-launch uninstall.sh; do  # one that runs is read on while it is replaced: never written over
    cp "$support/$script" "$root/$script.new" && chmod 755 "$root/$script.new" && mv -f "$root/$script.new" "$root/$script" || fail "$root/$script could not be replaced"
done
mv -f "$current" "$root/current.json" || fail "$root/current.json could not be written"

if [ -z "$portable" ]; then
    # The menu entry, the icon, .luma files and nebula:// links opening in Nebula, and nebula-launch on PATH.
    share=${XDG_DATA_HOME:-$HOME/.local/share}
    mkdir -p "$share/applications" "$share/mime/packages" "$share/icons/hicolor/256x256/apps" "$HOME/.local/bin"
    # The entry's Exec names the install folder's scripts, quoted by the Desktop Entry rules (desktop_quoted): any folder name
    # (a space, &, #, a quote, $, %, a backslash) starts the same scripts. Copied line by line: no sed replacement holds the path.
    # A % in the path is a field code to KDE's and GLib's launchers, %% too (they look for the program before they read it):
    # the entry names the link on PATH instead, which leads to the install, and has no Uninstall action.
    launch=$(desktop_quoted "$root/nebula-launch")
    case $root in *%*) launch=$(desktop_quoted "$HOME/.local/bin/nebula-launch") ;; esac
    while IFS= read -r line || [ -n "$line" ]; do
        case $line in
            Exec=nebula-launch*) printf 'Exec=%s%s\n' "$launch" "${line#Exec=nebula-launch}" ;;
            *) printf '%s\n' "$line" ;;
        esac
    done < "$support/dev.nebula.galaxy.desktop" > "$share/applications/dev.nebula.galaxy.desktop"
    # "Uninstall Nebula" among the menu entry's actions (uninstall.sh asks what to remove in a window).
    case $root in
        *%*) say "The menu entry has no Uninstall action: the folder's name holds a %, which app menus cannot start. To uninstall, run $root/uninstall.sh." ;;
        *) printf 'Actions=uninstall;\n\n[Desktop Action uninstall]\nName=Uninstall Nebula\nExec=%s\n' "$(desktop_quoted "$root/uninstall.sh")" \
            >> "$share/applications/dev.nebula.galaxy.desktop" ;;
    esac
    # The .luma type: a package with no mod support has no type file.
    [ ! -f "$support/dev.nebula.galaxy.xml" ] || cp "$support/dev.nebula.galaxy.xml" "$share/mime/packages/dev.nebula.galaxy.xml"
    cp "$support/dev.nebula.galaxy.png" "$share/icons/hicolor/256x256/apps/dev.nebula.galaxy.png"
    ln -sf "$root/nebula-launch" "$HOME/.local/bin/nebula-launch"
    command -v update-mime-database >/dev/null 2>&1 && update-mime-database "$share/mime" >/dev/null 2>&1 || true
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$share/applications" >/dev/null 2>&1 || true
    command -v gtk-update-icon-cache >/dev/null 2>&1 && gtk-update-icon-cache -q "$share/icons/hicolor" >/dev/null 2>&1 || true
fi

# Once the new one is in place, only the version that was there stays beside it (nebula-launch --rollback).
for old in "$root"/versions/*; do
    [ -d "$old" ] && [ "$old" != "$target" ] && [ "$old" != "$root/versions/$previous" ] || continue
    game_remove_version "$old" "$root/.nebula-list"
done
rm -f "${root:?}/.nebula-list"
game_unlock

# Nebula is installed; what follows does not change that.
plugin=$saved/plugins/nrd
without=
if [ "$denoiser" = 1 ] && [ -f "$support/denoiser" ] && ! denoiser_whole "$plugin" && denoiser_wanted "$plugin"; then
    if denoiser_fetch "$plugin"; then
        say "The ray tracing denoiser is installed."
    else
        without=" Skipped the ray tracing denoiser download ($reason). You can download it later when enabling Ray Tracing."
    fi
    rm -rf "${plugin:?}/.download"
    rmdir "$plugin" "$saved/plugins" 2>/dev/null || true
fi

say ""
copy=
[ -z "$game_kept" ] || copy=" A copy of the saves and settings from before is in $game_kept."
if [ -n "$portable" ]; then
    tell info "Portable Nebula $version is ready. To play, run: $root/nebula-launch$without$copy"
else
    tell info "Nebula $version is installed. Start it from your app menu (Nebula), or run: nebula-launch$without$copy"
fi
