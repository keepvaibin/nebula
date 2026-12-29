#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The pinned LLVM for GitHub's jobs: the part of its archive the builds use, small enough to keep between runs.

    llvm_toolchain.py get FOLDER      FOLDER holds that part of LLVM_VERSION for this system (.github/actions/llvm)
    llvm_toolchain.py check FOLDER    whether it does, file for file
    llvm_toolchain.py digest ARCHIVE  what a new version's archive is pinned with here (PINS): run it on each of the three

LLVM's archive unpacks to 4 to 12 GB, of which the builds use the compiler, the linker, the binary tools, libclang and the
compiler's own headers and libraries (`kept`). A folder that is there already, as GitHub's cache gave it back, is used only
when every file in it is the pinned one; anything else is thrown away, and the archive is fetched, held against its own
SHA-256 (the workflows' LLVM_SHA256_*), unpacked and held against the same digest.
"""
import hashlib
import os
import pathlib
import platform
import re
import shutil
import subprocess
import sys
import tarfile
import tempfile

RELEASES = "https://github.com/llvm/llvm-project/releases/download/llvmorg-%s/"
ARCHIVES = {"windows": "clang+llvm-%s-x86_64-pc-windows-msvc.tar.xz", "linux": "LLVM-%s-Linux-X64.tar.xz",
            "macos": "LLVM-%s-macOS-ARM64.tar.xz"}
# (version, system) -> the digest of the kept files (tree_digest).
PINS = {
    ("22.1.6", "windows"): "bc42bf992f49f06e905fb826fd269ff09f9a70a9f404281bad0dc374dd786f16",
    ("22.1.6", "linux"): "ebd34e042f822a039aabcad9157e03ed82103978371acfaad35fc879515a862f",
    ("22.1.6", "macos"): "ca04c271be73619d556d82af8dad899fe405f60ae41c74b232b0af7ccdfaa3f2",
}

TOOLS = """clang clang++ clang-cl clang-cpp clang-scan-deps lld ld.lld ld64.lld lld-link llvm-addr2line llvm-ar llvm-as llvm-config
llvm-cov llvm-cvtres llvm-cxxfilt llvm-dis llvm-dlltool llvm-lib llvm-link llvm-ml llvm-mt llvm-nm llvm-objcopy llvm-objdump
llvm-profdata llvm-ranlib llvm-rc llvm-readelf llvm-readobj llvm-size llvm-strings llvm-strip llvm-symbolizer llvm-windres""".split()
APPLE_TOOLS = """dsymutil llvm-bitcode-strip llvm-install-name-tool llvm-libtool-darwin llvm-lipo llvm-otool""".split()


class Wrong(Exception):
    pass


def kept(path, system):
    """Whether the file at this path of the archive's folder is one the builds use."""
    first, _, rest = path.partition("/")
    if first == "bin":
        name = rest[:-4] if rest.endswith(".exe") else rest
        return (name in TOOLS or (system == "macos" and name in APPLE_TOOLS) or re.fullmatch(r"clang-\d+", name) is not None
                or rest.endswith(".cfg") or rest == "libclang.dll")
    if first == "include":
        # The C++ library's headers and its settings for the system; LLVM's own are for programs built on LLVM.
        return re.match(r"(?:c\+\+|[a-z0-9_]+-[a-z0-9_-]+)/", rest) is not None
    if first == "lib":
        return re.match(r"(?:clang|[a-z0-9_]+-[a-z0-9_]+-[a-z0-9_-]+)/", rest) is not None or rest == "libLTO.dylib" or re.fullmatch(
            r"lib(?:clang|c\+\+|c\+\+abi|c\+\+experimental|unwind)(?:\.[\w.]+)?", rest) is not None
    return False


def digest_of(lines):
    """fetch_build_deps.sh's tree_digest: SHA-256 over the sorted lines '<sha256> ./<path>' and 'link ./<path> <target>'."""
    return hashlib.sha256("".join(line + "\n" for line in sorted(lines, key=str.encode)).encode()).hexdigest()


def file_sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as data:
        while block := data.read(1 << 20):
            digest.update(block)
    return digest.hexdigest()


def folder_digest(folder):
    lines = []
    for base, folders, files in os.walk(folder):
        for name in files + [f for f in folders if os.path.islink(os.path.join(base, f))]:
            path = os.path.join(base, name)
            at = "./" + os.path.relpath(path, folder).replace(os.sep, "/")
            lines.append("link %s %s" % (at, os.readlink(path)) if os.path.islink(path) else "%s %s" % (file_sha256(path), at))
    return digest_of(lines)


def unpack(archive, folder, system):
    """The kept files of the archive, into `folder` (None: only read), and their digest."""
    lines, sums = [], {}
    with tarfile.open(archive, "r|xz") as packed:
        for entry in packed:
            path = entry.name.replace("\\", "/").partition("/")[2]
            if entry.isdir() or not path or not kept(path, system):
                continue
            if ".." in path.split("/"):
                raise Wrong("%s: a path out of the folder: %s" % (archive, entry.name))
            out = pathlib.Path(folder, path) if folder else None
            if out:
                out.parent.mkdir(parents=True, exist_ok=True)
            if entry.issym():
                lines.append("link ./%s %s" % (path, entry.linkname))
                if out:
                    os.symlink(entry.linkname, out)
            elif entry.isfile():
                digest = hashlib.sha256()
                with packed.extractfile(entry) as data, open(out or os.devnull, "wb") as to:
                    while block := data.read(1 << 20):
                        digest.update(block)
                        to.write(block)
                if out:
                    os.chmod(out, 0o755 if entry.mode & 0o100 else 0o644)
                sums[path] = digest.hexdigest()
                lines.append("%s ./%s" % (sums[path], path))
            else:
                raise Wrong("%s: %s is neither a file nor a symbolic link" % (archive, entry.name))
    return digest_of(lines)


def this_system():
    system = {"Windows": "windows", "Linux": "linux", "Darwin": "macos"}[platform.system()]
    if platform.machine().lower() not in {"windows": ("amd64",), "linux": ("x86_64",), "macos": ("arm64",)}[system]:
        raise Wrong("no LLVM is pinned for %s on %s" % (platform.system(), platform.machine()))
    return system


def pins():
    """This system's name, the version, and the kept files' digest."""
    system, version = this_system(), os.environ.get("LLVM_VERSION", "")
    if (version, system) not in PINS:
        raise Wrong("LLVM %s for %s has no digest in tools/llvm_toolchain.py (its docstring says how one is made)" % (version or "?", system))
    return system, version, PINS[version, system]


def get(folder):
    system, version, pin = pins()
    folder = pathlib.Path(folder)
    if folder.is_dir():
        found = folder_digest(folder)
        if found == pin:
            print("LLVM %s: kept from an earlier run, every file as pinned" % version)
            return
        print("LLVM %s: the folder's digest is %s, not the pinned %s: fetched again" % (version, found, pin))
        shutil.rmtree(folder)
    archive_pin = os.environ.get("LLVM_SHA256_" + system.upper(), "")
    if not re.fullmatch("[0-9a-f]{64}", archive_pin):
        raise Wrong("LLVM_SHA256_%s is not set" % system.upper())
    name = ARCHIVES[system] % version
    folder.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder.parent, prefix=".llvm-") as work:
        archive = os.path.join(work, "llvm.tar.xz")
        subprocess.run(["curl", "-fsSL", "--retry", "3", "--retry-all-errors", "--connect-timeout", "30", "--speed-limit", "10240",
                        "--speed-time", "60", "-o", archive, RELEASES % version + name], check=True)
        if file_sha256(archive) != archive_pin:
            raise Wrong("%s is not the pinned archive: SHA-256 %s, not %s" % (name, file_sha256(archive), archive_pin))
        unpacked = os.path.join(work, "llvm")
        found = unpack(archive, unpacked, system)
        if found != pin:
            raise Wrong("%s unpacked to files of digest %s, not the pinned %s" % (name, found, pin))
        os.rename(unpacked, folder)
    print("LLVM %s: fetched, the archive and every kept file as pinned" % version)


def main(args):
    if len(args) != 2 or args[0] not in ("get", "check", "digest"):
        sys.exit(__doc__.split("\n\n")[1])
    try:
        if args[0] == "get":
            get(args[1])
        elif args[0] == "check":
            _, version, pin = pins()
            if folder_digest(args[1]) != pin:
                raise Wrong("%s is not the pinned LLVM %s" % (args[1], version))
            print("%s: the pinned LLVM %s" % (args[1], version))
        else:
            name = os.path.basename(args[1])
            for system, pattern in ARCHIVES.items():
                at = re.fullmatch(re.escape(pattern).replace("%s", r"([\d.]+)"), name)
                if at:
                    print('    ("%s", "%s"): "%s",' % (at.group(1), system, unpack(args[1], None, system)))
                    return
            raise Wrong("%s is no archive of LLVM's releases for the three systems" % name)
    except (Wrong, OSError, subprocess.CalledProcessError, tarfile.TarError) as wrong:
        sys.exit("llvm_toolchain.py: %s" % wrong)


if __name__ == "__main__":
    main(sys.argv[1:])
