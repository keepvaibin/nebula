"""gamedata.py: the game data the tests run on, found by key (package T4), without the game.

    python -X utf8 -I tools/gate/gamedata.py list | adopt --folders F ... | path DISC | make DISC | clean [--min-free-gb N]

One folder, D:/NebulaWork/build/game-data/, with one sub-folder per disc, store version and importer:

    <disc>-<store version>-<first 12 characters of the importer's hash>/game.pak

for example RMGE01-37-0f3a9c1d2b4e. The importer's hash is over the git objects of everything its data is made by (IMPORTER_INPUTS):
its crate, the crates and the lock file it is built with, and the files of other folders it has in it. The gate asks for a disc's data by that key
(gate.py: the check data/<disc>): found, it is used; not found, it is made there with the tree's own importer (nebula-import import
IMAGE --output FOLDER) from the disc image of that disc, never from a Downloads folder. The build refuses nothing for a wrong data
version any more: the gate asks for the right data and writes the bin folder's pak.path itself.

registry.tsv (key, path, how, made, last used) lists every key the gate knows and where its game.pak is. The folder says its own key
too (key.txt, written as the data is made): `adopt` registers a folder that another registry's run made by that word. A folder without one
is left where it is and reported: which importer made it is not known, and a guess would be judged as the tree's own data.

Folders the gate made here that no run has used for 14 days are removed when D: has under 300 GB free; a folder registered
from outside (adopted) is only unregistered, never deleted.
"""
import datetime
import hashlib
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import landing  # noqa: E402 - the lock folder both use

ROOT = pathlib.Path("D:/NebulaWork/build/game-data")
BUILD = pathlib.Path("D:/NebulaWork/build")
# The disc image each disc's data is made from: the US one from the image the E3 scripts use, the others from the
# agents' region discs. Never from a Downloads folder.
DISC_IMAGES = {"RMGE01": pathlib.Path("D:/NebulaWork/testimg/SMG-rebuilt.iso"),
               "RMGP01": pathlib.Path("D:/NebulaWork/discs/RMGP01.rvz"),
               "RMGJ01": pathlib.Path("D:/NebulaWork/discs/RMGJ01.rvz")}
STORE_FILE = "runtime/include/galaxy/store_version.inc"
IMPORTER_DIR = "crates/nebula-import"
# What the importer's data is made by. gamedata_test.py reads the crates' sources and fails when one builds in a file that is neither here
# nor known to be a test's own.
IMPORTER_INPUTS = (IMPORTER_DIR, "crates/luma-validate", "Cargo.toml", "Cargo.lock", "data/placeholder", "runtime/include/galaxy/store_minor.inc",
                   "runtime/shaders/rt/shade_dfg.hlsli", "runtime/src/render/programs/table.tsv",
                   "runtime/src/render/materials/nebula_limits.hlsli", "runtime/src/render/materials/program.hlsli",
                   "runtime/src/render/materials/program_lit.hlsli", "runtime/src/render/materials/program_pbr.hlsli")
KEY_FILE = "key.txt"
# The most an import of a whole disc may take on the gate's PC, about three times what 2.0.1's takes: processor time, which other
# work on the PC changes little, and memory (cook/memory.rs lets an import hold 1280 MB). 2.0.0 took 4775 s and 1741 MB and no check said so.
IMPORT_SECONDS = 1500
IMPORT_MB = 1500
UNUSED_DAYS = 14
FREE_FLOOR_BYTES = 300 * 10 ** 9
GIT = next((p for p in ("C:/Program Files/Git/cmd/git.exe",) if os.path.exists(p)), "git")
REGISTRY_COLUMNS = ("key", "path", "how", "made", "last used")
MAGIC = b"NBSTORE"
HEADER_BYTES = 64


class DataError(Exception):
    """The data could not be had. `kind` is what a check of it is: fail (the importer ran and its result is wrong), tool (the
    importer is not there or could not start) or env (the disc image is not on this machine, the drive is full)."""

    def __init__(self, text, kind="fail"):
        Exception.__init__(self, text)
        self.kind = kind


