#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""A path becomes text in one place, runtime/include/galaxy/path_text.h (ctest galaxy_path_text_check).

On Windows std::filesystem::path::string() throws on a name the system's code page cannot hold, and u8string() throws on one
with half a surrogate pair. Both happen with players' files, and nothing catches them in a walk over a mods folder: one such file
ended the whole list of mods, and every texture pack was left out. path_text and generic_path_text take any name.

The product's sources are read (runtime, native, platform; not tests, and not what only Linux, Android or Apple builds, where a
path is bytes). A conversion that is not a player's file is listed in ALLOWED with why.
"""
import argparse
import pathlib
import re
import sys

FOLDERS = ("runtime/include", "runtime/src", "native", "platform")
SUFFIXES = {".h", ".hpp", ".cpp", ".cc", ".inl"}
HOME = "runtime/include/galaxy/path_text.h"
BYTES_ONLY = re.compile(r"^platform/(apple|ios|macos|linux|android)/|_(linux|macos|apple|android|posix)\.(cpp|h)$")
TESTS = re.compile(r"(^|/)tests?/|_tests?\.(cpp|h)$|/test_[^/]*\.(cpp|h)$")
CALL = re.compile(r"\.\s*(generic_)?u8string\s*\(\s*\)"
                  r"|\b(path|filename|stem|extension|parent_path|root_name|lexically_relative|lexically_normal|absolute|relative)\s*\([^()]*\)\s*\.\s*(generic_)?string\s*\(\s*\)"
                  r"|\b\w*(folder|path|dir|directory)_?\s*\.\s*(generic_)?string\s*\(\s*\)")
# (file, a piece of the line, why it may stay)
ALLOWED = (
    ("runtime/include/galaxy/frame_timeline.h", "path.generic_u8string()", "the timeline's own file, named by --timeline or Nebula"),
    ("runtime/include/galaxy/frame_timeline.h", "it->path().filename().string()", "the timeline's own folder"),
    ("runtime/include/galaxy/ui/settings_journal.h", "path.generic_u8string()", "Nebula's own settings files"),
    ("runtime/src/achievements.cpp", "filename().string()", "Nebula's own file: achievements.tsv"),
    ("runtime/src/save_files.cpp", "filename().string()", "Nebula's own files: the saves"),
    ("runtime/src/stats.cpp", "file.filename().string()", "Nebula's own file: the statistics"),
    ("runtime/src/crash_report.cpp", "file.filename().u8string()", "inside a try whose catch leaves the name out"),
    ("runtime/src/diag_report.cpp", "folder.u8string()", "Nebula's own folders"),
    ("runtime/src/diag_report.cpp", "file.u8string()", "the key tool's own file"),
    ("runtime/src/game_module.cpp", "path.u8string()", "the game module's name"),
    ("runtime/src/render/screenshot.cpp", "file.filename().u8string()", "Nebula's own file: the screenshot"),
    ("runtime/src/render/rt/rt_nrd_library.cpp", "folder.string().c_str()", "to be path_text: a message with Nebula's own folder"),
    ("native/host/host_main.cpp", "path.u8string()", "to be path_text: the host's own files and arguments"),
    ("native/host/host_main.cpp", "dlopen(path.string().c_str()", "not built on Windows"),
    ("native/host/host_main.cpp", "entry.path().filename().string()", "not built on Windows"),
    ("native/host/host_main.cpp", 'filename().string().rfind("reload-", 0)', "Dev Mode's own cooked folder"),
)


def code_of(line):
    """The line without its comment: a call named in one is no call."""
    return line.split("//", 1)[0]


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
    root = parser.parse_args(argv).root.resolve()
    read, found = findings(root)
    if read == 0:
        print(f"no source read under {root}")
        return 1
    for line in found:
        print(line)
    if found:
        print(f"{len(found)} conversion(s) that throw on a player's file name: use galaxy::path_text or generic_path_text")
        return 1
    print(f"path text: {read} files, every conversion of a player's file name is path_text.h's")
    return 0


if __name__ == "__main__":
    sys.exit(main())
