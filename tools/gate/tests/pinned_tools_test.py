"""pinned_tools_test.py: what GitHub's jobs fetch, keep between runs and hand to a build is the pinned thing each time.

python -X utf8 -I tools/gate/tests/pinned_tools_test.py

The scripts the workflows' shared steps run (.github/actions), each on stand-in files with a stand-in download, and each shown
refusing or throwing away what is not pinned:
- tools/llvm_toolchain.py: LLVM kept from an earlier run, damaged there, with a file more, or wrong from the network;
- tools/windows_shader_compilers.py: dxc and fxc in the same four ways, and a CMake build folder that took other compilers;
- tools/pinned_download.sh: the same for a single file, and a digest that is none;
- tools/ci_cache.py: a kept crate that is not Cargo.lock's; what a compiler cache is saved for, and what is dropped from it;
- tools/fetch_commit.sh: the commit it was asked for, no branch's name, and never into a repository that is there;
- tools/denoiser_plan.py: the plug-in is left out only when nothing that goes into it changed, and built when that cannot be told.
Nothing here reaches the network.
"""
import contextlib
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

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools"))
import ci_cache  # noqa: E402
import denoiser_plan  # noqa: E402
import llvm_toolchain  # noqa: E402
import windows_shader_compilers as shaders  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def quiet(call, *args):
    """(its result or its exception, what it printed)."""
    said = io.StringIO()
    with contextlib.redirect_stdout(said):
        try:
            done = call(*args)
        except (Exception, SystemExit) as wrong:  # noqa: BLE001: the test looks at which
            done = wrong
    return done, said.getvalue()