def stamp(now=None):
    return (now or datetime.datetime.now()).isoformat(timespec="seconds")


def over_budget(cost):
    """What an import took too much of, as text ('' when nothing). `cost`: (processor seconds, most memory in MB), None when not known."""
    if cost is None:
        return ""
    return ", ".join("%d %s where %d are allowed" % (took, of, most) for took, most, of in
                     ((cost[0], IMPORT_SECONDS, "s of processor time"), (cost[1], IMPORT_MB, "MB of memory")) if took > most)


def cost_of(process):
    """(processor seconds, most memory in MB) of a child that has ended, or None where the system has no such numbers."""
    if os.name != "nt":
        return None
    import ctypes
    from ctypes import wintypes

    class Memory(ctypes.Structure):
        _fields_ = [("cb", wintypes.DWORD), ("faults", wintypes.DWORD)] + [(n, ctypes.c_size_t) for n in (
            "peak_working_set", "working_set", "peak_paged", "paged", "peak_nonpaged", "nonpaged", "pagefile", "peak_pagefile")]

    kernel = ctypes.WinDLL("kernel32")
    handle, memory, times = wintypes.HANDLE(int(process._handle)), Memory(cb=ctypes.sizeof(Memory)), [ctypes.c_ulonglong() for _ in range(4)]
    if not (kernel.K32GetProcessMemoryInfo(handle, ctypes.byref(memory), memory.cb) and
            kernel.GetProcessTimes(handle, *(ctypes.byref(t) for t in times))):
        return None
    return (times[2].value + times[3].value) / 1e7, memory.peak_working_set / 2 ** 20


# The key ---------------------------------------------------------------------------------------------------------------------


def key_of(disc, store, importer_tree):
    """<disc>-<store version>-<first 12 characters of the importer's hash>."""
    return "%s-%d-%s" % (disc, int(store), importer_tree[:12])


def store_version_text(text):
    m = re.search(r"\d+", text)
    if m is None:
        raise ValueError("no store version in %r" % text[:40])
    return int(m.group(0))


def tree_store_version(tree):
    return store_version_text((pathlib.Path(tree) / STORE_FILE).read_text(encoding="utf-8"))


def tree_cooked_game(tree):
    """The size every setup asks room by (crates/nebula-import/src/lib.rs COOKED_GAME)."""
    found = re.search(r"pub const COOKED_GAME: u64 = ([0-9_]+);", (pathlib.Path(tree) / IMPORTER_DIR / "src" / "lib.rs").read_text(encoding="utf-8"))
    if not found:
        raise DataError("%s/src/lib.rs names no COOKED_GAME: how much room the game needs cannot be compared" % IMPORTER_DIR, "tool")
    return int(found.group(1).replace("_", ""))


def git_out(git, tree, *args):
    r = subprocess.run([git, "-C", str(tree), *args], capture_output=True, text=True)
    return r.stdout.strip() if r.returncode == 0 else ""


def importer_tree_hash(git, tree, rev="HEAD"):
    """One hash of the git objects of IMPORTER_INPUTS at `rev` ('' when there is no importer). A path that is not in that commit counts
    as not there."""
    rows = {}
    for line in git_out(git, tree, "ls-tree", "--full-tree", rev, "--", *IMPORTER_INPUTS).splitlines():
        about, path = line.split("\t", 1)
        rows[path] = about.split()[2]
    if IMPORTER_DIR not in rows:
        return ""
    return hashlib.sha256("".join("%s\t%s\n" % (p, rows.get(p, "-")) for p in IMPORTER_INPUTS).encode()).hexdigest()


def read_header(pak):
    """(store version, disc id) from a game.pak's 64-byte header. ValueError when it is not a store."""
    try:
        with open(pak, "rb") as f:
            head = f.read(HEADER_BYTES)
    except OSError as error:
        raise ValueError("%s does not open: %s" % (pak, error))
    if len(head) < HEADER_BYTES or head[:7] != MAGIC:
        raise ValueError("%s is not a game store (no NBSTORE header)" % pak)
    return int.from_bytes(head[8:12], "little"), head[48:54].decode("ascii", "replace")


