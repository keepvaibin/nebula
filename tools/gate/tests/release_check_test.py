"""release_check_test.py: tools/release_check.ps1 on release folders made here (D-12). Windows only.

A Linux package's .tar.gz is read as its entries (names, long names, contents, a zip inside), an AppImage as the files of
its file system (7-Zip), and each package manifest against its package; an archive nothing reads, a tar that does not
read, a planted user path in either package, a private term in an entry's name and a manifest that names another size,
hash or asset each fail. Runs with USERPROFILE at a scratch folder holding made-up private terms and no release key, and
with -SkipDefender -SkipSource. No build, no network.

    python -X utf8 -I tools/gate/tests/release_check_test.py
"""
import base64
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


def run(folder, profile):
    env = dict(os.environ, USERPROFILE=str(profile))
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TOOL), "-Path", str(folder),
                           "-SkipDefender", "-SkipSource"], capture_output=True, text=True, env=env)
    return done.returncode, done.stdout + done.stderr


def case(what, build, expect_ok, words=()):
    root = pathlib.Path(tempfile.mkdtemp(prefix="release-check-"))
    try:
        profile = root / "profile"
        (profile / ".nebula-release-key").mkdir(parents=True)
        (profile / ".nebula-release-key" / "private-terms.txt").write_text(TERM + "\n", encoding="utf-8")
        folder = root / "dist"
        folder.mkdir()
        build(folder)
        code, out = run(folder, profile)
        ok = code == 0 if expect_ok else code == 1 and all(word in out for word in words)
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

if failures:
    print("release_check_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_check_test.py: pass (11 planted faults refused)")
