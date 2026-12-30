"""release_check_test.py: tools/release_check.ps1 on release folders made here (D-12). Windows only.

A Linux package's .tar.gz is read as its entries (names, long names, contents, a zip inside), an AppImage as the files of
its file system (7-Zip), and each package manifest against its package; an archive nothing reads, a tar that does not
read, a planted user path in either package, a private term in an entry's name and a manifest that names another size,
hash or asset each fail. A Setup in the release folder (an .exe with a PAYLOAD resource, made here from a copy of
whoami.exe without its signature) is an installer whether or not -Installer names it: an e-mail planted in a payload
entry is found, an e-mail-like text in the payload's compressed bytes is not, and named by -Installer too it is checked
once. Runs with USERPROFILE at a scratch folder holding made-up private terms and no release key, and
with -SkipDefender -SkipSource. No build, no network.

    python -X utf8 -I tools/gate/tests/release_check_test.py
"""
import base64
import ctypes
import gzip
import hashlib
import io
import os
import pathlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
import struct
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parents[1] / "release_check.ps1"
SEVEN_ZIP = pathlib.Path(os.environ.get("ProgramFiles", "C:/Program Files")) / "7-Zip" / "7z.exe"
# Written in two parts so this file holds no user path of its own (the tracked-file scan reads it).
PLANTED = "/ho" + "me/someone/build"
TERM = "zqplantedterm"
# A program stub and a squashfs file system (gzip) whose usr/share/note.txt ends with "built in " + PLANTED: compressed, so
# it shows only when the file system is unpacked (made with mksquashfs; the stub is an ELF header, no program).
APPIMAGE = base64.b64decode("".join((
    "f0VMRgIBAQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAGhzcXMFAAAAAAAAAAAAAgABAAAA"
    "AQARAMAAAQAEAAAAgAAAAAAAAAC/AQAAAAAAALcBAAAAAAAA///////////1AAAAAAAAADQBAAAAAAAAiQEAAAAAAACpAQAAAAAAAHja7csxbgIx"
    "EEDRfk8xUQoaJOdKS5hkLbF2hI3E8Qlcg9f84kvv86OcaitjW/JeZ3wta1xqy+g/MbeMv2v/va77YUTrM8fxNce6Z+T6vcWsexIEQRAEQRAEQRAE"
    "QRAEQRAEQRAEQRAEQRAEQRAEQRAEQRAEQRAEQRAEQRBvKU63eplRW5St71nGf3rL8tzn5QEWT2JyPQB42mNiWMLIAAVwBhQIAjETkjwLmtxWK5Ce"
    "t3B5ZijNBMTyUBpZnglJnQwQsqLJsyLJazCYMrABaQDu7gYFQwB42mNggAAWIFYAYiYGdoa8/JJUvZKKEqgUAzMQOwAxI1BVcUZiUSojVAJGMzGw"
    "MjgWFASV5iUAxRiB/NLiIgBxUwnqDgB42ktggICpUBoACrgA9nkBAAAAAAAAFgB42mNggIAEKO0ApRWgdAOUBgAYKAFBkQEAAAAAAAAEgAAAAACx"
    "AQAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
    "AAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA="
)))
failures = []


# What only a program built with the tracer's shaders holds (runtime/src/render/rt/rt_shaders.cpp).
TRACER = "[dev-shaders] dev/rt_shaders.bin refused"


def check(ok, what):
    if not ok:
        failures.append(what)


def tar_gz(path, files, long_names=()):
    with tarfile.open(path, "w:gz", format=tarfile.GNU_FORMAT) as archive:
        for name, data in list(files.items()) + list(long_names):
            info = tarfile.TarInfo(name)
            info.size = len(data)
            archive.addfile(info, io.BytesIO(data))


def manifest(package, version="2.0.0", size=None, digest=None, asset=None):
    data = package.read_bytes()
    lines = ["version=" + version, "asset=" + (asset or package.name), "size=%d" % (len(data) if size is None else size),
             "sha256=" + (digest or hashlib.sha256(data).hexdigest())]
    (package.parent / (package.name + ".manifest")).write_text("\n".join(lines) + "\n", encoding="ascii", newline="\n")


def run(folder, profile, installers=(), more_args=()):
    # PowerShell keeps a cache under the profile's AppData; without that folder it writes it into the folder it runs in.
    (profile / "AppData" / "Local").mkdir(parents=True, exist_ok=True)
    env = dict(os.environ, USERPROFILE=str(profile))
    more = ["-Installer", ",".join(str(folder / name) for name in installers)] if installers else []
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TOOL), "-Path", str(folder),
                           "-SkipDefender", "-SkipSource"] + more + list(more_args), capture_output=True, text=True, env=env)
    return done.returncode, done.stdout + done.stderr