# The registry ----------------------------------------------------------------------------------------------------------------------


class Registry:
    def __init__(self, path):
        self.path = pathlib.Path(path)
        self.lock = landing.FolderLock(str(self.path) + ".lock")

    def read(self):
        try:
            text = self.path.read_text(encoding="utf-8")
        except FileNotFoundError:
            return []
        rows = []
        for line in text.splitlines()[1:]:
            cells = line.split("\t")
            if len(cells) == len(REGISTRY_COLUMNS):
                rows.append(dict(zip(REGISTRY_COLUMNS, cells)))
        return rows

    def change(self, fn):
        if not self.lock.take("game-data registry", timeout=60.0):
            raise RuntimeError("the registry's lock %s is held" % self.lock.path)
        try:
            rows = fn(self.read())
            self.path.parent.mkdir(parents=True, exist_ok=True)
            text = "\t".join(REGISTRY_COLUMNS) + "\n" + "".join("\t".join(r[c] for c in REGISTRY_COLUMNS) + "\n" for r in rows)
            tmp = self.path.with_name(self.path.name + ".tmp%d" % os.getpid())
            tmp.write_text(text, encoding="utf-8", newline="\n")
            os.replace(tmp, self.path)
        finally:
            self.lock.free()

    def find(self, key):
        return next((r for r in self.read() if r["key"] == key), None)

    def put(self, key, path, how, now=None):
        def fn(rows):
            rows = [r for r in rows if r["key"] != key]
            rows.append({"key": key, "path": str(path), "how": how, "made": stamp(now), "last used": stamp(now)})
            return rows
        self.change(fn)

    def touch(self, key, now=None):
        def fn(rows):
            for r in rows:
                if r["key"] == key:
                    r["last used"] = stamp(now)
            return rows
        self.change(fn)

    def drop(self, keys):
        self.change(lambda rows: [r for r in rows if r["key"] not in keys])


# The data ---------------------------------------------------------------------------------------------------------------------------


