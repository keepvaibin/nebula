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


def run(folder, profile, installers=()):
    env = dict(os.environ, USERPROFILE=str(profile))
    more = ["-Installer", ",".join(str(folder / name) for name in installers)] if installers else []
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TOOL), "-Path", str(folder),
                           "-SkipDefender", "-SkipSource"] + more, capture_output=True, text=True, env=env)
    return done.returncode, done.stdout + done.stderr


def case(what, build, expect_ok, words=(), installers=(), once=None):
    root = pathlib.Path(tempfile.mkdtemp(prefix="release-check-"))
    try:
        profile = root / "profile"
        (profile / ".nebula-release-key").mkdir(parents=True)
        (profile / ".nebula-release-key" / "private-terms.txt").write_text(TERM + "\n", encoding="utf-8")
        folder = root / "dist"
        folder.mkdir()
        build(folder)
        code, out = run(folder, profile, installers)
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
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": b"\0..@900.end\0..@1034.branch_instr\0"}))


def planted_mail_like_label(folder):
    tar_gz(folder / "Nebula-Linux-x64.tar.gz", dict(CLEAN, **{"Nebula-2.0.0-linux-x64/files/nebula": ("\0..%s\0" % MAIL).encode()}))


def clean_setup(folder):
    setup_exe(folder / "Nebula-Setup.exe", payload(False))


def planted_setup(folder):
    setup_exe(folder / "Nebula-Setup.exe", payload(True))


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
check(MAIL.encode() not in payload(True) and MAIL.encode() in payload(False),
      "the planted payload shows its address only unpacked; the clean one only in its compressed bytes")
case("a Setup in the folder: its payload's compressed bytes are not read as text", clean_setup, True)
case("a Setup in the folder: an e-mail in a payload entry is found", planted_setup, False, ["Nebula-Setup.exe > app/README.md"])
case("a Setup in the folder and named by -Installer: checked once", planted_setup, False, ["installer Nebula-Setup.exe > app/README.md"],
     installers=["Nebula-Setup.exe"], once="app/README.md: e-mail address")

if failures:
    print("release_check_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_check_test.py: pass (14 planted faults refused, the assembler labels and 1 clean Setup passed)")
