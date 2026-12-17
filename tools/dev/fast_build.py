# SPDX-License-Identifier: GPL-3.0-only
"""One command from an edit to a folder the harness can run. Windows, standard library only.

    fast_build.py --tree TREE --root ROOT --out RESULT.json [--profile release|dev] [--bin BIN [--renderers d3d12,vulkan]]
                  [--targets T1 T2 ...] [--host NAME] [--jobs N] [--deps DIR] [--ninja EXE]

It builds in ROOT (game: the game modules, clang; msvc: the programs and the unit tests; cargo: the importer), asks ninja and
cargo for the named targets only, and puts into BIN the files whose content changed. BIN is what tools/lumacore/luma_test.py
runs. A target is a program or library of either folder by its CMake name, `luma-test` or `nebula-import`; --bin adds the
ones a run needs. ROOT is kept between builds and belongs to one tree.

release  the gate's settings (tools/gate/build_windows.ps1).
dev      the same without optimization across source files in the programs (NEBULA_HOST_IPO=OFF): a link takes one or two
         seconds in place of 20 to 27. The importer is compiled in parts kept between builds (CARGO_INCREMENTAL). Its
         speed is not the release's. The result says `local_only`, and a release never takes such a build.

RESULT.json is `nebula-build/1` (orchestrator INTERFACE.md section 7). `state`: `built`; `failed`, a fault of the source (a
compiler or linker said so); `env`, a fault of the machine, of a setting or of this folder (a full drive, a program that runs
and cannot be replaced, a compiler that changed, a tree edited while it was built). Exit 0, 1 and 2. A target asked for and
not made is never `built`. This takes no machine lock: whoever starts it holds the machine (fleet.py), and a build started
by hand waits while a speed measure runs (tools/gate/measure_wait.py), as build_windows.ps1 does.

What ninja and cargo cannot see is checked here: a source put back with an older time (a copy that keeps times) is given
the time of now, since both compare times alone; a compiler replaced in its place, a ROOT of another tree and a BIN holding
files this did not put there are refused; the tree is hashed before and after. Two things stay unseen: a source changed by a
program that gives it the same length and the same time (git does not see it either), and a source edited while a build runs
that is then ended by force, and put back with its old time."""
import argparse
import concurrent.futures
import hashlib
import json
import os
import pathlib
import re
import shutil
import socket
import subprocess
import sys
import time
import traceback

SCHEMA = "nebula-build/1"


def placed(folder):
    """A folder of NebulaWork: on D:, or on C: on a machine that has it there (Icarus)."""
    return next((d + folder for d in ("D:", "C:") if os.path.isdir(d + folder)), "D:" + folder)


LLVM = "C:/Program Files/LLVM/bin"
FFX = placed("/NebulaWork/deps/ffx-fg/FidelityFX-SDK-1.1.4")
DXC = placed("/NebulaWork/build/luma-bins/lh7/dxc")
VSWHERE = "Microsoft Visual Studio/Installer/vswhere.exe"
EXES = {"d3d12": "Nebula", "vulkan": "NebulaVk", "d3d11": "NebulaD11"}
GAME_TARGETS = ("smg_game", "smg_game_plain")
# Where the everyday targets go, so that ninja is not asked (0.1 to 0.4 s a question); it refuses a name that is none of its own.
KNOWN = {"smg_game": ("game", "smg_game.dll"), "smg_game_plain": ("game", "smg_game_plain.dll"),
         "nebula_test_extension": ("msvc", "nebula_test_extension.dll"), **{e: ("msvc", e + ".exe") for e in EXES.values()}}
LUMA_FACTS = ("luma_types/luma_types.json", "luma_types/luma_functions.json", "luma_types/luma_numbers.json",
              "luma_types/luma_services.json", "smg_game.luma-placement.json", "smg_game.luma-self.json")
# What a failed job says when the machine is at fault and not the source.
MACHINE_FAULT = re.compile(
    r"LNK1104|LNK1168|LNK1201|C1060|C1076|C1085|C1090|C1902|C3859|D8050|No space left|not enough space|disk full|out of memory|"
    r"paging file|Permission denied|Access is denied|being used by another process|sccache: error|0xC0000142|-1073741502", re.I)
# What only a source can cause: a compiler's or a linker's own diagnostic of the text it was given.
SOURCE_FAULT = re.compile(r" error C(?!1060|1076|1085|1090|1902|3859)\d|error LNK(?!1104|1168|1201)\d|: error: ")


class Env(Exception):
    """A fault of the machine, a setting or the folder."""


class Failed(Exception):
    """A fault of the source."""


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        while chunk := f.read(1 << 20):
            digest.update(chunk)
    return digest.hexdigest()


