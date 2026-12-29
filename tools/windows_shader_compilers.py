#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The Windows shader compilers a release is built with, whichever Windows SDK the machine has (.github/actions/shader-compilers).

    windows_shader_compilers.py get FOLDER      FOLDER holds the pinned dxc, fxc and their DLLs
    windows_shader_compilers.py check FOLDER    whether it does
    windows_shader_compilers.py use BUILD       the configured CMake folder BUILD compiles with them: CMakeCache.txt's GALAXY_DXC and
                                                GALAXY_FXC are these, or the job stops; and the build's own shader tool
                                                (galaxy_utility_shaders) finds their d3dcompiler_47.dll beside it, not Windows' own

The Direct3D 12 programs and the ray tracer are compiled by dxc, everything of Direct3D 11 by fxc, both from the Windows SDK. GitHub's
Windows has another build of the SDK than the PC the release was tested on, and its dxc gave other DXIL for all of the tracer's
shaders and the whole program table (2.0.0, measured 12-26); the rest came out byte for byte the same. So both build with the files of
one Microsoft package: Microsoft.Windows.SDK.CPP on nuget.org, whose dxc.exe is dxc 1.7.2308.16. A new SDK is pinned from its package
with the SHA-256 of the archive and of each file (sha256sum), and the whole-game check has to be run on what it compiles.
"""
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile

PACKAGE = "microsoft.windows.sdk.cpp"
VERSION = "10.0.26100.4654"
URL = "https://api.nuget.org/v3-flatcontainer/%s/%s/%s.%s.nupkg" % (PACKAGE, VERSION, PACKAGE, VERSION)
ARCHIVE_SHA256 = "39173d78ec05c7c123928fd45f5f3b84d2933c1a87cec015c90227b30bc950bd"
INSIDE = "c/bin/10.0.26100.0/x64/"
FILES = {
    "dxc.exe": "595e4adb63c178189931a0372d037b66e78416aa0f5e5c9e94279ffc381ef76e",
    "dxcompiler.dll": "d37b2d5f6263137423ab23afdf55b7583c336e91606654eb559baeb899f75f9f",
    "dxil.dll": "436f128f22050ae27323da61321a469de0678def7a4e6d86f9ccad4858724f0a",
    "fxc.exe": "8e4fe2d57067aab105b793ae7b4380e824a8a852d65b69b3b00bbf99054ec169",
    "d3dcompiler_47.dll": "7d4271d62cb97d5ef99cb8b2218048d8a14e0e0c312fd99ceb505c0c859e7611",
}
# What each compiler loads from its own folder first.
PARTS = {"GALAXY_DXC": ("dxc.exe", "dxcompiler.dll", "dxil.dll"), "GALAXY_FXC": ("fxc.exe", "d3dcompiler_47.dll")}


class Wrong(Exception):
    pass


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as data:
        while block := data.read(1 << 20):
            digest.update(block)
    return digest.hexdigest()


def faults(folder, names=tuple(FILES)):
    """What is not the pinned file in the folder."""
    bad = []
    for name in names:
        path = pathlib.Path(folder, name)
        found = sha256(path) if path.is_file() else "no file"
        if found != FILES[name]:
            bad.append("%s: %s, not %s" % (path, found, FILES[name]))
    return bad


def get(folder):
    folder = pathlib.Path(folder)
    if folder.is_dir():
        if not faults(folder) and sorted(os.listdir(folder)) == sorted(FILES):
            print("the shader compilers of SDK %s: kept from an earlier run, every file as pinned" % VERSION)
            return
        print("the kept shader compilers are not the pinned ones: fetched again")
        shutil.rmtree(folder)
    folder.parent.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory(dir=folder.parent, prefix=".sdk-") as work:
        archive = os.path.join(work, "sdk.nupkg")
        subprocess.run(["curl", "-fsSL", "--retry", "3", "--retry-all-errors", "--connect-timeout", "30", "--speed-limit", "10240",
                        "--speed-time", "60", "-o", archive, URL], check=True)
        if sha256(archive) != ARCHIVE_SHA256:
            raise Wrong("%s is not the pinned package: SHA-256 %s, not %s" % (URL, sha256(archive), ARCHIVE_SHA256))
        out = pathlib.Path(work, "out")
        out.mkdir()
        with zipfile.ZipFile(archive) as package:
            for name in FILES:
                with package.open(INSIDE + name) as data, open(out / name, "wb") as to:
                    shutil.copyfileobj(data, to)
        bad = faults(out)
        if bad:
            raise Wrong("the package holds other files:\n" + "\n".join(bad))
        shutil.copytree(out, folder)
    print("the shader compilers of SDK %s: fetched, the package and every file as pinned" % VERSION)


def use(build):
    """A build that took another compiler (CMake finds the machine's own when it is given none) is refused."""
    cache = pathlib.Path(build, "CMakeCache.txt").read_text(encoding="utf-8", errors="replace")
    bad = []
    for variable, names in PARTS.items():
        found = re.search(r"^%s:[A-Z]+=(.+)$" % variable, cache, re.M)
        if not found:
            bad.append("CMakeCache.txt names no %s" % variable)
            continue
        path = pathlib.Path(found.group(1).strip())
        if path.name.lower() != names[0]:
            bad.append("%s is %s" % (variable, path))
        bad += faults(path.parent, names)
    if bad:
        raise Wrong("%s does not compile its shaders with the pinned SDK %s:\n%s" % (build, VERSION, "\n".join(bad)))
    shutil.copyfile(path.parent / "d3dcompiler_47.dll", pathlib.Path(build, "d3dcompiler_47.dll"))
    print("%s compiles its shaders with the pinned SDK %s" % (build, VERSION))


def main(args):
    if len(args) != 2 or args[0] not in ("get", "check", "use"):
        sys.exit(__doc__.split("\n\n")[1])
    try:
        if args[0] == "get":
            get(args[1])
        elif args[0] == "use":
            use(args[1])
        elif faults(args[1]):
            raise Wrong("\n".join(faults(args[1])))
        else:
            print("%s: the pinned shader compilers of SDK %s" % (args[1], VERSION))
    except (Wrong, OSError, KeyError, subprocess.CalledProcessError, zipfile.BadZipFile) as wrong:
        sys.exit("windows_shader_compilers.py: %s" % wrong)


if __name__ == "__main__":
    main(sys.argv[1:])
