#!/bin/sh
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
# Removes Nebula from this folder. Saves, settings, mods and the prepared game stay unless --all is given.
# Started with no terminal and a screen (the menu entry's "Uninstall Nebula"), it asks in a window (zenity or kdialog)
# whether to keep them; closing the window removes nothing.
#
#   ./uninstall.sh [--all]
set -eu
# Says `$1` where the person will see it: in a terminal, there; else in a window of the desktop (zenity, kdialog, then
# notify-send); else in nebula-message.txt in the home folder (this folder may go). NEBULA_TERMINAL=1: a terminal (the tests).
say() {
    if [ -t 0 ] || [ -t 1 ] || [ -t 2 ] || [ -n "${NEBULA_TERMINAL:-}" ]; then printf '%s\n' "$1"; return 0; fi
    if [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
        if command -v zenity >/dev/null 2>&1 && zenity --info --no-markup --title=Nebula --text="$1" >/dev/null 2>&1; then return 0; fi
        if command -v kdialog >/dev/null 2>&1 && kdialog --title Nebula --msgbox "$1" >/dev/null 2>&1; then return 0; fi
        if command -v notify-send >/dev/null 2>&1 && notify-send Nebula "$1" >/dev/null 2>&1; then return 0; fi
    fi
    printf '%s\n' "$1" > "${HOME:-/tmp}/nebula-message.txt" 2>/dev/null || true
}
root=$(cd "$(dirname "$(readlink -f "$0" 2>/dev/null || printf '%s' "$0")")" && pwd)
all=0
[ "${1:-}" = "--all" ] && all=1
if [ "$all" = 0 ] && ! { [ -t 0 ] || [ -t 1 ] || [ -t 2 ] || [ -n "${NEBULA_TERMINAL:-}" ]; } && [ -n "${DISPLAY:-}${WAYLAND_DISPLAY:-}" ]; then
    asked=1
    if command -v zenity >/dev/null 2>&1; then
        answer=$(zenity --list --radiolist --title=Nebula --text="Remove Nebula from $root?" --hide-header \
            --column=Choice --column=Key --column=What --hide-column=2 --print-column=2 \
            TRUE keep "Remove Nebula; keep my saves, settings, mods and game files" FALSE all "Remove Nebula and my saves, settings, mods and game files" \
            2>/dev/null) || asked=0
    elif command -v kdialog >/dev/null 2>&1; then
        answer=$(kdialog --title Nebula --radiolist "Remove Nebula from $root?" \
            keep "Remove Nebula; keep my saves, settings, mods and game files" on all "Remove Nebula and my saves, settings, mods and game files" off \
            2>/dev/null) || asked=0
    else
        answer=keep
    fi
    if [ "$asked" = 0 ]; then
        say "Nothing was removed."
        exit 1
    fi
    case $answer in all*) all=1 ;; esac
fi
# An install for the account: its folder is Nebula's data folder (logs, crash reports, the shader cache, the settings files
# the game writes), so --all takes it whole, as Setup does on Windows; only that folder, never one this script was copied to.
account=0
if [ ! -f "$root/portable.txt" ] && [ -d "${XDG_DATA_HOME:-$HOME/.local/share}/Nebula" ] &&
    [ "$root" = "$(cd "${XDG_DATA_HOME:-$HOME/.local/share}/Nebula" && pwd)" ]; then
    account=1
fi
rm -rf "$root/versions" "$root/current.json" "$root/nebula-launch"
if [ ! -f "$root/portable.txt" ]; then
    share=${XDG_DATA_HOME:-$HOME/.local/share}
    rm -f "$share/applications/dev.nebula.galaxy.desktop" "$share/mime/packages/dev.nebula.galaxy.xml" \
        "$share/icons/hicolor/256x256/apps/dev.nebula.galaxy.png"
    [ -L "$HOME/.local/bin/nebula-launch" ] && rm -f "$HOME/.local/bin/nebula-launch"
    command -v update-mime-database >/dev/null 2>&1 && update-mime-database "$share/mime" >/dev/null 2>&1 || true
    command -v update-desktop-database >/dev/null 2>&1 && update-desktop-database "$share/applications" >/dev/null 2>&1 || true
fi
if [ "$all" = 1 ]; then
    rm -rf "$root/content" "$root/saves" "$root/settings" "$root/mods" "$root/data" "$root/portable.txt" \
        "$root/content.new" "$root/content.old" "$root/.preparing" "$root/update-backup" "$root/game-source.txt" "$root/import.log" "$root/nebula-message.txt"
    [ "$account" = 0 ] || rm -rf "$root"
    say "Nebula and its saves, settings, mods and game files were removed."
else
    say "Nebula was removed. Your saves, settings, mods and game files are still in $root."
fi
rm -f "$root/uninstall.sh"
rmdir "$root" 2>/dev/null || true
