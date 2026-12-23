# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""One command from an edit to a folder the harness can run. Windows, standard library only.

    fast_build.py --tree TREE --root ROOT --out RESULT.json [--profile release|dev] [--pgo] [--bin BIN [--renderers d3d12,vulkan]]
                  [--targets T1 T2 ...] [--host NAME] [--jobs N] [--deps DIR] [--ninja EXE]

It builds in ROOT (game: the game modules, clang; msvc: the programs and the unit tests; cargo: the importer), asks ninja and
cargo for the named targets only, and puts into BIN the files whose content changed. BIN is what tools/lumacore/luma_test.py
runs. A target is a program or library of either folder by its CMake name, `luma-test` or `nebula-import`; --bin adds the
ones a run needs. ROOT is kept between builds and belongs to one tree.

release  the gate's settings (tools/gate/build_windows.ps1).
dev      the same without optimization across source files in the programs (NEBULA_HOST_IPO=OFF): a link takes one or two
         seconds in place of 20 to 27. The importer is compiled in parts kept between builds (CARGO_INCREMENTAL). Its
         speed is not the release's. The result says `local_only`, and a release never takes such a build.
--pgo    (with release) the game part as the packages build it: ThinLTO and the speed profile (native/pgo), renamed to
         this folder's paths. A folder whose commands lack either builds nothing: what is timed is what a player runs.

RESULT.json is `nebula-build/1` (orchestrator INTERFACE.md section 7). `state`: `built`; `failed`, a fault of the source (a
compiler or linker said so); `env`, a fault of the machine, of a setting or of this folder (a full drive, a program that runs
and cannot be replaced, a compiler that changed, a tree edited while it was built). Exit 0, 1 and 2. A target asked for and
not made is never `built`. This takes no machine lock: whoever starts it holds the machine (fleet.py), and a build started
by hand waits while a speed measure runs (tools/gate/measure_wait.py), as build_windows.ps1 does.

What ninja and cargo cannot see is checked here, since both compare times alone:
- a source whose text changed under an older time (a copy that keeps times) is given the time of now;
- a source edited while it was built, also when the edit was taken back: the drive's own change time tells, which a program
  that puts a file's time back does not set. The result is `env`, and the next build reads the file again;
- a build ended by force (building.json stays): what was edited since it began is read again; after a fault it cannot place
  (the machine went down, a folder was swapped) all that build made is made again. Its compilers end with it;
- a new file that stands before one an object read (the same name, an earlier folder): the object is made again;
- a compiler replaced in its place, a ROOT of another tree, a second build in ROOT at the same time and a BIN holding files
  this did not put there are refused.
