#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""A finished file is put in place by one function, runtime/include/galaxy/atomic_file.h's move_path (ctest galaxy_file_moves_check).

Windows refuses to move a file that another program has open, or a folder with such a file in it, and a virus scanner opens a
file as soon as it is written. A single try then loses what was just made: a picture of a texture pack, an installed mod, an
imported save. move_path waits a moment and tries again.

The product's sources are read (as check_path_text.py reads them). A move that may stay a single try is listed in ALLOWED with why.
"""
import argparse
import pathlib
import re
import sys

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
from check_path_text import BYTES_ONLY, FOLDERS, SUFFIXES, TESTS, code_of  # noqa: E402

HOME = "runtime/src/atomic_file.cpp"
CALL = re.compile(r"\b(fs|filesystem)::rename\s*\(|\bMoveFile(Ex)?[AW]?\s*\(")
# (file, a piece of the line, why it may stay)
ALLOWED = (
    ("runtime/src/dolphin_pack.cpp", "fs::rename(making, to, said)", "inside io::patiently"),
    ("runtime/include/galaxy/ui/settings_journal.h", "rename(staged, file, error)", "tries again by itself"),
    ("runtime/src/luma_mods.cpp", "rename(path, bad, error)", "an unreadable record: replaced when it cannot be kept aside"),
    ("runtime/src/runtime_settings.cpp", "rename(path, aside, error)", "an unreadable settings file: said in the log, looked at again at the next start"),
    ("runtime/src/mii_import.cpp", "rename(same_file, name_of(last + 1u), error)", "a picture's number: it stays under the old one"),
    ("runtime/src/mods.cpp", "rename(entry.path(), named, error)", "a mod's folder takes its id as name at this start or a later one"),
    ("runtime/src/mod_log.cpp", "rename(temp, path, error)", "what the validator said, kept: said again at the next start"),
    ("runtime/src/mod_plugins.cpp", "rename(request, mark, error)", "a reload's request is looked at again"),
    ("runtime/src/mod_plugins.cpp", "rename(part, file, error)", "a reload's answer, on the game's thread: the tool waits for it by time"),
    ("runtime/src/render/texture_pack.cpp", "rename(partial, path, error)", "a texture dump's picture, made again when it is met again"),
    ("runtime/src/update/update.cpp", "fs::rename(", "the versions' folders, which only Linux has"),
    ("runtime/src/vendor_download.cpp", "rename(unpacked, target, error)", "a download's part, asked for again"),
    ("runtime/src/render/os_hdr.cpp", "MoveFileExW(part.c_str(), file.c_str()", "inside io::patiently"),
    ("native/host/host_main.cpp", '"previous.log"', "a log kept aside"),
    ("platform/sdl/host_window_sdl.cpp", '"game.previous.log"', "a log kept aside"),
)


def findings(root):
    out = []
    read = 0
    for folder in FOLDERS:
        for file in sorted((root / folder).rglob("*")):
            name = file.relative_to(root).as_posix()
            if file.suffix not in SUFFIXES or name == HOME or BYTES_ONLY.search(name) or TESTS.search(name):
                continue
            read += 1
            for number, line in enumerate(file.read_text(encoding="utf-8", errors="replace").splitlines(), 1):
                if CALL.search(code_of(line)) and not any(name == at and piece in line for at, piece, _ in ALLOWED):
                    out.append(f"{name}:{number}: {line.strip()}")
    return read, out


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--root", type=pathlib.Path, default=pathlib.Path(__file__).resolve().parents[1])
    read, found = findings(parser.parse_args(argv).root.resolve())
    if read == 0:
        print("no source read")
        return 1
    for line in found:
        print(line)
    if found:
        print(f"{len(found)} move(s) that give up at the first refusal: use galaxy::io::move_path")
        return 1
    print(f"file moves: {read} files, every finished file is put in place by atomic_file.h's move_path")
    return 0


if __name__ == "__main__":
    sys.exit(main())