def bash():
    for candidate in (r"C:\Program Files\Git\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if pathlib.Path(candidate).is_file():
            return candidate
    return "bash"


class Network:
    """Stands in for a module's subprocess: curl gives the planted bytes, and is counted."""
    CalledProcessError = subprocess.CalledProcessError

    def __init__(self, data):
        self.data, self.fetches = data, 0

    def run(self, command, **_):
        assert command[0] == "curl", command
        line = " ".join(command)
        check("--retry-all-errors" in command and "--connect-timeout 30 --speed-limit 10240 --speed-time 60" in line, "a download that stalls is given up: %s" % line)
        self.fetches += 1
        pathlib.Path(command[command.index("-o") + 1]).write_bytes(self.data)


def kept_each_way(name, module, wrong, good, bad, folder, damage):
    """get() on an empty folder, a right one, a damaged one, one with a file more, and with a network that gives something else."""
    for case, before, data, fetches, right in (
            ("nothing kept", None, good, 1, True), ("kept as pinned", "keep", good, 0, True), ("kept and damaged", "damage", good, 1, True),
            ("kept with a file more", "more", good, 1, True), ("another file from the network", None, bad, 1, False),
            ("damaged, and another file from the network", "damage", bad, 1, False)):
        if before is None:
            shutil.rmtree(folder, ignore_errors=True)
        elif before == "damage":
            damage(folder)
        elif before == "more":
            (folder / "more.txt").write_bytes(b"more")
        module.subprocess = network = Network(data)
        done, said = quiet(module.get, str(folder))
        whole = folder.is_dir() and quiet(module.main, ["check", str(folder)])[0] is None
        check(network.fetches == fetches, "%s, %s: %d downloads, not %d: %s" % (name, case, network.fetches, fetches, said))
        check((done is None and whole) if right else (isinstance(done, wrong) and not folder.exists()), "%s, %s: %r %s" % (name, case, done, said))
        if not right:
            module.subprocess = Network(good)
            quiet(module.get, str(folder))
    module.subprocess = subprocess


with tempfile.TemporaryDirectory(prefix="pinned-tools-") as root:
    root = pathlib.Path(root)

    # ---- tools/llvm_toolchain.py: an archive as LLVM packs it, with files the builds do not use
    def llvm_archive(clang):
        data = io.BytesIO()
        with tarfile.open(fileobj=data, mode="w:xz") as packed:
            for path, body, mode in (("bin/clang" + EXE, clang, 0o755), ("bin/llvm-config" + EXE, b"config", 0o755), ("bin/opt" + EXE, b"not used", 0o755),
                                     ("lib/clang/22/include/stddef.h", b"#pragma once\n", 0o644), ("lib/libLLVMCore.a", b"not used", 0o644)):
                info = tarfile.TarInfo("LLVM-9.9.9/" + path)
                info.size, info.mode = len(body), mode
                packed.addfile(info, io.BytesIO(body))
        return data.getvalue()

    system = llvm_toolchain.platform.system()
    llvm_toolchain.this_system = lambda: "windows" if system == "Windows" else "linux"
    EXE = ".exe" if system == "Windows" else ""
    archive = llvm_archive(b"the compiler")
    (root / "a.tar.xz").write_bytes(archive)
    llvm_toolchain.PINS[("9.9.9", llvm_toolchain.this_system())] = llvm_toolchain.unpack(str(root / "a.tar.xz"), None, llvm_toolchain.this_system())
    os.environ["LLVM_VERSION"] = "9.9.9"
    variable = "LLVM_SHA256_" + llvm_toolchain.this_system().upper()
    os.environ[variable] = sha(archive)
    folder = root / "llvm"
    kept_each_way("llvm_toolchain.py", llvm_toolchain, llvm_toolchain.Wrong, archive, llvm_archive(b"another compiler"), folder,
                      lambda f: (f / "bin" / ("clang" + EXE)).write_bytes(b"the compiler, changed"))
    check(not (folder / "bin" / ("opt" + EXE)).exists() and not (folder / "lib" / "libLLVMCore.a").exists() and (folder / "lib/clang/22/include/stddef.h").is_file(),
          "llvm_toolchain.py keeps the used part alone")
    # The archive's own SHA-256 right, its files not the pinned ones: the workflow's pin was moved and the tool's was not.
    shutil.rmtree(folder, ignore_errors=True)
    other = llvm_archive(b"another compiler")
    os.environ[variable] = sha(other)
    llvm_toolchain.subprocess = Network(other)
    done, _ = quiet(llvm_toolchain.get, str(folder))
    check(isinstance(done, llvm_toolchain.Wrong) and not folder.exists(), "planted: an archive whose files are not the pinned ones is refused: %r" % done)
    os.environ["LLVM_VERSION"] = "9.9.8"
    done, _ = quiet(llvm_toolchain.get, str(folder))
    check(isinstance(done, llvm_toolchain.Wrong), "planted: a version with no digest is refused: %r" % done)
    llvm_toolchain.subprocess = subprocess

    # ---- tools/windows_shader_compilers.py
    def package(dxc):
        data = io.BytesIO()
        with zipfile.ZipFile(data, "w") as packed:
            for name in shaders.FILES:
                packed.writestr(shaders.INSIDE + name, dxc if name == "dxcompiler.dll" else name.encode())
            packed.writestr("c/bin/other/x64/dxc.exe", b"not taken")
        return data.getvalue()

    real = dict(shaders.FILES)
    check(sorted(real) == ["d3dcompiler_47.dll", "dxc.exe", "dxcompiler.dll", "dxil.dll", "fxc.exe"] and all(len(d) == 64 for d in real.values())
          and sorted(shaders.PARTS["GALAXY_DXC"] + shaders.PARTS["GALAXY_FXC"]) == sorted(real), "the five files of the two compilers are pinned")
    good = package(b"the compiler")
    shaders.FILES.update({name: sha(b"the compiler" if name == "dxcompiler.dll" else name.encode()) for name in real})
    shaders.ARCHIVE_SHA256 = sha(good)
    folder = root / "shader-compilers"
    kept_each_way("windows_shader_compilers.py", shaders, shaders.Wrong, good, package(b"another compiler"), folder,
                      lambda f: (f / "dxcompiler.dll").write_bytes(b"the compiler, changed"))
    other = root / "other-sdk"
    other.mkdir()
    for name in shaders.FILES:
        (other / name).write_bytes(b"another SDK's " + name.encode())
    build = root / "build"
    build.mkdir()
    for what, dxc, fxc, right in (("the pinned ones", folder / "dxc.exe", folder / "fxc.exe", True), ("the runner's dxc", other / "dxc.exe", folder / "fxc.exe", False),
                                  ("the runner's fxc", folder / "dxc.exe", other / "fxc.exe", False), ("no dxc", None, folder / "fxc.exe", False)):
        lines = ["GALAXY_DXC_SPIRV:FILEPATH="] + (["GALAXY_DXC:FILEPATH=%s" % dxc.as_posix()] if dxc else []) + ["GALAXY_FXC:FILEPATH=%s" % fxc.as_posix()]
        (build / "CMakeCache.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")
        (build / "d3dcompiler_47.dll").unlink(missing_ok=True)
        done, said = quiet(shaders.main, ["use", str(build)])
        taken = (build / "d3dcompiler_47.dll").is_file() and (build / "d3dcompiler_47.dll").read_bytes() == b"d3dcompiler_47.dll"
        check((done is None and taken) if right else (isinstance(done, SystemExit) and done.code and not taken), "a build with %s: %r %s" % (what, done, said))
    shaders.FILES.update(real)

    # ---- tools/pinned_download.sh
    stand_in = root / "stand-in-curl"
    stand_in.mkdir()
    (stand_in / "curl").write_text('#!/bin/sh\necho x >> "$COUNT"\necho "$*" >> "$COUNT.args"\n'
                                   # A slow network: no transfer reaches 1 MB/s, and part of the file is left behind.
                                   'case "$SLOW $*" in "1 "*"--speed-limit 1000000 "*) while [ "$1" != -o ]; do shift; done; echo part > "$2"; exit 28 ;; esac\n'
                                   'while [ $# -gt 0 ]; do [ "$1" = -o ] && { cp "$GIVEN" "$2"; exit 0; }; shift; done; exit 1\n',
                                   encoding="utf-8", newline="\n")
    (stand_in / "curl").chmod(0o755)
    keeps, given, count, out = root / "downloads", root / "given", root / "count", root / "out.bin"
    keeps.mkdir()
    want = sha(b"the file")
    for case, held, network, pin, fetches, right in (
            ("nothing kept", None, b"the file", want, 1, True), ("kept as pinned", b"the file", b"none", want, 0, True),
            ("kept and damaged", b"the fill", b"the file", want, 1, True), ("another file from the network", None, b"a page", want, 1, False),
            ("both wrong", b"the fill", b"a page", want, 1, False), ("a digest that is none", None, b"the file", "latest", 0, False),
            ("a slow network", None, b"the file", want, 2, True), ("a slow network and another file", None, b"a page", want, 2, False)):
        for old in (keeps / want, out, count, root / "count.args"):
            old.unlink(missing_ok=True)
        out.write_bytes(b"left from before")
        if held is not None:
            (keeps / want).write_bytes(held)
        given.write_bytes(network)
        env = dict(os.environ, NEBULA_DOWNLOADS=keeps.as_posix(), GIVEN=given.as_posix(), COUNT=count.as_posix(), STAND_IN=str(stand_in), SLOW="1" if case.startswith("a slow") else "0")
        guard = ('PATH="$(cygpath -u "$STAND_IN" 2>/dev/null || echo "$STAND_IN"):$PATH"; '
                 'case "$(command -v curl)" in */stand-in-curl/curl) ;; *) echo "the stand-in curl is not the one found"; exit 99 ;; esac; ')
        done = subprocess.run([bash(), "-c", guard + 'sh "$0" "$@"', (TREE / "tools" / "pinned_download.sh").as_posix(), "https://x.test/file", pin, out.as_posix()],
                              env=env, capture_output=True, text=True)
        asked = len(count.read_text().split()) if count.is_file() else 0
        given_to_curl = (root / "count.args").read_text().splitlines() if asked else []
        check(all("--retry-all-errors --connect-timeout 30" in line for line in given_to_curl) and
              (len(given_to_curl) < 2 or "--speed-limit 10240 --speed-time 60" in given_to_curl[-1]),
              "pinned_download.sh, %s: a connection or a stalled transfer is given up: %r" % (case, given_to_curl))
        whole = out.is_file() and out.read_bytes() == b"the file"
        kept = (keeps / want).is_file()
        check(asked == fetches and ((done.returncode == 0 and whole and kept) if right else (done.returncode not in (0, 99) and not whole and not kept)),
              "pinned_download.sh, %s: exit %d, %d downloads: %s" % (case, done.returncode, asked, (done.stdout + done.stderr)[-200:]))

    # ---- tools/ci_cache.py crates
    lock = root / "Cargo.lock"
    lock.write_text('version = 4\n\n[[package]]\nname = "mine"\nversion = "1.0.0"\n\n[[package]]\nname = "one"\nversion = "1.2.3"\nsource = "registry"\n'
                    'checksum = "%s"\n\n[[package]]\nname = "two"\nversion = "0.1.0"\nsource = "registry"\nchecksum = "%s"\n' % (sha(b"one"), sha(b"two")), encoding="utf-8")
    crates = root / "cargo" / "registry" / "cache" / "index.crates.io-1"
    crates.mkdir(parents=True)
    for name, body in (("one-1.2.3.crate", b"one"), ("two-0.1.0.crate", b"two, changed"), ("three-3.0.0.crate", b"three")):
        (crates / name).write_bytes(body)
    done, said = quiet(ci_cache.crates, root / "cargo", lock)
    check(done == (1, 2) and [p.name for p in crates.iterdir()] == ["one-1.2.3.crate"], "a kept crate that is not Cargo.lock's is deleted: %r %s" % (done, said))
    lock.write_text("version = 4\n", encoding="utf-8")
    check(isinstance(quiet(ci_cache.crates, root / "cargo", lock)[0], SystemExit), "planted: a Cargo.lock that names no crate is refused")

    # ---- tools/ci_cache.py opened, closing
    BIG = 1000
    # Behind GitHub's word for how the job ended: a cancelled one keeps nothing, a failed one drops nothing (the entry half a build used was
    # what the next run found, 12-27).
    for case, kept, used, new, worth, left, *ended in (
            ("a build of nothing new", 20, 20, 0, False, 20), ("a build with much new", 20, 20, 5, True, 25), ("a build with one file new", 40, 40, 1, False, 41),
            ("much that no build uses", 20, 10, 0, True, 10), ("the first build", 0, 0, 6, True, 6), ("a build that compiled nothing", 20, 0, 0, False, 20),
            ("no build at all", 0, 0, 0, False, 0),
            ("a cancelled build that used half", 20, 10, 5, False, 25, "cancelled"), ("a cancelled first build", 0, 0, 6, False, 6, "cancelled"),
            ("a failed build that used half", 20, 10, 0, False, 20, "failure"), ("a failed build with much new", 20, 10, 5, True, 25, "failure"),
            # Another compiler or version in every command: not one kept file is used, and the new ones must be saved (order 13).
            ("a build of misses alone", 20, 0, 6, True, 26), ("a failed build of misses alone", 20, 0, 6, True, 26, "failure"),
            ("a cancelled build of misses alone", 20, 0, 6, False, 26, "cancelled")):
        temp = pathlib.Path(tempfile.mkdtemp(dir=root))
        cache = temp / "sccache"
        for i in range(kept):
            (cache / "a").mkdir(parents=True, exist_ok=True)
            (cache / "a" / ("k%d" % i)).write_bytes(b"x" * BIG)
            os.utime(cache / "a" / ("k%d" % i), (1e9, 1e9))
        quiet(ci_cache.opened, temp)
        mark = (temp / "ci-cache-opened").stat().st_mtime + 1
        for i in range(used):
            os.utime(cache / "a" / ("k%d" % i), (mark, mark))
        for i in range(new):
            (cache / "b").mkdir(parents=True, exist_ok=True)
            (cache / "b" / ("n%d" % i)).write_bytes(b"x" * BIG)
            os.utime(cache / "b" / ("n%d" % i), (mark, mark))
        done, said = quiet(ci_cache.closing, temp, *(ended or ["success"]))
        have = sum(1 for p in cache.rglob("*") if p.is_file()) if cache.is_dir() else 0
        check(isinstance(done, tuple) and done[0] == worth and have == left, "the compiler cache after %s: %r, %d files: %s" % (case, done, have, said))
        check(isinstance(quiet(ci_cache.closing, temp, "")[0], SystemExit), "planted: a job that does not say how it ended is refused")

    # The run after the save of a build of misses alone: it hits what was new, and what no build reads any more goes.
    temp = pathlib.Path(tempfile.mkdtemp(dir=root))
    for name in ["old%d" % i for i in range(20)] + ["new%d" % i for i in range(6)]:
        (temp / "sccache" / "a").mkdir(parents=True, exist_ok=True)
        (temp / "sccache" / "a" / name).write_bytes(b"x" * BIG)
        os.utime(temp / "sccache" / "a" / name, (1e9, 1e9))
    quiet(ci_cache.opened, temp)
    mark = (temp / "ci-cache-opened").stat().st_mtime + 1
    for i in range(6):
        os.utime(temp / "sccache" / "a" / ("new%d" % i), (mark, mark))
    done, said = quiet(ci_cache.closing, temp, "success")
    check(done[0] is True and sorted(p.name for p in (temp / "sccache").rglob("*") if p.is_file()) == ["new%d" % i for i in range(6)],
          "after a save of misses alone the hits drop the old: %r: %s" % (done, said))

    # ---- tools/ci_cache.py luma-opened, luma-closing
    for case, kept, taken, new, worth, left, *ended in (
            ("a build of nothing new", 20, 20, 0, False, 20), ("a build with much new", 20, 20, 5, True, 25),
            ("much that no build takes", 20, 10, 0, True, 10), ("a build of misses alone", 20, 0, 6, True, 26),
            ("the first build", 0, 0, 6, True, 6), ("a job that generated nothing", 20, 0, 0, False, 20),
            ("a failed build that took half", 20, 10, 0, False, 20, "failure"), ("a cancelled build", 20, 10, 5, False, 25, "cancelled")):
        temp = pathlib.Path(tempfile.mkdtemp(dir=root))
        cache = temp / "luma-cache" / "ab" / "abcd"
        cache.mkdir(parents=True)
        for i in range(kept):
            (cache / ("k%d.entry" % i)).write_bytes(b"x" * BIG)
            os.utime(cache / ("k%d.entry" % i), (1e9, 1e9))
        quiet(ci_cache.luma_opened, temp)
        mark = (temp / "ci-cache-luma-opened").stat().st_mtime + 1
        for name in ["k%d" % i for i in range(taken)] + ["n%d" % i for i in range(new)]:
            if name.startswith("n"):
                (cache / (name + ".entry")).write_bytes(b"x" * BIG)
            os.utime(cache / (name + ".entry"), (mark, mark))
        done, said = quiet(ci_cache.luma_closing, temp, *(ended or ["success"]))
        have = sum(1 for p in cache.iterdir())
        check(done == worth and have == left, "the row generator's cache after %s: %r, %d files: %s" % (case, done, have, said))

    # ---- tools/fetch_commit.sh, on a repository of this test's own
    clean = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    source = root / "source"

    def git(*command):
        return subprocess.run(["git", "-c", "user.name=test", "-c", "user.email=test@localhost", "-c", "core.autocrlf=false", *command],
                              cwd=source, env=clean, capture_output=True, text=True, check=True).stdout.strip()

    source.mkdir()
    git("init", "-q")
    git("config", "uploadpack.allowAnySHA1InWant", "true")
    for text in (b"one\n", b"two\r\n"):
        (source / "file.txt").write_bytes(text)
        git("add", "file.txt")
        git("commit", "-q", "--no-verify", "-m", "a commit")
    head, first = git("rev-parse", "HEAD"), git("rev-parse", "HEAD~1")
    for case, commit, target, right in (("the newest commit", head, "c1", b"two\r\n"), ("an older commit", first, "c2", b"one\n"), ("a branch's name", "main", "c3", None),
                                        ("a short commit", head[:12], "c4", None), ("a commit that is not there", "0" * 40, "c5", None), ("a folder that is there", head, "c1", None)):
        at = root / target
        done = subprocess.run([bash(), "-c", 'sh "$0" "$@"', (TREE / "tools" / "fetch_commit.sh").as_posix(), source.resolve().as_uri(), commit, at.as_posix()],
                              cwd=root, env=clean, capture_output=True, text=True)
        said = (done.stdout + done.stderr)[-200:]
        if right is None:
            check(done.returncode != 0, "planted: %s is refused: %s" % (case, said))
        else:
            count = subprocess.run(["git", "rev-list", "--count", "HEAD"], cwd=at, env=clean, capture_output=True, text=True).stdout.strip()
            check(done.returncode == 0 and (at / "file.txt").read_bytes() == right and count == "1", "%s, without its history: %d %s %s" % (case, done.returncode, count, said))

    # ---- tools/denoiser_plan.py: this tree's own files, then each part changed
    def show(path):
        return (TREE / path).read_text(encoding="utf-8").replace("\r\n", "\n")

    def planned(changed=None, old="", new="", folder="tree 1"):
        def text(path):
            data = show(path)
            if path == changed:
                assert old in data, (path, old)
                return data.replace(old, new)
            return data
        return denoiser_plan.parts(text, lambda path: folder)

    now = planned()
    release = ".github/workflows/release.yml"
    abi = "runtime/include/galaxy/render/rt/rt_nrd_abi.h"
    check(abi in now and planned() == now, "the plug-in's parts are read: %s" % sorted(now))
    for what, change in (("its folder", dict(folder="tree 2")), ("the compiler's pin", dict(changed=release, old="  DXC_SHA256: ad31", new="  DXC_SHA256: bd31")),
                         ("SPIRV-Cross's pin", dict(changed="tools/fetch_build_deps.sh", old="be66d261", new="ce66d261")),
                         ("the runtime's header", dict(changed=abi, old="#define NEBULA_NRD_ABI_VERSION 1u", new="#define NEBULA_NRD_ABI_VERSION 2u")),
                         ("the Windows job's build", dict(changed=release, old="cmake -S tools/nrd_plugin -B \"$temp/nrd\" -G Ninja -DCMAKE_BUILD_TYPE=Release",
                                                          new="cmake -S tools/nrd_plugin -B \"$temp/nrd\" -G Ninja -DCMAKE_BUILD_TYPE=MinSizeRel")),
                         ("the Mac's oldest system", dict(changed=release, old="-DCMAKE_OSX_DEPLOYMENT_TARGET=14.0", new="-DCMAKE_OSX_DEPLOYMENT_TARGET=15.0")),
                         ("the Linux runner", dict(changed=release, old="          - system: linux64\n            runner: ubuntu-24.04", new="          - system: linux64\n            runner: ubuntu-26.04"))):
        check(planned(**change) != now, "planted: a change of %s has the plug-in built" % what)
    for what, change in (("a pin of the Linux package", dict(changed=release, old="APPIMAGETOOL_VERSION: '1.9.1'", new="APPIMAGETOOL_VERSION: '1.9.2'")),
                         ("how the pinned compiler is fetched", dict(changed=release, old="        uses: ./.github/actions/dxc\n", new="        uses: ./.github/actions/dxc2\n")),
                         ("the time a job may take", dict(changed=release, old="    timeout-minutes: 60\n", new="    timeout-minutes: 61\n"))):
        check(planned(**change) == now, "a change of %s does not" % what)

    def decided(why, *more):
        said = root / "outputs.txt"
        said.write_text("", encoding="utf-8")
        os.environ["GITHUB_OUTPUT"], sys.argv = str(said), ["denoiser_plan.py", "--repo", "o/r", "--work", str(root / "plan"), *more]
        real_reasons, denoiser_plan.reasons = denoiser_plan.reasons, why
        quiet(denoiser_plan.main)
        denoiser_plan.reasons = real_reasons
        del os.environ["GITHUB_OUTPUT"]
        return said.read_text(encoding="utf-8").strip()

    def untold(*_):
        raise denoiser_plan.Untold("gh: no answer")

    # The release's commit is fetched as GH_TOKEN, the token on no command line; a download that broke off is tried again.
    with_token = denoiser_plan.signed_in({"GH_TOKEN": "secret", "GIT_CONFIG_COUNT": "1"})
    check(with_token["GIT_CONFIG_COUNT"] == "2" and with_token["GIT_CONFIG_KEY_1"] == "http.https://github.com/.extraheader"
          and with_token["GIT_CONFIG_VALUE_1"] == "AUTHORIZATION: basic eC1hY2Nlc3MtdG9rZW46c2VjcmV0", "git is given the token: %r" % sorted(with_token))
    check(denoiser_plan.signed_in({"PATH": "x"}) == {"PATH": "x"}, "and nothing without one")
    calls = []

    def flaky(times):
        def run(*command, **how):
            calls.append((command, how))
            if len(calls) <= times:
                raise denoiser_plan.Untold("broke off")
            return "done"
        return run

    real_run, real_time = denoiser_plan.run, denoiser_plan.time
    denoiser_plan.time = type("NoWait", (), {"sleep": staticmethod(lambda seconds: None)})
    denoiser_plan.run = flaky(2)
    check(quiet(denoiser_plan.tried, "gh", "release", "download")[0] == "done" and len(calls) == 3, "a download that broke off twice: %d" % len(calls))
    calls.clear()
    denoiser_plan.run = flaky(3)
    check(isinstance(quiet(denoiser_plan.tried, "gh")[0], denoiser_plan.Untold) and len(calls) == 3, "planted: one that keeps failing is told: %d" % len(calls))
    # reasons(): every download and the fetch go through the tries, the fetch with the token.
    calls.clear()
    seen = []
    denoiser_plan.run = lambda *command, **how: ("https://github.com/o/r/releases/download/v1/x.zip" if "list" in command else "")
    real_tried, denoiser_plan.tried = denoiser_plan.tried, lambda *command, **how: seen.append((command, how))
    real_at, denoiser_plan.at_commit = denoiser_plan.at_commit, lambda *_: {}
    os.environ["GH_TOKEN"], had = "secret", os.environ.get("GH_TOKEN")
    denoiser_plan.CLEAN["GH_TOKEN"], clean_had = "secret", denoiser_plan.CLEAN.get("GH_TOKEN")
    quiet(denoiser_plan.reasons, "o/r", root / "reasons")
    check([c[:3] for c, _ in seen[:-1]] == [("gh", "release", "download")] * 3 and "fetch" in seen[-1][0]
          and "GIT_CONFIG_VALUE_0" in seen[-1][1].get("environment", {}) and not any("secret" in str(part) for c, _ in seen for part in c),
          "the downloads and the fetch are tried again, the fetch signed in: %r" % [c for c, _ in seen])
    for mapping, was in ((os.environ, had), (denoiser_plan.CLEAN, clean_had)):
        mapping.pop("GH_TOKEN") if was is None else mapping.__setitem__("GH_TOKEN", was)
    denoiser_plan.run, denoiser_plan.time, denoiser_plan.tried, denoiser_plan.at_commit = real_run, real_time, real_tried, real_at

    check(decided(lambda *_: []) == "build=false", "nothing changed: the plug-in is not built")
    check(decided(lambda *_: ["tools/nrd_plugin is not what it was"]) == "build=true", "planted: something changed: it is built")
    check(decided(untold) == "build=true", "planted: it cannot be told: it is built")
    check(decided(lambda *_: [], "--rebuild") == "build=true", "rebuild denoiser: it is built")

if failures:
    print("pinned_tools_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("pinned_tools_test.py: pass")