Unseen: a file git is told to ignore, and a whole folder swapped for another and back while a build runs that ends well."""
import argparse
import concurrent.futures
import contextlib
import ctypes
import hashlib
import json
import os
import pathlib
import re
import shutil
import socket
import struct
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
# Whose fault a line of a failed job tells (whose). cl's and link's own numbers for a fault of the machine:
MACHINE_CODES = {"LNK1168", "LNK1180", "LNK1201", "C1060", "C1076", "C1085", "C1090", "C1902", "C3859"}
# What Windows and the tools say of one, in a line that names no place in a source: an author's own text may say these too.
MACHINE_WORDS = re.compile(
    r"D8050|No space left|no space on device|not enough space|disk full|out of memory|MemoryError|paging file|Permission denied|"
    r"Access is denied|being used by another process|sccache: error|0xC0000142|-1073741502", re.I)
# A diagnostic of a source or of what is linked. clang's last line after any fault of the linker says nothing of whose it is.
SOURCE_FAULT = re.compile(r"^error\[E|: error: (?!linker command failed)")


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
    with open(temp, "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(value, indent=1) + "\n")
        f.flush()
        os.fsync(f.fileno())
    os.replace(temp, path)


def read_json(path, otherwise):
    try:
        return json.loads(pathlib.Path(path).read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return otherwise


# --- Files and their times ----------------------------------------------------------------------------------------------

if os.name == "nt":
    KERNEL = ctypes.WinDLL("kernel32", use_last_error=True)
    KERNEL.CreateFileW.restype = ctypes.c_void_p
    KERNEL.CreateFileW.argtypes = [ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32, ctypes.c_uint32, ctypes.c_void_p]
    KERNEL.GetFileInformationByHandleEx.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
    KERNEL.CloseHandle.argtypes = [ctypes.c_void_p]
    KERNEL.CreateJobObjectW.restype = ctypes.c_void_p
    KERNEL.SetInformationJobObject.argtypes = [ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32]
    KERNEL.AssignProcessToJobObject.argtypes = [ctypes.c_void_p, ctypes.c_void_p]
    KERNEL.GetCurrentProcess.restype = ctypes.c_void_p


def file_times(path):
    """(the time of its last write, the time of its last change of any kind) in ns, None for a file that is not there. The
    second moves with every write, rename and setting of a time, and programs that keep a file's time do not set it."""
    path = os.fsdecode(path)
    if os.name != "nt":
        try:
            at = os.stat(path)
        except OSError:
            return None
        return at.st_mtime_ns, at.st_ctime_ns
    # Attributes alone are asked for, so nobody who writes or removes the file is in the way; a folder opens too.
    handle = KERNEL.CreateFileW(path, 0x80, 7, None, 3, 0x02000000, None)
    if handle == ctypes.c_void_p(-1).value:
        return None
    try:
        basic = (ctypes.c_longlong * 5)()       # FILE_BASIC_INFO: created, read, written, changed, attributes
        if not KERNEL.GetFileInformationByHandleEx(handle, 0, basic, 40):
            return None
        return tuple((t - 116444736000000000) * 100 if t else 0 for t in basic[2:4])
    finally:
        KERNEL.CloseHandle(handle)


def boot():
    """A number Windows counts up at each start."""
    try:
        import winreg
        with winreg.OpenKey(winreg.HKEY_LOCAL_MACHINE, r"SYSTEM\CurrentControlSet\Control\Session Manager\Memory Management\PrefetchParameters") as key:
            return winreg.QueryValueEx(key, "BootId")[0]
    except (ImportError, OSError):
        return None


# --- The tree -----------------------------------------------------------------------------------------------------------

