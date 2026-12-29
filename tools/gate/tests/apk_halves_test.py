#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""build_apk.ps1 -Only game|host: the two halves of an ABI are all its libraries, none twice.

The script's own Get-LibraryNames is run for each ABI, with and without mod support, and the script is started with the
argument sets that must be refused (-Only without -PartsOnly). Needs PowerShell; without it nothing is checked.
"""
import itertools
import pathlib
import re
import shutil
import subprocess
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
SCRIPT = TREE / "platform/android/build_apk.ps1"
failed = []


def check(held, what):
    if not held:
        failed.append(what)
        print("FAIL " + what)


def main():
    shell = shutil.which("pwsh") or shutil.which("powershell")
    if not shell:
        print("apk_halves_test: skipped (no PowerShell)")
        return 0
    text = SCRIPT.read_text(encoding="utf-8").replace("\r\n", "\n")
    function = re.search(r"(?ms)^function Get-LibraryNames\(.*?^}\n", text)
    check(function is not None, "build_apk.ps1 has Get-LibraryNames")
    if function:
        for abi, rows, no_mods in itertools.product(("arm64-v8a", "x86_64"), ("$true", "$false"), ("$true", "$false")):
            said = subprocess.run([shell, "-NoProfile", "-NonInteractive", "-Command",
                                   "$rowsModule = %s; $NoMods = %s\n%s\nforeach ($half in '', 'game', 'host') { (Get-LibraryNames %s $half) -join ' ' }"
                                   % (rows, no_mods, function.group(0), abi)], capture_output=True, text=True)
            lines = [line.split() for line in said.stdout.splitlines()]
            if len(lines) != 3:
                check(False, "Get-LibraryNames %s: %s" % (abi, said.stdout + said.stderr))
                continue
            whole, game, host = lines
            what = "%s, rows %s, no mods %s" % (abi, rows, no_mods)
            check(sorted(game + host) == sorted(whole) and len(set(whole)) == len(whole), "the halves are the whole, none twice: " + what)
            check("libsmg_game_plain.so" in game and "libmain.so" in host and all(n.startswith("libsmg_game") for n in game),
                  "the game modules are the game half: " + what)
    for extra, says in ((["-Only", "game"], "goes with -PartsOnly"), (["-Only", "both", "-PartsOnly", "x"], "both")):
        done = subprocess.run([shell, "-NoProfile", "-NonInteractive", "-ExecutionPolicy", "Bypass", "-File", str(SCRIPT),
                               "-Deps", "x", "-Work", "x", *extra], capture_output=True, text=True)
        said = " ".join((done.stdout + done.stderr).split())
        check(done.returncode != 0 and says in said, "refused: %s: %s" % (" ".join(extra), said[:300]))
    # A part is stripped here and each half says what it was made from, which the app's build asks of both.
    check("--strip-unneeded" in text and '"part-$Only.txt"' in text and "@('part-game.txt', 'part-host.txt')" in text,
          "stripped parts, and both halves' stamps asked for")
    print("apk_halves_test: %s" % ("%d failure(s)" % len(failed) if failed else "passed"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