def write_json(path, value):
    path = pathlib.Path(path)
    path.parent.mkdir(parents=True, exist_ok=True)
    temp = path.with_name("%s.%d.tmp" % (path.name, os.getpid()))
    temp.write_text(json.dumps(value, indent=1) + "\n", encoding="utf-8", newline="\n")
    os.replace(temp, path)


def read_json(path, otherwise):
    try:
        return json.loads(pathlib.Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return otherwise


# --- The tree -----------------------------------------------------------------------------------------------------------

def git(tree, *args, data=None):
    env = {k: v for k, v in os.environ.items() if k.upper() not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE")}
    done = subprocess.run(["git", "-C", str(tree)] + list(args), input=data, capture_output=True, env=env)
    if done.returncode != 0:
        raise Env("git %s: %s" % (args[0], done.stderr.decode("utf-8", "replace").strip()[:300]))
    return done.stdout


class Tree:
    """The work tree as it is: the commit, what differs from it, and one hash of every file's content. Two trees with the
    same files have the same hash, committed or not."""

    def __init__(self, folder):
        self.folder = pathlib.Path(folder).resolve()
        top = pathlib.Path(git(self.folder, "rev-parse", "--show-toplevel").decode().strip()).resolve()
        if top != self.folder:
            raise Env("%s is not the top of a work tree (%s is): git's answers would be another tree's" % (self.folder, top))
        self.commit = git(self.folder, "rev-parse", "HEAD").decode().strip()
        blobs = {}
        for row in git(self.folder, "ls-tree", "-r", "-z", "HEAD").split(b"\0"):
            if row:
                facts, name = row.split(b"\t", 1)
                blobs[name] = facts.split()[2]
        self.changed = []
        # ls-files -v marks a file git was told not to look at (assume-unchanged, skip-worktree): its edits would be missed.
        hidden = [r[2:] for r in git(self.folder, "ls-files", "-v", "-z").split(b"\0") if r and (r[:1].islower() or r[:1] == b"S")]
        status = git(self.folder, "status", "--porcelain", "-z", "--no-renames", "--untracked-files=all").split(b"\0")
        names = [r[3:] for r in status if r] + hidden
        here = [n for n in names if os.path.isfile(os.path.join(os.fsencode(self.folder), n))]
        told = git(self.folder, "hash-object", "--stdin-paths", data=b"\n".join(here) + b"\n").split() if here else []
        if len(told) != len(here):
            raise Env("git hash-object answered for %d of %d files" % (len(told), len(here)))
        content = dict(zip(here, told))
        for name in names:
            if blobs.get(name) == content.get(name):
                continue
            self.changed.append(name.decode("utf-8", "replace"))
            if name in content:
                blobs[name] = content[name]
            else:
                blobs.pop(name, None)
        digest = hashlib.sha256()
        for name in sorted(blobs):
            digest.update(name + b"\0" + blobs[name] + b"\n")
        self.hash = digest.hexdigest()
        self.blobs = blobs


def freshen(tree, root):
    """ninja and cargo compare times alone: a file whose content changed while its time went back (or stayed) would be built
    as if it had not. Each such file gets the time of now. Returns their names, and what this build reads, which is kept
    before anything compiles: a build that ends red has made objects of these texts too."""
    before = read_json(root / "inputs.json", {})
    now, touched = {}, []
    for name, blob in tree.blobs.items():
        path = os.path.join(os.fsencode(tree.folder), name)
        try:
            at = os.stat(path)
        except OSError:
            continue
        text = name.decode("utf-8", "replace")
        was = before.get(text)
        if was is not None and was[0] != blob.decode() and at.st_mtime_ns <= was[1]:
            os.utime(path)
            at = os.stat(path)
            touched.append(text)
        now[text] = [blob.decode(), at.st_mtime_ns]
    return touched, now


def note_moved(tree, root, inputs):
    """Whether the tree was edited while it was built. An object may then hold a text nobody wrote down: each such file is
    noted as unknown, so that the next build reads it again whatever its time says."""
    after = Tree(tree.folder)
    if after.hash == tree.hash:
        return False
    for name in set(tree.blobs) | set(after.blobs):
        if tree.blobs.get(name) != after.blobs.get(name):
            inputs[name.decode("utf-8", "replace")] = ["", time.time_ns()]
    write_json(root / "inputs.json", inputs)
    return True


# --- The tools ----------------------------------------------------------------------------------------------------------

def find_vs():
    for base in (os.environ.get("ProgramFiles(x86)"), "C:/Program Files (x86)"):
        if base and os.path.isfile(os.path.join(base, VSWHERE)):
            said = subprocess.run([os.path.join(base, VSWHERE), "-latest", "-property", "installationPath"], capture_output=True, text=True)
            if said.stdout.strip():
                return pathlib.Path(said.stdout.strip())
    raise Env("no Visual Studio (vswhere names none)")


def build_environment(root, vs):
    """vcvars64.bat's environment, kept in ROOT (it takes 1.6 s): asked again when the batch file or the default tools change."""
    batch = vs / "VC/Auxiliary/Build/vcvars64.bat"
    default = vs / "VC/Auxiliary/Build/Microsoft.VCToolsVersion.default.txt"
    try:
        key = [str(batch), batch.stat().st_mtime_ns, default.read_text().strip(), os.environ.get("PATH", "")]
    except OSError as error:
        raise Env("the C++ tools are not installed: %s" % error)
    kept = read_json(root / "environment.json", {})
    if kept.get("key") == key:
        return kept["env"]
    clean = {k: v for k, v in os.environ.items() if k.upper() not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "CL", "_CL_", "LINK", "_LINK_")}
    said = subprocess.run('cmd /d /c "call "%s" >nul && set"' % batch, env=clean, capture_output=True, text=True, errors="replace").stdout
    env = dict(line.split("=", 1) for line in said.splitlines() if "=" in line and not line.startswith("="))
    if "INCLUDE" not in env:
        raise Env("vcvars64.bat gave no build environment")
    write_json(root / "environment.json", {"key": key, "env": env})
    return env


def tool_ids(env, paths):
    """Each compiler by its path, size and time, hashed again only when those moved."""
    ids = {}
    for name in paths:
        found = shutil.which(name, path=env.get("PATH") or env.get("Path"))
        if not found:
            raise Env("%s is not on this machine" % name)
        at = os.stat(found)
        ids[os.path.basename(name)] = [found, at.st_size, at.st_mtime_ns]
    return ids


def cache_values(folder):
    """CMakeCache.txt as {name: value}, {} for a folder never configured."""
    values = {}
    try:
        for line in (folder / "CMakeCache.txt").read_text(encoding="utf-8", errors="replace").splitlines():
            found = re.match(r"([^:#/][^:]*):[A-Z]+=(.*)$", line)
            if found:
                values[found.group(1)] = found.group(2)
    except OSError:
        pass
    return values


def same_path(a, b):
    return a.replace("\\", "/").lower().rstrip("/") == b.replace("\\", "/").lower().rstrip("/")


# --- Building -----------------------------------------------------------------------------------------------------------

class Folder:
    """One CMake folder of ROOT."""

    def __init__(self, name, source, root, settings, cmake, ninja, env, logs):
        self.name, self.source, self.at, self.settings = name, source, root / name, settings
        self.cmake, self.ninja, self.env, self.logs = cmake, ninja, env, logs

    def configure(self, rules):
        """Configures when the folder is new, or its settings or the tree's CMake files (`rules`, one hash of them) are not
        what it was configured with; True when it did. It then starts from an empty cache: an option this call does not name
        (an earlier --deps), or one whose default a commit changed, would otherwise stay as it was. The objects stay, and
        ninja makes again those whose command changed."""
        have = cache_values(self.at)
        record = self.at / "fast-build-configured.json"
        if have and not same_path(have.get("CMAKE_HOME_DIRECTORY", ""), str(self.source)):
            raise Env("%s was configured for %s, not %s: give each tree its own --root" % (self.at, have.get("CMAKE_HOME_DIRECTORY"), self.source))
        if have.get("CMAKE_MAKE_PROGRAM"):
            # Another ninja drops the folder's log (1.12 takes 1.11's for too old, even asked only to list): the folder's own, always.
            self.ninja = have["CMAKE_MAKE_PROGRAM"]
            if not os.path.isfile(self.ninja):
                raise Env("%s was configured with %s, which is gone" % (self.at, self.ninja))
        whole = have and (self.at / "build.ninja").is_file()
        was = read_json(record, {})
        if whole and was.get("settings") == self.settings and was.get("rules") == rules and \
                all(have.get(k) == v for k, v in was.get("cache", {"": ""}).items()):
            return False
        (self.at / "CMakeCache.txt").unlink(missing_ok=True)
        self.at.mkdir(parents=True, exist_ok=True)
        command = [self.cmake, "-S", str(self.source), "-B", str(self.at), "-G", "Ninja", "-DCMAKE_MAKE_PROGRAM=" + self.ninja]
        log = self.logs / (self.name + ".configure.log")
        with open(log, "w", encoding="utf-8") as f:
            done = subprocess.run(command + ["-D%s=%s" % item for item in self.settings.items()], env=self.env, stdout=f, stderr=subprocess.STDOUT)
        if done.returncode != 0:
            (self.at / "CMakeCache.txt").unlink(missing_ok=True)
            raise Failed("%s: cmake exit %d: %s" % (self.name, done.returncode, tail(log)))
        write_json(record, {"settings": self.settings, "rules": rules, "cache": cache_values(self.at)})
        return True

    def output_of(self, target):
        """The file a target makes, or None when this folder has no such target. A name that makes no file is refused."""
        said = subprocess.run([self.ninja, "-C", str(self.at), "-t", "query", target], env=self.env, capture_output=True, text=True, errors="replace")
        if said.returncode != 0:
            return None
        inputs = re.findall(r"^    ([^|\s].*)$", said.stdout.split("  outputs:")[0], re.M)
        files = [i for i in inputs if os.path.splitext(i)[1].lower() in (".exe", ".dll", ".lib")]
        if re.search(r"^  input: phony$", said.stdout, re.M) and len(files) == 1:
            return self.at / files[0]
        raise Env("%s names no one program or library of %s" % (target, self.at))

    def rows(self):
        found = {}
        try:
            for line in (self.at / ".ninja_log").read_text(encoding="utf-8", errors="replace").splitlines()[1:]:
                parts = line.split("\t")
                if len(parts) == 5:
                    found[parts[3]] = parts
        except OSError:
            pass
        return found

    def build(self, targets, jobs):
        """Runs ninja. (seconds to the last compile's end, [(seconds, output)] of what ran, the log)"""
        before, log, start = self.rows(), self.logs / (self.name + ".build.log"), time.time()
        with open(log, "w", encoding="utf-8") as f:
            done = subprocess.run([self.ninja, "-C", str(self.at), "-j", str(jobs)] + targets, env=self.env, stdout=f, stderr=subprocess.STDOUT)
        ran, edges, last = {}, [], 0.0
        for output, row in self.rows().items():
            if before.get(output) != row:
                ran.setdefault((row[0], row[1], row[4]), output)
        for (begin, end, _), output in ran.items():
            edges.append((round((int(end) - int(begin)) / 1000, 2), output))
            if not output.lower().endswith((".exe", ".dll", ".lib")):
                last = max(last, int(end) / 1000)
        text = log.read_text(encoding="utf-8", errors="replace")
        if done.returncode != 0:
            raise judge(self.name, done.returncode, text, log)
        return {"start": start, "compiled": start + last, "edges": sorted(edges, reverse=True), "text": text}


def tail(log, lines=12):
    text = pathlib.Path(log).read_text(encoding="utf-8", errors="replace").splitlines()
    told = [line for line in text if re.search(r"error|FAILED", line)]
    return " | ".join(line.strip()[:240] for line in (told or text)[:lines])


def judge(name, code, text, log):
    """Whose fault a failed build is: the machine's when every failed job says so and none has a diagnostic of its source."""
    blocks = re.split(r"^FAILED:", text, flags=re.M)[1:]
    blocks = [re.split(r"^\[\d+/\d+\]", b, maxsplit=1, flags=re.M)[0] for b in blocks] or [text]
    machine = all(MACHINE_FAULT.search(b) and not SOURCE_FAULT.search(b) for b in blocks)
    return (Env if machine else Failed)("%s: exit %s, %d failed: %s" % (name, code, len(blocks), tail(log)))


def build_half(tree, root, logs):
    """The harness's game half (luma_test.c), as build_windows.ps1 builds it; kept while its command and every file it read are the same."""
    out, include = root / "luma-test.dll", tree.folder / "native/include"
    source = tree.folder / "tools/test_driver/luma_test/luma_test.c"
    command = [LLVM + "/clang.exe", "--target=x86_64-pc-windows-msvc", "-O2", "-shared", "-nostdlib", "-ffreestanding",
               "-fasynchronous-unwind-tables", "-std=c11", "-fno-stack-protector", "-fvisibility=hidden", "-fuse-ld=lld", "-Wl,/NOENTRY",
               "-Wl,/NOIMPLIB", "-Wall", "-Wextra", "-Werror", "-I", str(include), "-o", str(out), str(source)]
    kept = read_json(root / "luma-test.json", {})

    def state(files):
        return {str(f): sha256(f) if os.path.isfile(f) else "" for f in files}

    if kept.get("command") == command and out.is_file() and kept.get("out") == sha256(out) and kept.get("files") == state(kept.get("files", {})):
        return out
    log, deps = logs / "luma-test.log", root / "luma-test.d"
    with open(log, "w", encoding="utf-8") as f:
        done = subprocess.run(command, stdout=f, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        raise judge("luma-test", done.returncode, log.read_text(encoding="utf-8", errors="replace"), log)
    asks = command[:2] + ["-ffreestanding", "-std=c11", "-I", str(include), "-M", "-MF", str(deps), str(source)]
    listed = subprocess.run(asks, capture_output=True)
    if listed.returncode != 0:
        raise Env("clang -M gave no list for luma_test.c")
    text = deps.read_text(encoding="utf-8").replace("\\\n", " ").split(":", 1)[1]
    files = [p.replace("\\ ", " ") for p in re.split(r"(?<!\\)\s+", text.strip())]
    write_json(root / "luma-test.json", {"command": command, "files": state(files), "out": sha256(out)})
    return out


def build_importer(tree, root, env, logs, profile):
    log = logs / "cargo.log"
    env = dict(env, CARGO_TARGET_DIR=(root / "cargo").as_posix(), CARGO_INCREMENTAL="1" if profile == "dev" else "0")
    with open(log, "w", encoding="utf-8") as f:
        done = subprocess.run(["cargo", "build", "--release", "--locked", "--offline", "-p", "nebula-import", "--bin", "nebula-import", "--lib"],
                              cwd=tree.folder, env=env, stdout=f, stderr=subprocess.STDOUT)
    if done.returncode != 0:
        raise judge("nebula-import", done.returncode, log.read_text(encoding="utf-8", errors="replace"), log)
    return root / "cargo/release/nebula-import.exe"


# --- Putting the files in place -----------------------------------------------------------------------------------------

def files_of(folder, into):
    """{place in BIN: file} of a whole folder."""
    found, pending = {}, [(str(folder), into)]
    while pending:
        at, name = pending.pop()
        for entry in os.scandir(at):
            place = name + "/" + entry.name
            if entry.is_dir():
                pending.append((entry.path, place))
            else:
                found[place] = entry.path
    return found


def stage(plan, bin_folder):
    """Makes BIN hold exactly `plan` ({place: file}): copies what changed, by content, and removes what it put there before
    and no plan names now. What it holds is kept in stage.json; a file there that this did not put is refused, since a run
    could read it. (files copied, removed)"""
    bin_folder.mkdir(parents=True, exist_ok=True)
    record = bin_folder / "stage.json"
    kept = read_json(record, {"files": {}})["files"]
    # What a runner adds beside the programs: the pak a run is given, and this record.
    own = {"stage.json", "commit.txt", "pak.path"}
    here = {p.lstrip("/"): os.stat(f) for p, f in files_of(bin_folder, "").items()}
    strange = [p for p in here if p not in kept and p not in own and not p.endswith(".stage-tmp")]
    if strange:
        raise Env("%s holds %d files this did not put there (%s): name another --bin" % (bin_folder, len(strange), ", ".join(sorted(strange)[:4])))
    (bin_folder / "commit.txt").unlink(missing_ok=True)     # no commit is named while the folder is between two builds
    jobs, now = [], {}
    for place, source in plan.items():
        at, was, there = os.stat(source), kept.get(place), here.get(place)
        same = was and there and there.st_size == was["size"] and there.st_mtime_ns == was["put"]
        if same and was["from"] == str(source) and was["time"] == at.st_mtime_ns and was["size"] == at.st_size:
            now[place] = was
        else:
            jobs.append((place, source, was if same else None))
    copied = []

    def put(job):
        place, source, was = job
        at, digest = os.stat(source), sha256(source)
        target = bin_folder / place
        if was and was["sha256"] == digest:
            return place, dict(was, time=at.st_mtime_ns, **{"from": str(source)})
        target.parent.mkdir(parents=True, exist_ok=True)
        temp = str(target) + ".stage-tmp"
        shutil.copyfile(source, temp)
        if sha256(temp) != digest:
            raise Env("%s changed while it was copied" % source)
        os.replace(temp, target)
        copied.append(place)
        put_at = os.stat(target)
        return place, {"from": str(source), "size": put_at.st_size, "time": at.st_mtime_ns, "put": put_at.st_mtime_ns, "sha256": digest}

    # Until the end, the record says nothing of the files this may replace: a stage stopped half way copies them again.
    gone = [p for p in kept if p not in plan]
    doing = {job[0] for job in jobs}
    try:
        if jobs or gone:
            write_json(record, {"files": {p: (dict(kept[p], put=0) if p in doing else kept[p]) for p in kept} |
                                {p: {"from": "", "size": -1, "time": 0, "put": 0, "sha256": ""} for p in doing if p not in kept}})
        with concurrent.futures.ThreadPoolExecutor(8) as pool:
            now.update(pool.map(put, jobs))
        for place in gone:
            (bin_folder / place).unlink(missing_ok=True)
        for place in here:
            if place.endswith(".stage-tmp"):
                (bin_folder / place).unlink(missing_ok=True)
    except OSError as error:
        raise Env("%s: a file could not be put in place (a game that runs from it?): %s" % (bin_folder, error))
    if jobs or gone:
        write_json(record, {"files": now})
    return copied, gone, now


def bin_plan(root, renderers, dxc):
    game, msvc = root / "game", root / "msvc"
    plan = {name: game / name for name in ("smg_game.dll", "smg_game_plain.dll", "smg_game.luma-placement.json")}
    plan.update({EXES[r] + ".exe": msvc / (EXES[r] + ".exe") for r in renderers})
    plan["nebula_test_extension.dll"] = msvc / "nebula_test_extension.dll"
    plan["luma-test.dll"] = root / "luma-test.dll"
    plan["nebula-import.exe"] = root / "cargo/release/nebula-import.exe"
    plan["nebula_import.dll"] = root / "cargo/release/nebula_import.dll"
    plan["luma_types.json"] = game / LUMA_FACTS[0]
    plan["luma_services.json"] = game / "luma_types/luma_services.json"
    plan.update(files_of(game / "luma", "luma"))
    plan.update({"luma/" + os.path.basename(f): game / f for f in LUMA_FACTS})
    if (msvc / "D3D12").is_dir():
        plan.update(files_of(msvc / "D3D12", "D3D12"))
    plan.update(files_of(dxc, "dxc"))
    return plan


# --- The command --------------------------------------------------------------------------------------------------------

def settings_of(args, tree):
    """(the game folder's settings, the programs' folder's, why this is no release build)"""
    game = {"CMAKE_BUILD_TYPE": "Release", "CMAKE_C_COMPILER": LLVM + "/clang.exe", "CMAKE_CXX_COMPILER": LLVM + "/clang++.exe",
            "CMAKE_RC_COMPILER": LLVM + "/llvm-rc.exe", "NEBULA_PETARI_DIR": (tree.folder / "native/petari").as_posix(),
            "NEBULA_SANITIZE": "", "NEBULA_COVERAGE": "OFF"}
    msvc = {"CMAKE_BUILD_TYPE": "Release", "CMAKE_C_COMPILER": "cl", "CMAKE_CXX_COMPILER": "cl", "NEBULA_COVERAGE": "OFF",
            "NEBULA_VULKAN": "ON", "NEBULA_D3D11": "ON", "NEBULA_HOST_IPO": "ON", "FETCHCONTENT_SOURCE_DIR_FIDELITYFX_SDK": FFX,
            "NEBULA_EXTRA_CMAKE": (tree.folder / "tools/test_driver/test_driver.cmake").as_posix()}
    why = []
    if args.profile == "dev":
        msvc["NEBULA_HOST_IPO"] = "OFF"
        why.append("the programs are not optimized across source files (NEBULA_HOST_IPO=OFF)")
        why.append("the importer is compiled incrementally (CARGO_INCREMENTAL=1)")
    if args.deps:
        for folder in sorted(pathlib.Path(args.deps).glob("*-src")):
            msvc.setdefault("FETCHCONTENT_SOURCE_DIR_" + folder.name[:-4].upper(), folder.resolve().as_posix())
        why.append("third-party sources from %s, not checked against their pins" % args.deps)
    return game, msvc, why


def run(args, result):
    spans = result["spans"]
    spans["asked"] = time.time()
    if args.host and args.host.lower() != socket.gethostname().lower():
        raise Env("--host %s, and this machine is %s: start the build there (fleet.py run --on %s)" % (args.host, socket.gethostname(), args.host))
    tree = Tree(args.tree)
    result.update(commit=tree.commit, dirty=bool(tree.changed), tree_hash=tree.hash, changed=tree.changed[:200])
    root = pathlib.Path(args.root).resolve()
    if root == tree.folder or tree.folder in root.parents:
        raise Env("--root lies inside the tree")
    logs = root / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    result["log"] = str(logs)
    owner = read_json(root / "owner.json", None)
    if owner is None:
        if any(p.name != "logs" for p in root.iterdir()):
            raise Env("%s holds something this did not make: name a new --root" % root)
        write_json(root / "owner.json", {"tree": tree.folder.as_posix(), "profile": args.profile})
    elif owner != {"tree": tree.folder.as_posix(), "profile": args.profile}:
        raise Env("%s is the %s folder of %s: name another --root" % (root, owner.get("profile"), owner.get("tree")))
    if not os.environ.get("NEBULA_NO_MEASURE_WAIT"):
        waited = subprocess.run([sys.executable, "-X", "utf8", "-I", str(tree.folder / "tools/gate/measure_wait.py"), "--lock",
                                 "D:/NebulaWork/plan/measure.lock", "--minutes", "40", "--stop"])
        if waited.returncode != 0:
            raise Env("a speed measure still runs: nothing built")
    touched, inputs = freshen(tree, root)
    result["times_set"] = touched
    write_json(root / "inputs.json", inputs)
    spans["synced"] = time.time()

    vs = find_vs()
    env = build_environment(root, vs)
    tools = tool_ids(env, ["cl.exe", "link.exe", "rc.exe", "dxc.exe", "fxc.exe", LLVM + "/clang++.exe", LLVM + "/lld-link.exe", "rustc.exe"])
    known = read_json(root / "tools.json", None)
    if known is None:
        write_json(root / "tools.json", tools)
    elif known != tools:
        moved = [n for n in tools if known.get(n) != tools[n]]
        raise Env("%s changed since %s was made, and ninja does not see a compiler change: name a new --root" % (", ".join(moved), root))
    ninja = args.ninja or shutil.which("ninja")
    if not ninja:
        raise Env("no ninja on PATH: name one with --ninja")
    cmake = str(vs / "Common7/IDE/CommonExtensions/Microsoft/CMake/CMake/bin/cmake.exe")
    game_settings, msvc_settings, why = settings_of(args, tree)
    result.update(profile=args.profile, local_only=bool(why), local_only_because=why, tools=tools)
    game = Folder("game", tree.folder / "native", root, game_settings, cmake, ninja.replace("\\", "/"), env, logs)
    msvc = Folder("msvc", tree.folder, root, msvc_settings, cmake, ninja.replace("\\", "/"), env, logs)
    renderers = [r for r in args.renderers.split(",") if r]
    if [r for r in renderers if r not in EXES]:
        raise Env("--renderers takes %s" % ", ".join(EXES))
    wanted = list(dict.fromkeys(args.targets or []))
    if args.bin:
        needs = [EXES[r] for r in renderers] + ["nebula_test_extension", "luma-test", "nebula-import"] + list(GAME_TARGETS)
        wanted += [t for t in needs if t not in wanted]
    if not wanted:
        raise Env("nothing to build: name --targets or --bin")

    # The SDK's libraries are built already (build_windows.ps1 says the same of this folder).
    (root / "msvc").mkdir(exist_ok=True)
    for stamp in ("fidelityfx-fg.built", "fidelityfx-fg-vk.built"):
        if not (root / "msvc" / stamp).exists():
            (root / "msvc" / stamp).write_text(FFX + "/sdk\n", encoding="ascii")
    cmake_files = [n for n in sorted(tree.blobs) if n.endswith((b"CMakeLists.txt", b".cmake", b".cmake.in"))]
    rules = hashlib.sha256(b"".join(n + tree.blobs[n] for n in cmake_files)).hexdigest()
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        fresh = any(list(pool.map(lambda folder: folder.configure(rules), (game, msvc))))
    spans["configured"] = time.time()
    result["configured"] = fresh

    asked = {"game": [], "msvc": []}
    outputs = {}
    for target in wanted:
        if target == "luma-test":
            outputs[target] = root / "luma-test.dll"
        elif target == "nebula-import":
            outputs[target] = root / "cargo/release/nebula-import.exe"
        elif target in KNOWN:
            folder, file = KNOWN[target]
            outputs[target] = root / folder / file
            asked[folder].append(target)
        else:
            places = [(f, f.output_of(target)) for f in (msvc, game)]
            places = [(f, o) for f, o in places if o is not None]
            if not places:
                raise Env("no target %s in %s" % (target, root))
            folder, outputs[target] = places[0]
            asked[folder.name].append(target)
    before = {t: os.stat(p).st_mtime_ns if p.is_file() else None for t, p in outputs.items()}
    if args.bin and "smg_game" in asked["game"]:
        asked["game"].append("all")     # the module's descriptions, which no one target names
    # A new folder has work in both halves at once; afterwards one of them is nearly always done already.
    jobs = max(2, args.jobs // 2) if fresh else args.jobs
    tasks = []
    with concurrent.futures.ThreadPoolExecutor(4) as pool:
        for folder in (game, msvc):
            if asked[folder.name]:
                tasks.append(pool.submit(folder.build, asked[folder.name], jobs))
        others = []
        if "luma-test" in outputs:
            others.append(pool.submit(build_half, tree, root, logs))
        if "nebula-import" in outputs:
            others.append(pool.submit(build_importer, tree, root, env, logs, args.profile))
        # Every step ends before any fault is told, and a fault of the source is told before one of the machine.
        faults = [f for f in (t.exception() for t in tasks + others) if f is not None]
    if faults:
        note_moved(tree, root, inputs)
    for kind in (Failed, Env):
        for fault in faults:
            if isinstance(fault, kind):
                raise fault
    if faults:
        raise faults[0]
    made = [t.result() for t in tasks]
    spans["linked"] = time.time()
    spans["compiled"] = min(spans["linked"], max([spans["configured"]] + [m["compiled"] for m in made]))
    edges = sorted((e for m in made for e in m["edges"]), reverse=True)
    result["jobs_run"], result["longest"] = len(edges), edges[:12]
    text = "\n".join(m["text"] for m in made)
    misses = sum(map(int, re.findall(r"stages, (\d+) to compile", text))) + sum(map(int, re.findall(r", (\d+) compiled, \d+ kept", text)))
    total = sum(map(int, re.findall(r"^programs \w+: (\d+) stages, \d+ to", text, re.M)))
    total += sum(sum(map(int, p)) for p in re.findall(r", (\d+) compiled, (\d+) kept", text))
    result["cache"] = {"hits": total - misses, "misses": misses, "of": "shader stages"}

    for target, path in outputs.items():
        if not path.is_file():
            raise Failed("%s was asked for and %s is not there" % (target, path))
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        moved = pool.submit(note_moved, tree, root, inputs)
        for (target, path), digest in zip(outputs.items(), pool.map(sha256, outputs.values())):
            result["targets"][target] = {"path": path.as_posix(), "sha256": digest, "rebuilt": os.stat(path).st_mtime_ns != before[target]}
    if moved.result():
        raise Env("the tree was edited while it was built: its outputs may be of either text, build again")
    if args.bin:
        where = pathlib.Path(args.bin).resolve()
        copied, removed, held = stage(bin_plan(root, renderers, pathlib.Path(args.dxc)), where)
        result["bin"] = {"path": where.as_posix(), "files": len(held), "copied": len(copied), "removed": len(removed),
                         "changed": sorted(copied)[:40],
                         "hash": hashlib.sha256("".join("%s %s\n" % (p, held[p]["sha256"]) for p in sorted(held)).encode()).hexdigest()}
        if args.pak:
            (where / "pak.path").write_text(args.pak, encoding="ascii")
        told = tree.commit[:10] + ("-dirty-" + tree.hash[:10] if tree.changed else "") + (" local-only" if why else "")
        (where / "commit.txt").write_text(told + "\n", encoding="ascii")
    spans["deployed"] = time.time()


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("--tree", default=str(pathlib.Path(__file__).resolve().parents[2]))
    parser.add_argument("--root", required=True, help="this tree's and profile's own build folder")
    parser.add_argument("--out", required=True, help="the result, nebula-build/1")
    parser.add_argument("--profile", choices=("release", "dev"), default="release")
    parser.add_argument("--targets", nargs="+")
    parser.add_argument("--bin", help="the folder luma_test.py runs")
    parser.add_argument("--renderers", default="d3d12,vulkan,d3d11")
    parser.add_argument("--pak", help="the game.pak BIN's runs read (pak.path)")
    parser.add_argument("--host")
    parser.add_argument("--jobs", type=int, default=max(2, min(16, (os.cpu_count() or 4) - 2)))
    parser.add_argument("--deps", help="a folder of third-party sources, NAME-src each, in place of the pinned downloads (local only)")
    parser.add_argument("--dxc", default=DXC, help="the shader compiler a mod's shaders are built with")
    parser.add_argument("--ninja", help="for a new --root; a configured one keeps its own")
    args = parser.parse_args()
    result = {"schema": SCHEMA, "commit": "", "dirty": None, "tree_hash": "", "host": socket.gethostname().lower(), "state": "env",
              "targets": {}, "spans": {}, "cache": {"hits": 0, "misses": 0}, "log": ""}
    code = 2
    try:
        run(args, result)
        result["state"], code = "built", 0
    except Failed as fault:
        result["state"], result["fault"], code = "failed", str(fault), 1
    except Env as fault:
        result["fault"] = str(fault)
    except Exception as fault:      # a drive, a right, or a fault of this program: never the source's, and never a pass
        result["fault"] = "%s: %s" % (type(fault).__name__, fault)
        traceback.print_exc()
    result["spans"]["end"] = time.time()
    if code != 0:
        result["targets"] = {}
    write_json(args.out, result)
    spans = result["spans"]
    parts, last = [], spans.get("asked", spans["end"])
    for name in ("synced", "configured", "compiled", "linked", "deployed"):
        if name in spans:
            parts.append("%s %.2f" % (name, spans[name] - last))
            last = spans[name]
    print("%s in %.2f s (%s)%s" % (result["state"], spans["end"] - spans.get("asked", spans["end"]), ", ".join(parts),
                                   "" if code == 0 else ": " + result["fault"]))
    if code == 0:
        again = [t for t, facts in result["targets"].items() if facts["rebuilt"]]
        print("  made again: %s; %d jobs, %d shader stages compiled%s%s" % (
            ", ".join(again) or "nothing", result["jobs_run"], result["cache"]["misses"],
            "; %d of %d files put into %s" % (result["bin"]["copied"], result["bin"]["files"], result["bin"]["path"]) if args.bin else "",
            "; local only: not a release build" if result["local_only"] else ""))
    return code


if __name__ == "__main__":
    sys.exit(main())