def git(tree, *args, data=None):
    env = {k: v for k, v in os.environ.items() if k.upper() not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE")}
    done = subprocess.run(["git", "-C", str(tree)] + list(args), input=data, capture_output=True, env=env)
    if done.returncode != 0:
        raise Env("git %s: %s" % (args[0], done.stderr.decode("utf-8", "replace").strip()[:300]))
    return done.stdout


class Tree:
    """The work tree as it is: the commit, what differs from it, and one hash of every file's content. Two trees with the
    same files have the same hash, committed or not. `seen`: what an earlier build noted of each file (freshen): one that the
    drive says was changed since is read, whatever git thinks of its length and time."""

    def __init__(self, folder, seen=None):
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
        # Asked before any file is read below: an edit that comes later has another change time than this.
        self.times = {}
        for name in set(blobs) | set(names):
            at = file_times(os.path.join(os.fsencode(self.folder), name))
            if at is not None:
                self.times[name] = at
        if seen:
            known = set(names)
            names += [n for n, at in self.times.items() if n not in known and seen.get(n.decode("utf-8", "replace"), [0, 0, at[1]])[2:] != [at[1]]]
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


def compiled_before(root):
    return any((root / folder / ".ninja_log").is_file() for folder in ("game", "msvc"))


def freshen(tree, root, stopped=False):
    """ninja and cargo compare times alone: a file whose content changed while its time is older than what was compiled from
    it would be built as if it had not. Each such file gets the time of now. Returns their names, and what this build reads,
    which is kept before anything compiles: a build that ends red has made objects of these texts too. `stopped`: the last
    build was ended by force, and may have compiled any text a file held since it began."""
    before = read_json(root / "inputs.json", {})
    # Objects whose sources nobody noted: every file is taken for changed.
    unknown = not before and compiled_before(root)
    # A file this new is newer than every object, and ninja sees it by itself.
    ended = None if stopped else read_json(root / "ended.json", {}).get("at")
    again = {os.fsencode(n) for n in asks_for_new(tree, added(tree, before))}
    now, touched = {}, []
    for name, blob in tree.blobs.items():
        at = tree.times.get(name)
        if at is None:
            continue
        text = name.decode("utf-8", "replace")
        was = before.get(text)
        moved = was is None or was[0] != blob.decode()
        edited = unknown or before and (moved and (ended is None or at[0] <= ended) or name in again or stopped and was and was[2:] != [at[1]])
        if edited and at[0] <= time.time_ns():      # a time still to come is newer than every object already
            path = os.path.join(os.fsencode(tree.folder), name)
            os.utime(path)
            at = tree.times[name] = file_times(path)
            touched.append(text)
        now[text] = [blob.decode(), at[0], at[1]]
    return touched, now


def note_moved(tree, root, inputs):
    """Whether the tree was edited while it was built, an edit that was taken back included. An object may then hold a text
    nobody wrote down: each such file is noted as unknown, so that the next build reads it again whatever its time says."""
    after = Tree(tree.folder, inputs)
    names = {n for n in set(tree.blobs) | set(after.blobs)
             if tree.blobs.get(n) != after.blobs.get(n) or tree.times.get(n, (0, 0))[1] != after.times.get(n, (0, 0))[1]}
    if not names:
        return False
    for name in names:
        if name in tree.blobs:
            inputs[name.decode("utf-8", "replace")] = ["", time.time_ns(), 0]
        # A file that came meanwhile stays unnoted: it is a new one to the next build.
    forget(root)
    write_json(root / "inputs.json", inputs)
    return True


def forget(root):
    """The records that say what a step of this program read: the step is done again."""
    for record in (root / "luma-test.json", root / "game" / CONFIGURED, root / "msvc" / CONFIGURED):
        record.unlink(missing_ok=True)


# --- New files that stand before old ones -------------------------------------------------------------------------------

def added(tree, before):
    """The names alone, in small letters, of the files no build of this root has seen."""
    return {os.path.basename(n).decode("utf-8", "replace").lower() for n in tree.blobs
            if before and n.decode("utf-8", "replace") not in before}


def asks_for_new(tree, names):
    """The sources that ask with __has_include for a file of one of these names: no list of what was read holds the answer no."""
    if not names:
        return []
    env = {k: v for k, v in os.environ.items() if k.upper() not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE")}
    said = subprocess.run(["git", "-C", str(tree.folder), "grep", "-I", "-z", "--untracked", "-e", "__has_include"], capture_output=True, env=env)
    if said.returncode not in (0, 1):
        raise Env("git grep: %s" % said.stderr.decode("utf-8", "replace").strip()[:300])
    found = set()
    for line in said.stdout.splitlines():
        name, _, text = line.partition(b"\0")
        if any(n.encode() in text.lower() for n in names):
            found.add(os.fsdecode(name))
    return sorted(found)


def what_was_read(folder):
    """{output: [each file it read]} as ninja noted it (.ninja_deps, version 4: the file of ninja 1.11 to 1.13). The last
    list of an output counts."""
    try:
        data = (folder / ".ninja_deps").read_bytes()
    except FileNotFoundError:
        return {}
    start = b"# ninjadeps\n"
    if data[:12] != start or data[12:16] != struct.pack("<I", 4):
        raise Env("%s: a list of what was read of another ninja than 1.11 to 1.13" % folder)
    at, paths, lists = 16, [], {}
    while at + 4 <= len(data):
        size, = struct.unpack_from("<I", data, at)
        size, deps, body = size & 0x7fffffff, size >> 31, at + 4
        at = body + size
        if at > len(data):
            break       # the end of a build ended by force; ninja drops it too
        if deps:
            numbers = struct.unpack_from("<%dI" % (size // 4), data, body)
            lists[numbers[0]] = numbers[3:]
        else:
            paths.append(data[body:at - 4].rstrip(b"\0").decode("utf-8", "replace"))
    return {paths[o]: (paths, files) for o, files in lists.items()}


def shadowed(tree, root):
    """Removes each output that read a file named as one that is new in the tree, and returns them. The new one may stand in
    a folder that is looked at first, and a list of what was read does not say where else was looked."""
    names = added(tree, read_json(root / "inputs.json", {}))
    gone = []
    if not names:
        return gone
    for folder in (root / "game", root / "msvc"):
        same = None
        for output, (paths, files) in what_was_read(folder).items():
            if same is None:
                same = {i for i, p in enumerate(paths) if p.replace("\\", "/").rsplit("/", 1)[-1].lower() in names}
            if same and not same.isdisjoint(files) and (folder / output).is_file():
                remove(folder / output)
                gone.append(str(folder / output))
    return gone


def remove(path):
    try:
        path.unlink(missing_ok=True)
    except OSError as error:
        raise Env("%s must be made again and cannot be removed (a program that runs?): %s" % (path, error))


# --- A build that was ended by force ------------------------------------------------------------------------------------

@contextlib.contextmanager
def alone(root):
    """ROOT for this process alone. The file is closed by Windows when the process ends, however it ends."""
    path = root / "building.lock"
    if os.name != "nt":
        yield
        return
    handle = KERNEL.CreateFileW(str(path), 0xC0000000, 0, None, 4, 0, None)
    if handle == ctypes.c_void_p(-1).value:
        raise Env("another build runs in %s" % root)
    try:
        yield
    finally:
        KERNEL.CloseHandle(handle)


def folder_times(tree):
    """{folder of the tree: the time of its last change}"""
    folders = {b""}
    for name in tree.blobs:
        at = os.path.dirname(name)
        while at and at not in folders:
            folders.add(at)
            at = os.path.dirname(at)
    return {f.decode("utf-8", "replace"): (file_times(os.path.join(os.fsencode(tree.folder), f)) or (0, 0))[1] for f in folders}


def unplaced(tree, root, marker):
    """Why a build that was ended by force cannot be gone on with from the files that were edited since; "" when it can."""
    if not marker.get("since") or "folders" not in marker:
        return "its record is not whole"
    if marker.get("boot") != boot():
        return "the machine was started anew since: what was written last may not have reached the drive"
    if any(at[1] == 0 for at in tree.times.values()):
        return "this drive keeps no change times"
    before = read_json(root / "inputs.json", {})
    now = {n.decode("utf-8", "replace"): at for n, at in tree.times.items()}
    edited = [n for n in set(before) | set(now) if n not in before or n not in now or before[n][2:] != [now[n][1]]]
    for folder, at in folder_times(tree).items():
        if marker["folders"].get(folder) == at:
            continue
        inside = folder + "/" if folder else ""
        if any(n.startswith(inside) for n in edited):
            continue
        # The tree's Python tools may have put their compiled files there.
        try:
            if os.stat(tree.folder / folder / "__pycache__").st_ctime_ns >= marker["since"]:
                continue
        except OSError:
            pass
        return "the folder %s was changed, and no file in it" % (folder or ".")
    return ""


def make_again(root, since):
    """Removes what was made since then, by the list ninja keeps and cargo's own records. How many."""
    count = 0
    for folder in (root / "game", root / "msvc"):
        for output in ninja_log(folder):
            path = folder / output
            at = file_times(path)
            if at and max(at) >= since and path.is_file():
                remove(path)
                count += 1
    for record in (root / "cargo").glob("**/.fingerprint/*"):
        if any(max(file_times(f) or (0,)) >= since for f in record.iterdir()):
            shutil.rmtree(record)
            count += 1
    forget(root)
    return count


def begin(tree, root, marker, inputs):
    """Notes that a build runs. It stands until the tree was looked at again after the last compile (end)."""
    since = marker["since"] if marker and marker.get("since") else time.time_ns()
    write_json(root / "building.json", {"since": since, "boot": boot(), "folders": folder_times(tree)})
    write_json(root / "inputs.json", inputs)


def end(tree, root, inputs):
    """After the last compile, whether it went well or not. Whether the tree was edited meanwhile."""
    moved = note_moved(tree, root, inputs)
    write_json(root / "ended.json", {"at": time.time_ns()})
    (root / "building.json").unlink(missing_ok=True)
    return moved


class Together:
    """This process and all it starts, as one: when this one is ended by force, its compilers end too, and none writes an
    object into a build that has begun since. A build that ends by itself leaves what it started alone (mspdbsrv)."""

    def __init__(self):
        self.job = None
        if os.name == "nt":
            job = KERNEL.CreateJobObjectW(None, None)
            if job and self.limit(job, 0x2000) and KERNEL.AssignProcessToJobObject(job, KERNEL.GetCurrentProcess()):
                self.job = job

    @staticmethod
    def limit(job, flags):      # JOBOBJECT_EXTENDED_LIMIT_INFORMATION: 144 bytes, LimitFlags at 16
        wanted = ctypes.create_string_buffer(144)
        struct.pack_into("<I", wanted, 16, flags)
        return KERNEL.SetInformationJobObject(job, 9, wanted, 144)

    def release(self):
        if self.job:
            self.limit(self.job, 0)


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

CONFIGURED = "fast-build-configured.json"


def ninja_log(folder):
    """{output: its last line} of the list ninja keeps of what it made."""
    found = {}
    try:
        for line in (folder / ".ninja_log").read_text(encoding="utf-8", errors="replace").splitlines()[1:]:
            parts = line.split("\t")
            if len(parts) == 5:
                found[parts[3]] = parts
    except OSError:
        pass
    return found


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
        record = self.at / CONFIGURED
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
        record.unlink(missing_ok=True)      # ended half way, this is done again, for the old rules too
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

    def build(self, targets, jobs):
        """Runs ninja. (seconds to the last compile's end, [(seconds, output)] of what ran, the log)"""
        before, log, start = ninja_log(self.at), self.logs / (self.name + ".build.log"), time.time()
        with open(log, "w", encoding="utf-8") as f:
            done = subprocess.run([self.ninja, "-C", str(self.at), "-j", str(jobs)] + targets, env=self.env, stdout=f, stderr=subprocess.STDOUT)
        ran, edges, last = {}, [], 0.0
        for output, row in ninja_log(self.at).items():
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


def whose(line, outputs, at):
    """"machine", "source", or "" for a line of a failed job that says nothing of whose fault it is. `outputs`: the files the
    job makes; `at`: the folder it runs in."""
    said = re.search(r"LNK1104: [^']*'([^']+)'", line)
    if said:
        # "Cannot open": a file the job makes, or one that is there, is held by somebody; any other was never made.
        file = said.group(1).replace("\\", "/")
        stem, ending = os.path.splitext(file.lower())
        made = {o.replace("\\", "/").lower() for o in outputs}
        beside = (".pdb", ".ilk", ".exp", ".manifest")
        mine = stem + ending in made or any(stem == os.path.splitext(o)[0] and (ending in beside or ending == ".lib" and o.endswith(".dll")) for o in made)
        # A linker reads no program, so it wanted to write one.
        return "machine" if mine or ending in (".tmp", ".exe", ".dll") or (at / file).exists() else "source"
    coded = re.search(r"error (C\d+|LNK\d+)", line)
    if coded:
        opened = coded.group(1) == "C1083" and MACHINE_WORDS.search(line)        # a header or an object that is held
        return "machine" if coded.group(1) in MACHINE_CODES or opened else "source"
    if re.search(r":\d+(?::\d+)?: (?:fatal )?error: ", line):
        return "source"
    if MACHINE_WORDS.search(line):
        return "machine"
    return "source" if SOURCE_FAULT.search(line) else ""


def judge(name, code, text, log):
    """Whose fault a failed build is: the machine's when every failed job says so and none has a diagnostic of its source."""
    blocks = re.split(r"^FAILED:", text, flags=re.M)[1:]
    blocks = [re.split(r"^\[\d+/\d+\]", b, maxsplit=1, flags=re.M)[0] for b in blocks] or ["\n" + text]
    at = pathlib.Path(log).parent.parent / name
    said = [{whose(line, b.split("\n", 1)[0].split(), at) for line in b.splitlines()} for b in blocks]
    machine = all("machine" in s and "source" not in s for s in said)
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
    (root / "luma-test.json").unlink(missing_ok=True)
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

def game_profile(root):
    """Where a --pgo build keeps the game profile renamed to its own paths (native/pgo/rekey.py)."""
    return pathlib.Path(root).resolve() / "game/pgo/game.profdata"


def not_as_packaged(commands, programs):
    """(why the game part is not built as the packages build it, or "", the compiles and links read). `commands`: what
    ninja runs for the game modules, one a line; `programs`: the programs' folder's cache."""
    compiles = links = 0
    for line in commands.splitlines():
        linking = " -shared " in line
        if not linking and not (" -c " in line and "clang" in line.split(" ", 1)[0].lower()):
            continue
        compiles, links = compiles + (not linking), links + linking
        # -fno-profile-instr-use: the two files a profile cannot hold (native/CMakeLists.txt game_unprofiled).
        needs = ["-flto=thin"] + ([] if "-fno-profile-instr-use" in line else ["-fprofile-instr-use="])
        lacking = [n for n in needs if n not in line]
        if lacking:
            what = line.split(" -o ", 1)[-1].split()[0]
            return "%s is %s without %s" % (what, "linked" if linking else "compiled", " and ".join(lacking)), (compiles, links)
    if not compiles or links < len(GAME_TARGETS):
        return "ninja names %d compiles and %d links for the game modules" % (compiles, links), (compiles, links)
    if programs.get("NEBULA_HOST_IPO") != "ON":
        return "the programs are not optimized across source files (NEBULA_HOST_IPO)", (compiles, links)
    return "", (compiles, links)


def settings_of(args, tree):
    """(the game folder's settings, the programs' folder's, why this is no release build)"""
    game = {"CMAKE_BUILD_TYPE": "Release", "CMAKE_C_COMPILER": LLVM + "/clang.exe", "CMAKE_CXX_COMPILER": LLVM + "/clang++.exe",
            "CMAKE_RC_COMPILER": LLVM + "/llvm-rc.exe", "NEBULA_PETARI_DIR": (tree.folder / "native/petari").as_posix(),
            "NEBULA_SANITIZE": "", "NEBULA_COVERAGE": "OFF"}
    if args.pgo:    # as the packages are built (release.yml: native/build.ps1 -Pgo)
        game.update(NEBULA_PGO="ON", NEBULA_PGO_PROFILE=game_profile(args.root).as_posix())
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
    if args.pgo and args.profile != "release":
        raise Env("--pgo is the packages' build: it goes with --profile release")
    root = pathlib.Path(args.root).resolve()
    tree = pathlib.Path(args.tree).resolve()
    if root == tree or tree in root.parents:
        raise Env("--root lies inside the tree")
    root.mkdir(parents=True, exist_ok=True)
    with alone(root):
        build(args, result, root)


def build(args, result, root):
    spans = result["spans"]
    spans["asked"] = time.time()
    if args.host and args.host.lower() != socket.gethostname().lower():
        raise Env("--host %s, and this machine is %s: start the build there (fleet.py run --on %s)" % (args.host, socket.gethostname(), args.host))
    if not os.environ.get("NEBULA_NO_MEASURE_WAIT"):
        waited = subprocess.run([sys.executable, "-X", "utf8", "-I", str(pathlib.Path(args.tree) / "tools/gate/measure_wait.py"), "--lock",
                                 "D:/NebulaWork/plan/measure.lock", "--minutes", "40", "--stop"])
        if waited.returncode != 0:
            raise Env("a speed measure still runs: nothing built")
    tree = Tree(args.tree, read_json(root / "inputs.json", {}))
    result.update(commit=tree.commit, dirty=bool(tree.changed), tree_hash=tree.hash, changed=tree.changed[:200])
    logs = root / "logs"
    logs.mkdir(parents=True, exist_ok=True)
    result["log"] = str(logs)
    owner = read_json(root / "owner.json", None)
    if owner is None:
        if any(p.name not in ("logs", "building.lock") for p in root.iterdir()):
            raise Env("%s holds something this did not make: name a new --root" % root)
        write_json(root / "owner.json", {"tree": tree.folder.as_posix(), "profile": args.profile})
    elif owner != {"tree": tree.folder.as_posix(), "profile": args.profile}:
        raise Env("%s is the %s folder of %s: name another --root" % (root, owner.get("profile"), owner.get("tree")))
    marker = None
    if (root / "building.json").exists():
        marker = read_json(root / "building.json", {})
        why = unplaced(tree, root, marker)
        result["after_a_stop"] = {"since": marker.get("since"), "made_again": make_again(root, marker.get("since") or 0) if why else 0, "because": why}
        if why:
            marker = None
    result["shadowed"] = shadowed(tree, root)
    touched, inputs = freshen(tree, root, marker is not None)
    result["times_set"] = touched
    begin(tree, root, marker, inputs)
    spans["synced"] = time.time()

    vs = find_vs()
    # The compilers' debug information goes through a server that all builds of a user share: this folder has its own, since
    # it ends with a build that is ended by force (Together).
    env = dict(build_environment(root, vs), _MSPDBSRV_ENDPOINT_="nebula-" + hashlib.sha256(str(root).lower().encode()).hexdigest()[:16])
    # The row generator's cache (tools/lumacore/instrument.py) is this run's to name, not the kept environment's.
    env = {k: v for k, v in env.items() if k.upper() != "NEBULA_LUMA_CACHE"}
    if os.environ.get("NEBULA_LUMA_CACHE"):
        env["NEBULA_LUMA_CACHE"] = os.environ["NEBULA_LUMA_CACHE"]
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
    profile = game_profile(root)
    if args.pgo and not profile.is_file():   # the configure looks for one; rekey.py below writes the real one over it
        profile.parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(tree.folder / "native/pgo/game.profdata", profile)
    with concurrent.futures.ThreadPoolExecutor(2) as pool:
        fresh = any(list(pool.map(lambda folder: folder.configure(rules), (game, msvc))))
    if args.pgo:
        # The profile names a function in an unnamed namespace by the path it was compiled from: it is renamed to this
        # folder's paths between configuring, which writes them, and building, as native/build.ps1 does.
        done = subprocess.run([sys.executable, "-X", "utf8", "-I", str(tree.folder / "native/pgo/rekey.py"),
                               "--profile", str(tree.folder / "native/pgo/game.profdata"), "--out", str(profile),
                               "--ninja", str(game.at / "build.ninja"), "--tree", tree.folder.as_posix(),
                               "--build", game.at.as_posix(), "--llvm", LLVM], env=env, capture_output=True, text=True, errors="replace")
        if done.returncode != 0:
            raise Failed("the game profile: rekey.py exit %d: %s" % (done.returncode, (done.stdout + done.stderr)[-600:]))
        said = subprocess.run([game.ninja, "-C", str(game.at), "-t", "commands"] + [t + ".dll" for t in GAME_TARGETS],
                              env=env, capture_output=True, text=True, errors="replace")
        why_not, (compiles, links) = not_as_packaged(said.stdout, cache_values(msvc.at))
        if said.returncode != 0 or why_not:
            raise Failed("not built as the packages are: %s" % (why_not or said.stderr[-400:]))
        made_at = re.search(r"^commit: (\S+)", (tree.folder / "native/pgo/game.profdata.txt").read_text(encoding="utf-8"), re.M)
        result["pgo"] = {"lto": "thin", "profile": sha256(tree.folder / "native/pgo/game.profdata"),
                         "profile_commit": made_at.group(1) if made_at else "", "compiles": compiles, "links": links}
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
        end(tree, root, inputs)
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
        moved = pool.submit(end, tree, root, inputs)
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
    parser.add_argument("--pgo", action="store_true", help="the game part as the packages build it: ThinLTO and the speed profile")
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
    together = Together()
    pathlib.Path(args.out).unlink(missing_ok=True)      # ended by force, this leaves no answer of an earlier build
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
    together.release()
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