class GameData:
    """The folder of game data by key. `run(cmd, log)` starts the importer and returns its exit code and what it took (cost_of; tests
    give their own)."""

    def __init__(self, root=None, images=None, git=GIT, run=None, clock=time.time):
        self.root = pathlib.Path(root or ROOT)
        self.images = dict(DISC_IMAGES if images is None else images)
        self.git, self.clock = git, clock
        self.registry = Registry(self.root / "registry.tsv")
        self.run = run or self.run_program

    @staticmethod
    def run_program(cmd, log):
        with open(log, "ab") as f:
            f.write(("$ %s\n" % " ".join(str(c) for c in cmd)).encode())
            f.flush()
            with subprocess.Popen([str(c) for c in cmd], stdout=f, stderr=subprocess.STDOUT) as process:
                return process.wait(), cost_of(process)

    def lookup(self, key, now=None):
        """The game.pak of a key, or None: the registry's path (adopted or made), else the key's own folder."""
        row = self.registry.find(key)
        candidates = ([pathlib.Path(row["path"])] if row else []) + [self.root / key / "game.pak"]
        for pak in candidates:
            if pak.is_file():
                if row:
                    self.registry.touch(key, now)
                return pak
        return None

    def ensure(self, disc, tree, importer, log, now=None):
        """(game.pak, how, key): `how` is `found` or `made`. Not found, the data is made with `importer` from the disc's image
        into the key's folder (under a name of its own until it is whole), checked against its key, and registered. DataError
        says why not."""
        tree = pathlib.Path(tree)
        store = tree_store_version(tree)
        importer_tree = importer_tree_hash(self.git, tree)
        if not importer_tree:
            raise DataError("the tree has no git tree for %s: the key cannot be made" % IMPORTER_DIR, "tool")
        key = key_of(disc, store, importer_tree)
        pak = self.lookup(key, now)
        if pak is not None:
            return pak, "found", key
        image = self.images.get(disc)
        if image is None or not pathlib.Path(image).is_file():
            raise DataError("no disc image for %s (%s): its game data %s is not made" % (disc, image, key), "env")
        if not pathlib.Path(importer).is_file():
            raise DataError("the importer %s is not there" % importer, "tool")
        self.root.mkdir(parents=True, exist_ok=True)
        part = self.root / (key + ".part")
        shutil.rmtree(part, ignore_errors=True)
        started = self.clock()
        try:
            code, cost = self.run([importer, "import", image, "--output", part], log)
        except OSError as error:
            if getattr(error, "errno", None) == 28 or getattr(error, "winerror", None) in (39, 112):
                shutil.rmtree(part, ignore_errors=True)
                raise DataError("the drive is full while %s is made: %s" % (key, error), "env")
            raise DataError("the importer could not start: %s" % error, "tool")
        made = part / "game.pak"
        if code != 0 or not made.is_file():
            shutil.rmtree(part, ignore_errors=True)
            raise DataError("the importer exited %s for %s and left no game.pak (log %s)" % (code, key, log), "fail")
        try:
            got_store, got_disc = read_header(made)
        except ValueError as error:
            shutil.rmtree(part, ignore_errors=True)
            raise DataError("the data made for %s is no store: %s" % (key, error), "fail")
        if (got_store, got_disc) != (store, disc):
            shutil.rmtree(part, ignore_errors=True)
            raise DataError("the data made for %s says store %d of %s, not store %d of %s" % (key, got_store, got_disc, store, disc),
                            "fail")
        (part / KEY_FILE).write_text(key + "\n", encoding="utf-8", newline="\n")
        size, stated = made.stat().st_size, tree_cooked_game(tree)
        if size > stated:
            shutil.rmtree(part, ignore_errors=True)
            raise DataError("the data made for %s is %d bytes, more than the %d of COOKED_GAME (%s/src/lib.rs): every setup would ask "
                            "for too little room" % (key, size, stated, IMPORTER_DIR), "fail")
        if over_budget(cost):
            shutil.rmtree(part, ignore_errors=True)
            raise DataError("the import of %s took %s: find what became slower or larger before a player's laptop or phone does "
                            "(IMPORT_SECONDS, IMPORT_MB)" % (key, over_budget(cost)), "fail")
        final = self.root / key
        shutil.rmtree(final, ignore_errors=True)
        os.replace(part, final)
        self.registry.put(key, final / "game.pak", "made", now)
        with open(log, "ab") as f:
            took = "" if cost is None else ", %.0f s of processor time, %.0f MB at most" % cost
            f.write(("made %s in %.0f s%s\n" % (key, self.clock() - started, took)).encode())
        return final / "game.pak", "made", key

    # --- folders made elsewhere ------------------------------------------------------------------------------------------------

    def adopt(self, folders, now=None):
        """Registers data folders under the keys they say (key.txt), by reading only. Returns [(folder, key or None, text)]: a folder
        that says none, or whose game.pak is not that key's, is left where it is and reported (key None)."""
        report = []
        for folder in [pathlib.Path(f) for f in folders]:
            pak = folder / "game.pak"
            try:
                store, disc = read_header(pak)
            except ValueError as error:
                report.append((folder, None, "left where it is: %s" % error))
                continue
            try:
                key = (folder / KEY_FILE).read_text(encoding="utf-8").strip()
            except OSError:
                report.append((folder, None, "left where it is: no %s says which importer made it" % KEY_FILE))
                continue
            if not re.fullmatch(r"%s-%d-[0-9a-f]{12}" % (re.escape(disc), store), key):
                report.append((folder, None, "left where it is: %s says %s, its game.pak is store %d of %s" % (KEY_FILE, key[:40], store, disc)))
                continue
            row = self.registry.find(key)
            if row is not None and pathlib.Path(row["path"]).is_file():
                report.append((folder, key, "already registered as %s" % key))
                continue
            self.registry.put(key, pak, "adopted", now)
            report.append((folder, key, "registered as %s" % key))
        return report

    # --- the old ones are removed ----------------------------------------------------------------------------------------------

    def clean(self, free_bytes, now=None, days=UNUSED_DAYS, floor=FREE_FLOOR_BYTES):
        """When D: has under `floor` bytes free: the folders made here that no run used for `days` days are removed (a folder
        registered from outside is unregistered only, never deleted). Returns [(key, what was done)]."""
        if free_bytes >= floor:
            return []
        now = now or datetime.datetime.now()
        done, drop = [], []
        for r in self.registry.read():
            try:
                used = datetime.datetime.fromisoformat(r["last used"])
            except ValueError:
                continue
            if (now - used).days < days:
                continue
            pak = pathlib.Path(r["path"])
            if r["how"] == "made" and pak.parent.parent == self.root and pak.parent.is_dir():
                shutil.rmtree(pak.parent, ignore_errors=True)
                done.append((r["key"], "removed %s (unused %d days)" % (pak.parent, (now - used).days)))
            else:
                done.append((r["key"], "unregistered; %s is left where it is (unused %d days)" % (pak.parent, (now - used).days)))
            drop.append(r["key"])
        if drop:
            self.registry.drop(drop)
        return done