def notes_case(what, text, expect_ok, words=()):
    """The check on a release's notes alone (-ReleaseNotes, no packages)."""
    with tempfile.TemporaryDirectory(prefix="release-check-notes-") as folder:
        page = pathlib.Path(folder) / "2.0.0.md"
        page.write_text(text, encoding="utf-8", newline="\n")
        done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TOOL),
                               "-ReleaseNotes", str(page)], capture_output=True, text=True, cwd=folder)
        out = done.stdout + done.stderr
        ok = done.returncode == 0 if expect_ok else done.returncode == 1 and all(word in out for word in words)
        if not ok:
            failures.append("%s (exit %d): %s" % (what, done.returncode, out.strip().replace("\n", " | ")[:600]))


SUPPORT = "Nebula will always be free. If you'd like to support keepvaibin, you can do so at https://keepvaibin.com/donate"
SUMMARY = "<!-- nebula-summary -->\n* The update notice scrolls.\n\n" + SUPPORT + "\n<!-- /nebula-summary -->\n\n"
NOTES = SUMMARY + """## Downloads

| Preset | Average FPS | 1% low |
|---|---|---|
| Ultra | 90 | 60 |

A note about frame generation.
"""


def case(what, build, expect_ok, words=(), installers=(), once=None, terms=True, more=(), key=False):
    root = pathlib.Path(tempfile.mkdtemp(prefix="release-check-"))
    try:
        profile = root / "profile"
        (profile / ".nebula-release-key").mkdir(parents=True)
        if key:  # signing is configured where the release key's private file is (only its existence is asked)
            (profile / ".nebula-release-key" / "nebula-release-private.xml").write_text("planted", encoding="utf-8")
        if terms:
            (profile / ".nebula-release-key" / "private-terms.txt").write_text(TERM + "\n", encoding="utf-8")
        folder = root / "dist"
        folder.mkdir()
        build(folder)
        code, out = run(folder, profile, installers, more)
        ok = code == 0 if expect_ok else code == 1 and all(word in out for word in words)
        if once is not None:
            ok = ok and out.count(once) == 1
        check(ok, "%s (exit %d): %s" % (what, code, " | ".join(out.strip().splitlines()[-4:])))
    finally:
        shutil.rmtree(root, True)


CLEAN = {"Nebula-2.0.0-linux-x64/files/README.md": b"Nebula\n", "Nebula-2.0.0-linux-x64/install.sh": b"#!/bin/sh\n"}


