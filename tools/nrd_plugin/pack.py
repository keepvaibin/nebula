#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The denoiser plug-in's archives, and the table of them the game and its installers read.

    pack.py zip SYSTEM FOLDER OUT     OUT/nebula-nrd-SYSTEM.zip from a build's installed FOLDER (SYSTEM: win64, linux64, macos)
    pack.py table ARCHIVES TAG        writes the table from the three archives: they lie at the release TAG
    pack.py check ARCHIVES            the archives in ARCHIVES (all, or some) are the ones the table names
    pack.py rows ARCHIVES             prints each archive's size and SHA-256
    pack.py list SYSTEM               prints what the table says of one, for installer/linux/install.sh: the archive's address,
                                      SHA-256 and size, then a line a file with its name, SHA-256 and size, the library first
    pack.py selftest                  each check refuses its planted fault

The same files give the same archive, byte for byte: fixed order, times and rights. The table is
runtime/include/galaxy/nrd_packages.h. An archive goes to the release by hand, never from here.
"""
import hashlib
import io
import os
import pathlib
import re
import sys
import zipfile

ROOT = pathlib.Path(__file__).resolve().parent.parent.parent
TABLE = ROOT / "runtime/include/galaxy/nrd_packages.h"
ADDRESS = "https://github.com/keepvaibin/nebula/releases/download"
SYSTEMS = (("win64", "kNrdWin64", "nebula_nrd.dll"), ("linux64", "kNrdLinux64", "libnebula_nrd.so"),
           ("macos", "kNrdMacos", "libnebula_nrd.dylib"))
TEXTS = ("NRD-LICENSE.txt", "NOTICE-NVIDIA.txt")
SENTENCE = b"This software contains source code provided by NVIDIA Corporation."
NEWEST_GLIBC = 39  # what the Linux game itself asks for (its release is built on Ubuntu 24.04)


class Wrong(Exception):
    pass


def archive_name(system):
    return "nebula-nrd-%s.zip" % system


def check_files(system, files):
    """`files`: name -> bytes, as they go into the archive."""
    library = dict((s, l) for s, _, l in SYSTEMS)[system]
    if sorted(files) != sorted((library,) + TEXTS):
        raise Wrong("%s: it holds %s, not the library and its two texts" % (system, ", ".join(sorted(files)) or "nothing"))
    data = files[library]
    kind = {"win64": data[:2] == b"MZ", "linux64": data[:5] == b"\x7fELF\x02", "macos": data[:4] == b"\xca\xfe\xba\xbe"}[system]
    if not kind:
        raise Wrong("%s: %s is no library of that system (macOS: one for both processors)" % (system, library))
    if SENTENCE not in files["NOTICE-NVIDIA.txt"]:
        raise Wrong("%s: NOTICE-NVIDIA.txt lacks NVIDIA's sentence" % system)
    if b"NVIDIA RTX SDKs LICENSE" not in files["NRD-LICENSE.txt"]:
        raise Wrong("%s: NRD-LICENSE.txt is not NVIDIA's licence" % system)
    if system == "linux64":
        newest = max((int(n) for n in re.findall(rb"GLIBC_2\.(\d+)", data)), default=0)
        if newest > NEWEST_GLIBC:
            raise Wrong("linux64: the library asks for glibc 2.%d, past the game's own 2.%d" % (newest, NEWEST_GLIBC))


def zipped(system, files):
    check_files(system, files)
    library = dict((s, l) for s, _, l in SYSTEMS)[system]
    out = io.BytesIO()
    with zipfile.ZipFile(out, "w", zipfile.ZIP_DEFLATED, compresslevel=9) as archive:
        for name in (library,) + TEXTS:
            entry = zipfile.ZipInfo(name, (1980, 1, 1, 0, 0, 0))
            entry.create_system = 3
            entry.external_attr = 0o100644 << 16
            entry.compress_type = zipfile.ZIP_DEFLATED
            archive.writestr(entry, files[name])
    return out.getvalue()


def read_archive(system, data):
    with zipfile.ZipFile(io.BytesIO(data)) as archive:
        files = {entry.filename: archive.read(entry) for entry in archive.infolist()}
        rows = [(entry.filename, hashlib.sha256(files[entry.filename]).hexdigest(), entry.file_size, entry.compress_size)
                for entry in archive.infolist()]
    check_files(system, files)
    return rows


def table_text(archives, tag):
    """`archives`: system -> bytes."""
    lines = ["// SPDX-FileCopyrightText: 2026 keepvaibin",
             "// SPDX-License-Identifier: GPL-3.0-only",
             "// The denoiser plug-in's archives (tools/nrd_plugin), written by its pack.py: where each lies, its size and SHA-256, and those",
             "// of the files in it. The game (vendor_download.cpp) and Nebula Setup read it; neither takes a file that differs.",
             "#pragma once",
             "",
             "#include <cstdint>",
             "",
             "namespace galaxy {",
             "",
             "struct NrdFile {",
             "    const char* name;",
             "    const char* sha256;",
             "    std::uint64_t size;",
             "    std::uint64_t packed;  // its bytes in the archive",
             "};",
             "struct NrdPackage {",
             "    const char* url;",
             "    const char* sha256;",
             "    std::uint64_t size;",
             "    NrdFile files[3];  // the library, NVIDIA's licence, our notice",
             "};",
             ""]
    for system, name, _ in SYSTEMS:
        data = archives[system]
        lines.append("inline constexpr NrdPackage %s = {" % name)
        lines.append('    "%s/%s/%s",' % (ADDRESS, tag, archive_name(system)))
        lines.append('    "%s", %du,' % (hashlib.sha256(data).hexdigest(), len(data)))
        rows = ['{"%s", "%s", %du, %du}' % row for row in read_archive(system, data)]
        lines.append("    {" + ",\n     ".join(rows) + "}};")
    lines += ["", "}  // namespace galaxy", ""]
    return "\n".join(lines)


def read_archives(folder):
    out = {}
    for system, _, _ in SYSTEMS:
        path = pathlib.Path(folder) / archive_name(system)
        if path.is_file():
            out[system] = path.read_bytes()
    if not out:
        raise Wrong("no archive of the plug-in in %s" % folder)
    return out


def check(archives, table):
    for system, data in archives.items():
        rows = read_archive(system, data)
        row = re.search(r'/%s",\s*"([0-9a-f]{64})", (\d+)u' % re.escape(archive_name(system)), table)
        if row is None:
            raise Wrong("the table names no %s" % archive_name(system))
        if (hashlib.sha256(data).hexdigest(), len(data)) != (row[1], int(row[2])):
            same = all(digest in table for _, digest, _, _ in rows)
            raise Wrong("%s is not the archive the table names%s" % (archive_name(system), ", though its files are (another zlib packed them)" if same else ""))


def listed(system, table):
    entry = re.search(r"%s = \{(.*?)\}\}\};" % dict((s, n) for s, n, _ in SYSTEMS)[system], table, re.S)
    found = entry and re.search(r'"(https://[^"]+)",\s*"([0-9a-f]{64})", (\d+)u', entry.group(1))
    files = re.findall(r'\{"([^"]+)", "([0-9a-f]{64})", (\d+)u, \d+u\}?', entry.group(1)) if entry else []
    if not found or len(files) != 3 or files[0][0] != dict((s, l) for s, _, l in SYSTEMS)[system]:
        raise Wrong("the table does not name %s" % archive_name(system))
    return "".join("%s %s %s\n" % row for row in [found.groups()] + files)


def selftest():
    def files(system, **changed):
        library = dict((s, l) for s, _, l in SYSTEMS)[system]
        head = {"win64": b"MZ", "linux64": b"\x7fELF\x02 GLIBC_2.38", "macos": b"\xca\xfe\xba\xbe"}[system]
        out = {library: head + b" library " * 100, "NRD-LICENSE.txt": b"NVIDIA RTX SDKs LICENSE", "NOTICE-NVIDIA.txt": SENTENCE}
        for name, value in changed.items():
            out[{"library": library, "licence": "NRD-LICENSE.txt", "notice": "NOTICE-NVIDIA.txt", "extra": "NRD.hlsli"}[name]] = value
        return {name: value for name, value in out.items() if value is not None}

    good = {system: zipped(system, files(system)) for system, _, _ in SYSTEMS}
    if good != {system: zipped(system, files(system)) for system, _, _ in SYSTEMS}:
        raise Wrong("the same files gave two archives")
    table = table_text(good, "v0.0.0")
    check(good, table)
    faults = [("a file of NVIDIA's source", lambda: zipped("win64", files("win64", extra=b"x"))),
              ("no licence", lambda: zipped("win64", files("win64", licence=None))),
              ("another licence", lambda: zipped("macos", files("macos", licence=b"MIT"))),
              ("a notice without the sentence", lambda: zipped("linux64", files("linux64", notice=b"none"))),
              ("a library for one processor", lambda: zipped("macos", files("macos", library=b"\xcf\xfa\xed\xfe"))),
              ("a newer glibc", lambda: zipped("linux64", files("linux64", library=b"\x7fELF\x02 GLIBC_2.43"))),
              ("another build's archive", lambda: check({"win64": zipped("win64", files("win64", library=b"MZ other"))}, table)),
              ("a list of an archive the table does not have", lambda: listed("linux64", table.replace("kNrdLinux64", "kNrdOther"))),
              ("a table without the archive", lambda: check(good, table.replace("nebula-nrd-macos", "nebula-nrd-other")))]
    for name, plant in faults:
        try:
            plant()
        except Wrong:
            continue
        raise Wrong("the fault was not refused: %s" % name)
    print("right: %d planted faults refused" % len(faults))


def main(argv):
    try:
        if argv[:1] == ["zip"] and len(argv) == 4 and argv[1] in [s for s, _, _ in SYSTEMS]:
            folder = pathlib.Path(argv[2])
            data = zipped(argv[1], {path.name: path.read_bytes() for path in folder.iterdir() if path.is_file()})
            os.makedirs(argv[3], exist_ok=True)
            (pathlib.Path(argv[3]) / archive_name(argv[1])).write_bytes(data)
            print("%s  %d bytes  %s" % (archive_name(argv[1]), len(data), hashlib.sha256(data).hexdigest()))
        elif argv[:1] == ["table"] and len(argv) == 3:
            archives = read_archives(argv[1])
            if len(archives) != len(SYSTEMS):
                raise Wrong("the table needs all three archives in %s" % argv[1])
            TABLE.write_bytes(table_text(archives, argv[2]).encode())
        elif argv[:1] == ["check"] and len(argv) == 2:
            check(read_archives(argv[1]), TABLE.read_text(encoding="utf-8"))
            print("right: the archives are the ones the table names")
        elif argv[:1] == ["rows"] and len(argv) == 2:
            for system, data in read_archives(argv[1]).items():
                print("%s  %d bytes  %s" % (archive_name(system), len(data), hashlib.sha256(data).hexdigest()))
        elif argv[:1] == ["list"] and len(argv) == 2 and argv[1] in [s for s, _, _ in SYSTEMS]:
            sys.stdout.buffer.write(listed(argv[1], TABLE.read_text(encoding="utf-8")).encode())
        elif argv == ["selftest"]:
            selftest()
        else:
            print(__doc__, file=sys.stderr)
            return 2
    except (Wrong, zipfile.BadZipFile, OSError) as error:
        print("WRONG: %s" % error, file=sys.stderr)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