# The command -----------------------------------------------------------------------------------------------------------------


def main(argv=None):
    import argparse
    p = argparse.ArgumentParser(prog="gamedata.py", description=__doc__.split("\n")[0])
    p.add_argument("command", choices=("list", "adopt", "path", "make", "clean"))
    p.add_argument("disc", nargs="?")
    p.add_argument("--root", default=str(ROOT))
    p.add_argument("--tree", default=str(HERE.parent.parent))
    p.add_argument("--folders", nargs="*", default=None, help="adopt: the folders to register")
    p.add_argument("--importer", default="", help="make: the nebula-import program (default: the tree's gate build)")
    p.add_argument("--min-free-gb", type=float, default=FREE_FLOOR_BYTES / 1e9)
    a = p.parse_args(argv)
    data = GameData(a.root)
    if a.command == "list":
        for r in data.registry.read():
            print("%s\t%s\t%s\tlast used %s" % (r["key"], r["path"], r["how"], r["last used"]))
        return 0
    if a.command == "adopt":
        for folder, key, text in data.adopt(a.folders or []):
            print("%s: %s" % (folder, text))
        return 0
    if a.command == "clean":
        for key, text in data.clean(shutil.disk_usage(a.root if pathlib.Path(a.root).exists() else ".").free, floor=a.min_free_gb * 1e9):
            print("%s: %s" % (key, text))
        return 0
    if a.disc not in DISC_IMAGES:
        print("gamedata.py: %s needs a disc: %s" % (a.command, ", ".join(DISC_IMAGES)), file=sys.stderr)
        return 2
    if a.command == "make":
        # Cooking a disc loads the machine: started by hand it waits while a speed measure runs (the gate sets NEBULA_NO_MEASURE_WAIT).
        import measure_wait
        if measure_wait.wait(minutes=None if os.environ.get("NEBULA_MEASURE_WAIT_MINUTES") else measure_wait.AGENT_MINUTES) == "went on":
            print("gamedata.py: the speed measure still runs: nothing is made; run the command again when it has ended", file=sys.stderr)
            return 3
    if a.command == "path":
        tree = pathlib.Path(a.tree)
        pak = data.lookup(key_of(a.disc, tree_store_version(tree), importer_tree_hash(GIT, tree)))
        print(pak or "(not made)")
        return 0 if pak else 1
    importer = a.importer or str(pathlib.Path("D:/NebulaWork/build") / ("gate-" + pathlib.Path(a.tree).name) / "bins" / "nebula-import.exe")
    log = pathlib.Path(a.root) / ("make-%s.log" % a.disc)
    log.parent.mkdir(parents=True, exist_ok=True)
    try:
        started = time.time()
        pak, how, key = data.ensure(a.disc, a.tree, importer, log)
    except DataError as error:
        print("gamedata.py: %s: %s" % (error.kind, error), file=sys.stderr)
        return 1
    print("%s: %s %s (%.0f s)" % (key, how, pak, time.time() - started))
    return 0


if __name__ == "__main__":
    sys.exit(main())