def clean_package(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", CLEAN)
    manifest(folder / "Nebula-Linux-x64.tar.gz")


def planted_content(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/notes.txt": ("from " + PLANTED).encode()}))


def planted_long_name(folder):
    long = "Nebula-2.0.0-linux-x64/files/" + "deep/" * 30 + "notes.txt"
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", CLEAN, long_names=[(long, ("from " + PLANTED).encode())])


def planted_term_in_name(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/%s.txt" % TERM: b"x"}))


def planted_zip_inside(folder):
    inner = io.BytesIO()
    with zipfile.ZipFile(inner, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("mod/notes.txt", "from " + PLANTED)
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/luma/mods/kit.luma": inner.getvalue()}))


def unreadable_tar(folder):
    (folder / "Nebula-Linux-x64.tar.gz").write_bytes(gzip.compress(b"not a tar archive at all " * 40))


def unknown_archive(folder):
    (folder / "Nebula-Linux-x64.tar.xz").write_bytes(b"\xfd7zXZ\x00 not read here")


def wrong_size(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", CLEAN)
    manifest(folder / "Nebula-Linux-x64.tar.gz", size=12)


def wrong_hash(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", CLEAN)
    manifest(folder / "Nebula-Linux-x64.tar.gz", digest="0" * 64)


def wrong_asset(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", CLEAN)
    manifest(folder / "Nebula-Linux-x64.tar.gz", asset="Nebula-Linux-arm64.tar.gz")


def planted_appimage(folder):
    (folder / "Nebula-Linux-x86_64.AppImage").write_bytes(APPIMAGE)


# Written in two parts, as PLANTED: an address no release may carry.
MAIL = "builder" + "@" + "corp-internal.io"
SETUP_TEXT = ("Nebula Setup's payload: what it installs.\n" * 40).encode()


def payload(planted):
    """A zip as Setup carries it: its entries deflated; `planted` puts MAIL in an entry, else only in the zip's comment
    (bytes of the payload that no entry holds)."""
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
        z.writestr("app/README.md", SETUP_TEXT + (("built by %s\n" % MAIL).encode() if planted else b"") + SETUP_TEXT)
        z.comment = b"" if planted else ("contact %s" % MAIL).encode()
    return data.getvalue()


def setup_exe(path, zipped):
    """A copy of whoami.exe without its Authenticode signature (an edited signed file would not verify), with `zipped`
    as its PAYLOAD resource (RT_RCDATA), as installer/build-native-setup.ps1 makes Setup."""
    image = bytearray((pathlib.Path(os.environ.get("SystemRoot", "C:/Windows")) / "System32" / "whoami.exe").read_bytes())
    pe = int.from_bytes(image[0x3C:0x40], "little")
    optional = pe + 24
    directories = optional + (112 if int.from_bytes(image[optional:optional + 2], "little") == 0x20B else 96)
    security = directories + 4 * 8
    at = int.from_bytes(image[security:security + 4], "little")
    image[security:security + 8] = bytes(8)
    if at:
        del image[at:]
    path.write_bytes(bytes(image))
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.BeginUpdateResourceW.restype = ctypes.c_void_p
    kernel.UpdateResourceW.argtypes = [ctypes.c_void_p, ctypes.c_void_p, ctypes.c_wchar_p, ctypes.c_ushort, ctypes.c_char_p, ctypes.c_uint]
    kernel.EndUpdateResourceW.argtypes = [ctypes.c_void_p, ctypes.c_int]
    handle = kernel.BeginUpdateResourceW(str(path), False)
    if not handle or not kernel.UpdateResourceW(handle, 10, "PAYLOAD", 0, zipped, len(zipped)) or not kernel.EndUpdateResourceW(handle, False):
        raise OSError("the PAYLOAD resource could not be written: %d" % ctypes.get_last_error())


def assembler_labels(folder):
    """The names NASM gives a macro's own labels, as a Mac program's symbol table holds them: no e-mail address."""
    # release-check: allow (a binary's decorated names, made up here)
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": b"\0..@900.end\0..@1034.branch_instr\0" + TRACER.encode()}))


def planted_mail_like_label(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": ("\0..%s\0%s\0" % (MAIL, TRACER)).encode()}))


def page_hashes(folder):
    """The sums of a Mac program's pages in its code signature: bytes among which chance puts what reads as an address of a one-letter name (12-25)."""
    # release-check: allow (made up here: the bytes of a sum)
    sums = b"\x8f\x02\xd1\x1a\xfe\x77\x90\xc3q@kd.vx\xe4\x03\x99"
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": sums + b"\0" + TRACER.encode()}))


def code_like_a_line(folder):
    """Bytes of an Android app's code, one of them a line's end before what reads as an address of a one-letter name (12-30)."""
    # release-check: allow (made up here: the bytes of code)
    code = b"\x03\x06\xb6\x83\"\x08\x94\np@k.vxz\x00i\n"
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": code + b"\0" + TRACER.encode()}))


def planted_line_start(folder):
    """The same one-letter name at the start of a line of text: a finding."""
    # release-check: allow (made up here)
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": b"written to\nq@kd.vx\0" + TRACER.encode()}))


def mac_program(tail, page=None, name=b"dev.nebula.galaxy"):
    """A Mac program of two pages with its code signature: a header page and `tail`, whose sum stands in the signature (or `page`'s, a lie)."""
    code = 4096 + len(tail)
    at = code + -code % 16
    sums = b"".join(hashlib.sha256(x).digest() for x in (b"", page if page is not None else tail))
    ident = name + b"\0"
    directory = struct.pack(">9I4BI", 0xFADE0C02, 64 + len(ident) + len(sums), 0x20400, 2, 64 + len(ident), 64, 0, 2, code, 32, 2, 0, 12, 0) + bytes(20) + ident
    size = 20 + len(directory) + len(sums)
    header = struct.pack("<8I", 0xFEEDFACF, 0x0100000C, 0, 2, 1, 16, 0, 0) + struct.pack("<4I", 0x1D, 16, at, size)
    first = header.ljust(4096, b"\0")
    return (first + tail).ljust(at, b"\0") + struct.pack(">5I", 0xFADE0CC0, size, 1, 0, 20) + directory + hashlib.sha256(first).digest() + sums[32:]


# A page (one 64-bit number) whose sum holds what reads as an e-mail address: found by trying two million.
SPEAKING_PAGE = struct.pack("<Q", 1999084)
SPEAKING_SUM = b"Nd_@" + b"W.Rw"


def mac_zip(folder, program):
    """The program inside a zip of a zip-format package, for one processor and (as Nebula-macOS.zip holds it) for two."""
    with zipfile.ZipFile(folder / "Nebula-macOS.zip", "w", zipfile.ZIP_DEFLATED) as out:
        out.writestr("Nebula-macOS/one", program)
        second = 4096 + len(program) + -len(program) % 4096
        both = struct.pack(">2I", 0xCAFEBABE, 2) + struct.pack(">5I", 0x01000007, 3, 4096, len(program), 12) + struct.pack(">5I", 0x0100000C, 0, second, len(program), 12)
        out.writestr("Nebula-macOS/Nebula.app/Contents/MacOS/Nebula", both.ljust(4096, b"\0") + program.ljust(second - 4096, b"\0") + program)


def speaking_sums(folder):
    program = mac_program(SPEAKING_PAGE)
    assert SPEAKING_SUM in program and SPEAKING_SUM not in SPEAKING_PAGE
    mac_zip(folder, program)


def false_sums(folder):
    """The same entry where the page is another: no sum of it, so a text somebody wrote."""
    mac_zip(folder, mac_program(b"another page", SPEAKING_PAGE))


def address_in_page(folder):
    mac_zip(folder, mac_program(b"\0written by " + MAIL.encode() + b"\0"))


def address_in_signature(folder):
    mac_zip(folder, mac_program(SPEAKING_PAGE, name=MAIL.encode()))


def planted_after_text(folder):
    """The same one-letter name after readable text whose last letter is no ASCII: a sentence, and a finding."""
    # release-check: allow (made up here)
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": b"written to caf\xe9q@kd.vx\0" + TRACER.encode()}))


def clean_setup(folder):
    setup_exe(folder / "Nebula-Setup.exe", payload(False))


def planted_setup(folder):
    setup_exe(folder / "Nebula-Setup.exe", payload(True))


def changed_setup(old, new):
    """The clean Setup with `old` in its own bytes made `new` (of the same length)."""
    def build(folder):
        clean_setup(folder)
        path = folder / "Nebula-Setup.exe"
        image = path.read_bytes()
        assert old in image and len(old) == len(new)
        path.write_bytes(image.replace(old, new))
    return build


def built_here(folder):
    """The clean Setup with a source file's whole path at the end of its header page, as an assertion's text holds one."""
    clean_setup(folder)
    path = folder / "Nebula-Setup.exe"
    image = bytearray(path.read_bytes())
    planted = b"\0E:\\work\\nebula\\setup.cpp\0"
    at = 1024 - len(planted)
    assert not any(image[at:1024])
    image[at:1024] = planted
    path.write_bytes(bytes(image))


PROGRAM = b"\x7fELF" + b"\0" * 64 + TRACER.encode() + b"\0"


def squashfs(files, links):
    """A SquashFS 4.0 file system of one folder: `files` {name: bytes}, `links` {name: target}. Nothing compressed."""
    block = 131072
    data, inodes, entries, number = b"", b"", [], 1

    def header(kind, mode):
        return struct.pack("<HHHHII", kind, mode, 0, 0, 0, number)

    for name, content in sorted(dict(files, **links).items()):
        at = len(inodes)
        if name in links:
            inodes += header(3, 0o777) + struct.pack("<II", 1, len(content)) + content.encode()
            entries.append((name, at, 3, number))
        else:
            pieces = [content[i:i + block] for i in range(0, len(content), block)]
            inodes += header(2, 0o755) + struct.pack("<IIII", 96 + len(data), 0xFFFFFFFF, 0, len(content))
            inodes += b"".join(struct.pack("<I", len(piece) | 1 << 24) for piece in pieces)
            data += content
            entries.append((name, at, 2, number))
        number += 1
    listing = struct.pack("<III", len(entries) - 1, 0, 1)
    for name, at, kind, own in entries:
        listing += struct.pack("<HhHH", at, own - 1, kind, len(name) - 1) + name.encode()
    root = len(inodes)
    inodes += header(1, 0o755) + struct.pack("<IIHHI", 0, 2, len(listing) + 3, 0, number + 1)

    def metadata(content):
        return struct.pack("<H", len(content) | 0x8000) + content

    inode_start = 96 + len(data)
    directory_start = inode_start + len(metadata(inodes))
    id_block = directory_start + len(metadata(listing))
    id_table = id_block + len(metadata(struct.pack("<I", 0)))
    end = id_table + 8
    superblock = struct.pack("<IIIIIHHHHHHQQQQQQQQ", 0x73717368, number, 0, block, 0, 1, 17, 0, 1, 4, 0, root, end, id_table,
                             0xFFFFFFFFFFFFFFFF, inode_start, directory_start, id_block, 0xFFFFFFFFFFFFFFFF)
    return (superblock + data + metadata(inodes) + metadata(listing) + metadata(struct.pack("<I", 0))
            + struct.pack("<Q", id_block))


def appimage(files, links):
    """An AppImage of these: the ELF stub of APPIMAGE before a file system made here."""
    def build(folder):
        stub = APPIMAGE[:APPIMAGE.index(b"hsqs")]
        (folder / "Nebula-Linux-x86_64.AppImage").write_bytes(stub + squashfs(files, links))
    return build


def wrong_signature(folder):
    clean_package(folder)
    for manifest in folder.glob("*.manifest"):
        manifest.with_name(manifest.name + ".sig").write_text(base64.b64encode(bytes(256)).decode(), encoding="ascii")


def linux(files):
    """A Linux package of CLEAN's files and these, under its folder."""
    def build(folder):
        tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/" + n: d for n, d in files.items()}))
    return build


def windows_setup(files):
    """A Setup whose payload holds these entries beside the game and its starter."""
    def build(folder):
        data = io.BytesIO()
        entries = {"app/Nebula.exe": PROGRAM, "app/NebulaVk.exe": PROGRAM, "app/NebulaD11.exe": b"no tracer on Direct3D 11",
                   "start/Nebula.exe": b"the starter"}
        entries.update(files)
        with zipfile.ZipFile(data, "w", zipfile.ZIP_DEFLATED) as z:
            for name, content in entries.items():
                if content is not None:
                    z.writestr(name, content)
        setup_exe(folder / "Nebula-Setup.exe", data.getvalue())
    return build


if os.name != "nt":
    print("release_check_test.py: skipped (release_check.ps1 runs on Windows)")
    sys.exit(0)
check(PLANTED.encode() not in APPIMAGE and b"someone" not in APPIMAGE, "the AppImage shows its planted path only unpacked")
case("a clean package and its manifest pass", clean_package, True)
case("a user path inside the .tar.gz", planted_content, False, ["Nebula-Linux-x64.tar.gz!Nebula-2.0.0-linux-x64/files/notes.txt"])
case("a user path in an entry with a GNU long name", planted_long_name, False, ["deep/deep/", "notes.txt"])
case("a private term in an entry's name", planted_term_in_name, False, ["(its name)"])
case("a user path in a zip inside the .tar.gz", planted_zip_inside, False, ["kit.luma!mod/notes.txt"])
case("a .tar.gz that does not read as a tar", unreadable_tar, False, ["a tar archive that could not be read"])
case("an archive of a kind nothing here opens", unknown_archive, False, ["cannot open"])
case("a manifest of another size", wrong_size, False, ["size 12"])
case("a manifest of another hash", wrong_hash, False, ["SHA-256 is not the package's"])
case("a manifest of another asset", wrong_asset, False, ["names Nebula-Linux-arm64.tar.gz"])
if SEVEN_ZIP.is_file():
    case("a user path inside the AppImage's file system", planted_appimage, False, ["Nebula-Linux-x86_64.AppImage > usr/share/note.txt"])
else:
    case("an AppImage with no 7-Zip to unpack it", planted_appimage, False, ["7-Zip (7z.exe)", "is not installed"])

case("an assembler's own labels are no e-mail address", assembler_labels, True)
case("an e-mail address written like one is found", planted_mail_like_label, False, ["files/nebula: e-mail address"])
case("the sums of a Mac program's pages hold no e-mail address", page_hashes, True)
case("a Mac program's page sum that reads as an address is none", speaking_sums, True)
case("an entry that is not its page's sum is read", false_sums, False, ["Nebula-macOS/one: e-mail address", "MacOS/Nebula: e-mail address"])
case("an address in a Mac program's page is found", address_in_page, False, ["Nebula-macOS/one: e-mail address", "MacOS/Nebula: e-mail address"])
case("an address in a Mac program's signature is found", address_in_signature, False, ["Nebula-macOS/one: e-mail address", "MacOS/Nebula: e-mail address"])
case("a one-letter address after readable text is found", planted_after_text, False, ["files/nebula: e-mail address"])
case("an app's code that reads as a line with an address is none", code_like_a_line, True)
case("a one-letter address at the start of a line is found", planted_line_start, False, ["files/nebula: e-mail address"])
check(MAIL.encode() not in payload(True) and MAIL.encode() in payload(False),
      "the planted payload shows its address only unpacked; the clean one only in its compressed bytes")
case("a Setup in the folder: its payload's compressed bytes are not read as text", clean_setup, True)
case("a Setup in the folder: an e-mail in a payload entry is found", planted_setup, False, ["Nebula-Setup.exe > app/README.md"])
case("a Setup in the folder and named by -Installer: checked once", planted_setup, False, ["installer Nebula-Setup.exe > app/README.md"],
     installers=["Nebula-Setup.exe"], once="app/README.md: e-mail address")

case("a program of ours with no original file name", changed_setup("OriginalFilename".encode("utf-16-le"), "OriginalFilenamX".encode("utf-16-le")), False,
     ["Nebula-Setup.exe: its file details lack OriginalFilename"])
case("a program of ours with no company", changed_setup("CompanyName".encode("utf-16-le"), "CompanyNamX".encode("utf-16-le")), False,
     ["Nebula-Setup.exe: its file details lack CompanyName"])
case("a program of ours that asks for more rights than the user's", changed_setup(b"asInvoker", b"asInvokeX"), False,
     ["Nebula-Setup.exe: no manifest that runs it as the user who started it"])
case("a program of ours that names the folder it was built in", built_here, False,
     ["Nebula-Setup.exe: 1 paths of the machine that built it, the first E:"])

# The names no release may hold, the tracer in the programs, and a machine without the private terms. The payload's
# stand-in programs carry no version information, so a Setup that is refused is judged by the words of its refusal.
case("a test switch in a shipped file", linux({"notes.txt": b"set NEBULA_TEST_ROUTE to play it"}), False, ["test switch at", "NEBULA_TEST_ROUTE"])
case("the test extension inside the .tar.gz", linux({"libnebula_test_extension.so": b"x"}), False,
     ["files/libnebula_test_extension.so: a test part"])
case("the test game half inside Setup's payload", windows_setup({"app/luma-test.dll": b"x"}), False, ["app/luma-test.dll: a test part"])
case("a unit test program in the folder", lambda folder: (folder / "galaxy_rt_caps_tests.exe").write_bytes(b"MZ"), False,
     ["galaxy_rt_caps_tests.exe: a test part"])
case("the game's program file inside the .tar.gz", linux({"disc/main.dol": b"x"}), False, ["files/disc/main.dol: a Nintendo game file"])
case("a packed game inside a mod inside the .tar.gz", linux({"game.pak": b"x"}), False, ["files/game.pak: a Nintendo game file"])
case("a game archive inside Setup's payload", windows_setup({"app/data/Mario.arc": b"x"}), False, ["app/data/Mario.arc: a Nintendo game file"])
case("the denoiser plug-in inside the .tar.gz", linux({"plugins/nrd/libnebula_nrd.so": b"x"}), False,
     ["files/plugins/nrd/libnebula_nrd.so: a library of NVIDIA's"])
case("Streamline inside Setup's payload", windows_setup({"app/vendor/sl.interposer.dll": b"x"}), False,
     ["app/vendor/sl.interposer.dll: a library of NVIDIA's"])


def denoiser_archive(name):
    def build(folder):
        with zipfile.ZipFile(folder / name, "w") as archive:
            archive.writestr("libnebula_nrd.so", b"\x7fELF")
    return build


case("the denoiser plug-in in its own archive", denoiser_archive("nebula-nrd-linux64.zip"), True)
case("the denoiser plug-in in another archive", denoiser_archive("Nebula-macOS.zip"), False, ["libnebula_nrd.so: a library of NVIDIA's"])
case("the Linux program with the tracer", linux({"nebula": PROGRAM}), True)
case("the Linux program without the tracer", linux({"nebula": b"\x7fELF no shaders"}), False, ["files/nebula: holds no ray tracer"])
case("Setup's Vulkan program without the tracer", windows_setup({"app/NebulaVk.exe": b"MZ no shaders"}), False,
     ["app/NebulaVk.exe: holds no ray tracer"])
if SEVEN_ZIP.is_file():
    # Symbolic links, as a real AppImage has (.DirIcon, libSDL3.so): Windows lets only some accounts make one.
    case("an AppImage with symbolic links", appimage({"nebula": PROGRAM, "icon.png": b"png"}, {".DirIcon": "icon.png"}), True)
    case("a user path as a symbolic link's target", appimage({"nebula": PROGRAM}, {".DirIcon": PLANTED + "/icon.png"}), False,
         ["AppImage > .DirIcon: user path"])
    case("the AppImage's program without the tracer", appimage({"nebula": b"\x7fELF no shaders"}, {}), False,
         ["AppImage > nebula: holds no ray tracer"])
    case("the test game half inside the AppImage", appimage({"nebula": PROGRAM, "luma-test.so": b"x"}, {}), False,
         ["AppImage > luma-test.so: a test part"])
    case("an AppImage with a license text's authors", appimage({"nebula": PROGRAM,
         "THIRD-PARTY-NOTICES.md": ("zlib (C) Jean-loup Gailly %s\n" % MAIL).encode()}, {}), True)
    case("an AppImage that unpacks to no program", appimage({"readme.txt": b"x"}, {}), False, ["no program 'nebula'"])
case("a package not yet signed, where signing is configured", clean_package, False, ["no release-key .sig"], key=True)
case("a package not yet signed, told so", clean_package, True, key=True, more=["-NotSignedYet"])
case("a signature that is there and wrong is refused all the same", wrong_signature, False, ["does not verify"], key=True,
     more=["-NotSignedYet"])
case("a machine without the private terms", clean_package, False, ["the personal terms were not checked"], terms=False)
case("a machine without the private terms, told so", clean_package, True, terms=False, more=["-NoPrivateTerms"])


def tracer_only_with_shaders():
    """The text the check asks for is in the code only where the tracer's shaders are built in."""
    source = (HERE.parents[2] / "runtime" / "src" / "render" / "rt" / "rt_shaders.cpp").read_text(encoding="utf-8")
    first = source.index("#if defined(GALAXY_RT_SHADERS)\nstatic_assert")
    with_shaders = source[first:source.index("\n#else\n", first)]
    check(TRACER in with_shaders and source.count(TRACER) == 1, "rt_shaders.cpp prints the tracer's text only in a build with its shaders")


tracer_only_with_shaders()

# A copy of the check beside a stand-in Defender (and, for the planted faults, another scanner).
STAND_IN_DEFENDER = r"""param([string[]]$Path)
$bad = 0
foreach ($one in $Path) {
    Add-Content -LiteralPath (Join-Path $PSScriptRoot ('scans-' + $PID + '.txt')) -Value $one
    if ((Split-Path -Leaf $one) -eq 'silent.txt') { continue }
    if ((Split-Path -Leaf $one) -eq 'threat.txt') { "defender_scan: FAIL ${one}: stand-in: a threat"; $bad++ } else { "defender_scan: clean $one" }
}
if ($bad) { exit 1 }
exit 0
"""


def stand_in_tree(root, scanner=None):
    (root / "tools").mkdir()
    for name in ("release_check.ps1", "release_check_allow.txt", "release_scan.py"):
        shutil.copy(TOOL.parent / name, root / "tools" / name)
    (root / "tools" / "defender_scan.ps1").write_text(STAND_IN_DEFENDER, encoding="utf-8")
    if scanner is not None:
        (root / "tools" / "release_scan.py").write_text(scanner, encoding="utf-8")
    (root / "dist").mkdir()


def stand_in_run(root, definitions="1.1", *more):
    """(exit code, output, what Defender was asked to scan this time)."""
    for log in (root / "tools").glob("scans-*.txt"):
        log.unlink()
    quoted = lambda path: "'%s'" % str(path).replace("'", "''")  # noqa: E731
    command = ("function Get-MpComputerStatus { [pscustomobject]@{ AntivirusSignatureVersion = '%s' } }; & %s -Path %s -SkipSource -NoPrivateTerms -NotSignedYet %s; exit $LASTEXITCODE"
               % (definitions, quoted(root / "tools" / "release_check.ps1"), quoted(root / "dist"), " ".join(more)))
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command], capture_output=True, text=True, cwd=root)
    scans = [line for log in (root / "tools").glob("scans-*.txt") for line in log.read_text().splitlines()]
    return done.returncode, done.stdout + done.stderr, scans


def defender_record():
    with tempfile.TemporaryDirectory(prefix="release-check-defender-") as folder:
        root = pathlib.Path(folder).resolve()
        stand_in_tree(root)
        clean_setup(root / "dist")
        (root / "dist" / "notes.txt").write_text("one\n")
        record = "-DefenderRecord '%s'" % (root / "clean.txt")
        code, out, scans = stand_in_run(root, "1.1", record)
        check(code == 0 and len(scans) == 3 and str(root / "dist" / "Nebula-Setup.exe") in scans and any(s.endswith("README.md") for s in scans),
              "Defender is asked about every file and every unpacked one, once: %d %r %s" % (code, scans, out[-400:]))
        code, out, scans = stand_in_run(root, "1.1", record)
        check(code == 0 and not scans and "scanned clean with definitions 1.1" in out, "the same bytes and definitions are not scanned again: %d %r %s" % (code, scans, out[-400:]))
        code, out, scans = stand_in_run(root, "1.2", record)
        check(code == 0 and len(scans) == 3, "planted: newer definitions scan again: %d %r %s" % (code, scans, out[-400:]))
        (root / "dist" / "notes.txt").write_text("two\n")
        code, out, scans = stand_in_run(root, "1.2", record)
        check(code == 0 and len(scans) == 3, "planted: a changed file is scanned again: %d %r %s" % (code, scans, out[-400:]))
        (root / "dist" / "threat.txt").write_text("x\n")
        for _ in range(2):
            code, out, scans = stand_in_run(root, "1.2", record)
            check(code == 1 and "threat.txt: stand-in: a threat" in " ".join(out.split()) and str(root / "dist" / "threat.txt") in scans,
                  "planted: a threat fails, is named by its file, and is never recorded as clean: %d %r %s" % (code, scans, out[-400:]))
        (root / "dist" / "threat.txt").unlink()
        (root / "dist" / "silent.txt").write_text("x\n")
        code, out, scans = stand_in_run(root, "1.2", record)
        check(code == 1 and "verdict is missing" in " ".join(out.split()), "planted: a file without a verdict is no clean file: %d %s" % (code, out[-400:]))


def scanner_that_does_not_end():
    for what, scanner in (("stops", "import sys\nsys.exit(3)\n"), ("says nothing", "")):
        with tempfile.TemporaryDirectory(prefix="release-check-scanner-") as folder:
            root = pathlib.Path(folder).resolve()
            stand_in_tree(root, scanner)
            clean_package(root / "dist")
            code, out, _ = stand_in_run(root, "1.1", "-SkipDefender")
            check(code == 1 and "did not run to its end" in out, "planted: a scanner that %s is a failure: %d %s" % (what, code, out[-400:]))


defender_record()
scanner_that_does_not_end()

notes_case("finished notes with their table", NOTES, True)
notes_case("a figure still to be filled in", NOTES.replace("## Downloads", "<!-- GOLD7-FPS-TBD -->\n\n## Downloads"), False,
           ("GOLD7-FPS-TBD",))
notes_case("a table with no rows", NOTES.replace("| Ultra | 90 | 60 |\n", ""), False, ("an empty table",))
notes_case("a table with an empty figure", NOTES.replace("| 90 |", "|  |"), False, ("an empty cell",))


def summary(text):
    return NOTES.replace(SUMMARY, "<!-- nebula-summary -->\n" + text + "\n<!-- /nebula-summary -->\n\n")


# The summary the game's update notice shows: every release has one, whole in the notice's room, the support line last.
notes_case("a summary with Windows line ends", NOTES.replace("\n", "\r\n"), True)
notes_case("marks without their spaces, the block last", NOTES.replace(SUMMARY, "") +
           SUMMARY.replace("<!-- ", "<!--").replace(" -->", "-->"), True)
notes_case("no summary", NOTES.replace(SUMMARY, ""), False, ("no summary for the game's update notice",))
notes_case("a summary without its end", NOTES.replace("<!-- /nebula-summary -->", ""), False, ("no summary for the game's update notice",))
notes_case("an empty summary", summary(" \n"), False, ("is empty",))
notes_case("a second summary does not make up for the first", summary("") + SUMMARY, False, ("is empty",))
notes_case("a summary without the support line", summary("* The update notice scrolls."), False, ("does not end with the line: " + SUPPORT,))
notes_case("the support line not last", summary(SUPPORT + "\n\n* The update notice scrolls."), False, ("does not end with the line",))
notes_case("the support line outside the summary", summary("* The update notice scrolls.") + SUPPORT + "\n", False,
           ("does not end with the line",))
notes_case("a summary of the support line alone", summary(SUPPORT), False, ("names no change",))
fill = 1500 - len("* ") - len("\n\n" + SUPPORT)
notes_case("a summary of 1500 characters", summary("* " + "a" * fill + "\n\n" + SUPPORT), True)
notes_case("a summary of 1501 characters", summary("* " + "a" * (fill + 1) + "\n\n" + SUPPORT), False, ("has 1501 characters",))
notes_case("a summary of 48 lines", summary("* a\n" * 47 + SUPPORT), True)
notes_case("a summary of 49 lines", summary("* a\n" * 48 + SUPPORT), False, ("has 49 lines",))
if failures:
    print("release_check_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_check_test.py: pass")
