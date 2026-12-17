"""mod_prepare.py: the tests' copy and its built mods, kept between runs (mod_tests.py). Python 3, standard library.

The copy (<work>/tree) is brought to the sources file by file, and a mod is built only when something its build reads has
changed. The tests asked for (--only) are no part of that: another selection builds the mods it needs and leaves the rest.

A mod's key is the SHA-256 of everything its build reads:
  - every file of its folder in the sources, by name and bytes (its source, luma.json and layers);
  - every file those include, followed through the includes (the shared sources in tests/mods/src). An include in quotes that is
    found nowhere the compiler looks, or one not written as a plain name, makes the key take in every shared source instead. A
    name in angle brackets found nowhere is the compiler's own header, which the compiler's identity stands for;
  - the keys of the mods it needs, when they lie beside it. A mod that needs one that does not (the build then looks in the
    installed game) has no key: it is built each time;
  - the platforms, the lumalink program, the compiler, the SDK, the game's self-description, the variables the build reads, and
    this file and mod_tests.py (how a mod is built is part of what was built).
What a build wrote goes to <work>/mod-store/<key> with each file's hash. A kept build whose files do not hash as recorded is
thrown away and built again; a failed build is never kept. A record is written last and whole, so a run that was ended in
the middle leaves nothing a later run takes for finished.

File hashes are remembered by the file's size and time (<work>/hashes.json). A file written less than RACY seconds before it
was read is read again the next time. What a mod that is taken, and a test that is played, depend on is read whatever its size
and time say (sure): only a file that nothing asked for uses can be an old one in the copy. A run of every test passes check_all:
then each file is read.
"""
import concurrent.futures
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import time

FORMAT = "mod-prepare 1"
CHECKOUT = str(pathlib.Path(__file__).resolve().parents[2]) + os.sep
RACY_NS = 2_000_000_000
STORE_DAYS = 21
# What the build reads of the environment (LumaLink's build.rs, installed.rs, targets.rs; the compiler's own include paths).
VARIABLES = ("LUMALINK_CLANG", "LUMALINK_TARGET", "LUMALINK_TARGETS", "LUMALINK_NEBULA", "LUMA_INCLUDE", "LUMA_LIBRARIES",
             "NEBULA_INSTALL_ROOT", "CPATH", "C_INCLUDE_PATH", "CPLUS_INCLUDE_PATH", "INCLUDE", "CL", "CCC_OVERRIDE_OPTIONS")
INCLUDE = re.compile(rb'^[ \t]*#[ \t]*(?:include|include_next|import|embed)\b[ \t]*(.*?)[ \t\r]*$', re.M)
# The same wherever it stands: an include this finds and INCLUDE does not (after a comment on its line) is one written another way.
ANY_INCLUDE = re.compile(rb'(?:#|%:|\?\?=)(?:[ \t]|/\*[^\n]*?\*/)*(?:include|include_next|import|embed)\b')
PLAIN = re.compile(rb'^(?:"([^"]+)"|<([^>]+)>)')
CODE = (".c", ".cc", ".cpp", ".cxx", ".h", ".hh", ".hpp", ".inc", ".inl")


def write_whole(path, text):
    """The file with `text`, whole or not at all."""
    part = path.with_name(path.name + ".part-%d" % os.getpid())
    part.write_text(text, encoding="utf-8")
    os.replace(part, path)


def read_json(path, kind):
    try:
        data = json.loads(path.read_text(encoding="utf-8"))
    except (OSError, ValueError):
        return kind()
    return data if isinstance(data, kind) else kind()


def listing(root):
    """{path under root with '/': its full path} of every file. Links to folders are followed as a copy follows them."""
    root = str(root)
    if os.path.isfile(root):
        return {"": root}
    found, todo = {}, [("", root)]
    while todo:
        rel, folder = todo.pop()
        with os.scandir(folder) as entries:
            for e in entries:
                name = rel + e.name
                if e.is_dir():
                    todo.append((name + "/", e.path))
                else:
                    found[name] = e.path
    return found


class Hashes:
    """The SHA-256 of files, remembered by size and time. With `trust` off every file is read."""

    def __init__(self, path, trust=True):
        self.path, self.trust = path, trust
        self.kept = {k: v for k, v in read_json(path, dict).items() if isinstance(v, list) and len(v) == 3} if trust else {}
        self.now = {}
        self.read = []      # the files whose bytes were read, in order

    def of(self, path):
        path = str(path)
        if path in self.now:
            return self.now[path][2]
        before = os.stat(path)
        old = self.kept.get(path)
        if old is not None and old[0] == before.st_size and old[1] == before.st_mtime_ns:
            self.now[path] = old
            return old[2]
        began = time.time_ns()
        with open(path, "rb") as f:
            data = f.read()
        self.read.append(path)
        digest = hashlib.sha256(data).hexdigest()
        # A time of 0 matches no file: one written just now may be written again within the clock's step.
        stamp = before.st_mtime_ns if len(data) == before.st_size and began - before.st_mtime_ns > RACY_NS else 0
        self.now[path] = [len(data), stamp, digest]
        return digest

    def many(self, paths):
        """The hashes of all these. A look at a file's size and time is too short for a thread; only reading one is worth it."""
        todo = []
        for path in {str(p) for p in paths} - set(self.now):
            old = self.kept.get(path)
            if old is not None:
                now = os.stat(path)
                if old[0] == now.st_size and old[1] == now.st_mtime_ns:
                    self.now[path] = old
                    continue
            todo.append(path)
        if todo:
            with concurrent.futures.ThreadPoolExecutor(min(16, (os.cpu_count() or 4))) as pool:
                for _ in pool.map(self.of, todo):
                    pass

    def again(self, paths):
        """Reads these files whatever their size and time say, once a run; True when one is not what it was taken for."""
        wrong, seen = False, set(self.read)
        for path in {str(p) for p in paths} - seen:
            taken = self.now.pop(path, None)
            self.kept.pop(path, None)
            if os.path.isfile(path):
                wrong = self.of(path) != (taken or [0, 0, None])[2] and taken is not None or wrong
            else:
                wrong = wrong or taken is not None
        return wrong

    def forget(self, path):
        self.now.pop(str(path), None)
        self.kept.pop(str(path), None)

    def save(self):
        merged = dict(self.kept)
        merged.update(self.now)
        write_whole(self.path, json.dumps({k: v for k, v in merged.items() if v[1]}))


def digest_of(*parts):
    h = hashlib.sha256()
    for part in parts:
        data = part if isinstance(part, bytes) else str(part).encode("utf-8", "surrogatepass")
        h.update(b"%d:" % len(data))
        h.update(data)
    return h.hexdigest()


def compiler_of(lumalink):
    """The compiler lumalink takes when none is given (LumaLink's build.rs default_clang), or the bare name."""
    named = os.environ.get("LUMALINK_CLANG")
    if named:
        return named
    exe = "clang.exe" if os.name == "nt" else "clang"
    own = pathlib.Path(lumalink).parent / "toolchain" / "bin" / exe
    if own.is_file():
        return str(own)
    if os.name == "nt" and os.path.isfile("C:/Program Files/LLVM/bin/clang.exe"):
        return "C:/Program Files/LLVM/bin/clang.exe"
    return shutil.which("clang") or "clang"


def compiler_identity(hashes, compiler):
    """The compiler and the linker beside it by their bytes, and what the compiler calls itself."""
    said = ""
    try:
        said = subprocess.run([compiler, "--version"], capture_output=True, text=True, errors="replace").stdout
    except OSError as error:
        said = "none: %s" % error
    parts = [compiler, said]
    if os.path.isfile(compiler):
        for name in sorted(os.listdir(os.path.dirname(os.path.abspath(compiler)))):
            # LLVM-C and the linker's names are the same toolchain; every lld name is the program that links.
            if re.match(r"^(clang(-\d+)?|ld\.lld|lld(-link)?|ld64\.lld|llvm-c|libllvm.*)(\.exe|\.dll)?$", name, re.I):
                parts += [name, hashes.of(os.path.join(os.path.dirname(os.path.abspath(compiler)), name))]
    return digest_of(*parts)


class Sources:
    """The files the copy is made of: {path in the copy: path in the checkouts}, the mods among them and their keys."""

    def __init__(self, copies, hashes, shared="tests/mods/src"):
        self.hashes, self.shared = hashes, shared + "/"
        self.files = {}
        for source, place in copies:
            for rel, path in listing(source).items():
                self.files[place + ("/" + rel if rel else "")] = path
        # A mod: luma.json beside source/ (mod_tests.mod_folders); tests/mods/src holds shared sources, no mods.
        self.mods = sorted({name[:-len("/luma.json")] for name in self.files if name.endswith("/luma.json")
                            and not name.startswith(self.shared)})
        with_source = set()
        for name in self.files:
            at = name.find("/source/")
            while at >= 0:
                with_source.add(name[:at])
                at = name.find("/source/", at + 1)
        self.mods = [m for m in self.mods if m in with_source]
        self.of_mod = {m: [] for m in self.mods}
        for name in self.files:
            owner = self.owner(name)
            if owner is not None:
                self.of_mod[owner].append(name)
        self.folders = {name.rsplit("/", 1)[0] for name in self.files if "/" in name}
        for folder in list(self.folders):
            while "/" in folder:
                folder = folder.rsplit("/", 1)[0]
                self.folders.add(folder)
        self.included, self.keys = {}, {}
        self.texts = {}     # {a file's hash: what includes() found in those bytes}, kept between runs (Prepared)

    def owner(self, name):
        """The mod a file of the copy belongs to, the innermost, or None."""
        while "/" in name:
            name = name.rsplit("/", 1)[0]
            if name in self.of_mod:
                return name
        return None

    def includes(self, name):
        """([(include name, whether in quotes)], whether one is written another way) of a file of the copy."""
        if name not in self.included:
            digest = self.hashes.of(self.files[name])
            if digest in self.texts:
                names, odd = self.texts[digest]
                self.included[name] = ([(given, quoted) for given, quoted in names], odd)
                return self.included[name]
            with open(self.files[name], "rb") as f:
                text = f.read().replace(b"\\\r\n", b"").replace(b"\\\n", b"")
            names, found = [], list(INCLUDE.finditer(text))
            odd = len(ANY_INCLUDE.findall(text)) != len(found)
            for m in found:
                plain = PLAIN.match(m.group(1))
                if plain is None:
                    odd = True
                else:
                    names.append(((plain.group(1) or plain.group(2)).decode("utf-8", "replace"), plain.group(1) is not None))
            self.included[name] = (names, odd or b"_Pragma" in text and b"include_alias" in text)
            self.texts[digest] = self.included[name]
        return self.included[name]

    def reached(self, mod, sdk_names):
        """(the files outside the mod its sources include, whether an include could not be followed)."""
        todo = [n for n in self.of_mod[mod] if n.lower().endswith(CODE)]
        seen, unknown = set(todo), False
        while todo:
            name = todo.pop()
            names, odd = self.includes(name)
            unknown = unknown or odd
            for given, quoted in names:
                given = given.replace("\\", "/")
                found = [os.path.normpath(folder + "/" + given).replace("\\", "/")
                         for folder in (name.rsplit("/", 1)[0], mod + "/source")]
                hits = [f for f in found if f in self.files]
                if not hits and quoted and given not in sdk_names:
                    unknown = True  # the generated header of a .lum, or a name this reader cannot follow
                for hit in hits:
                    if hit not in seen:
                        seen.add(hit)
                        todo.append(hit)
        own = set(self.of_mod[mod])
        return sorted(seen - own), unknown

    def needs(self, mod):
        try:
            with open(self.files[mod + "/luma.json"], encoding="utf-8") as f:
                manifest = json.load(f)
        except (OSError, ValueError, KeyError):
            return []
        given = manifest.get("needs") if isinstance(manifest, dict) else None
        return [n.get("id") for n in given if isinstance(n, dict) and isinstance(n.get("id"), str)] if isinstance(given, list) else []

    def key(self, mod, base, sdk_names, platforms, path=()):
        """The mod's key, or None when it must be built each time (a need that is not beside it, or a circle of needs)."""
        if mod in self.keys:
            return self.keys[mod]
        if mod in path:
            return None
        parts = [FORMAT, base, " ".join(platforms(mod))]
        for name in sorted(self.of_mod[mod]):
            parts += [name[len(mod):], self.hashes.of(self.files[name])]
        outside, unknown = self.reached(mod, sdk_names)
        if unknown:
            outside = sorted(set(outside) | {n for n in self.files if self.owner(n) is None})
        for name in outside:
            # Where it lies from the mod is part of it: the same include reads another file from another place.
            parts += [os.path.relpath(name, mod).replace("\\", "/"), self.hashes.of(self.files[name])]
        key = ""
        for need in self.needs(mod):
            beside = mod.rsplit("/", 1)[0] + "/" + need
            inner = self.key(beside, base, sdk_names, platforms, path + (mod,)) if beside in self.of_mod else None
            if inner is None:
                key = None
                break
            parts += [need, inner]
        key = digest_of(*parts) if key is not None else None
        # A circle's answer depends on where it was entered: only the outermost mod's is remembered.
        if key is not None or not path:
            self.keys[mod] = key
        return key


def sync_file(source, dest, hashes, there):
    """Makes `dest` hold the bytes of `source`; True when it was written. `there`: whether dest is a file now."""
    if there:
        if hashes.of(dest) == hashes.of(source):
            return False
    else:
        os.makedirs(os.path.dirname(dest), exist_ok=True)
    hashes.forget(dest)
    shutil.copy2(source, dest)
    return True


def remove_empty(root, folders=None):
    """Removes the empty folders under root; given `folders`, only those and the ones they leave empty above them."""
    if folders is None:
        folders = [folder for folder, _, _ in os.walk(root, topdown=False)]
    for folder in folders:
        while folder != str(root) and os.path.isdir(folder) and not os.listdir(folder):
            os.rmdir(folder)
            folder = os.path.dirname(folder)


class Store:
    """Built mods by key: <store>/<key>/files/... and record.json, written last, with each file's hash."""

    def __init__(self, root):
        self.root = pathlib.Path(root)
        self.root.mkdir(parents=True, exist_ok=True)

    def read(self, key):
        """{file under the mod: its hash} of a kept build, or None."""
        record = read_json(self.root / key / "record.json", dict)
        files = record.get("files")
        return files if record.get("format") == FORMAT and isinstance(files, dict) and files else None

    def take(self, key, mod_folder):
        """Puts a kept build's files into the copy's mod folder. Returns {file: hash}, or None when there is none or one of its files is
        not what was recorded (it is then removed)."""
        files = self.read(key)
        if files is None:
            return None
        whole = {}
        for rel, digest in files.items():
            try:
                data = (self.root / key / "files" / rel).read_bytes()
            except OSError:
                data = None
            if data is None or hashlib.sha256(data).hexdigest() != digest:
                print("mod_tests: a kept build is damaged (%s in %s): built again" % (rel, key[:12]), flush=True)
                self.drop(key)
                return None
            whole[rel] = data
        for rel, data in whole.items():
            dest = pathlib.Path(mod_folder) / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
        os.utime(self.root / key / "record.json")
        return files

    def keep(self, key, mod_folder, rels):
        part = self.root / (key + ".part-%d" % os.getpid())
        shutil.rmtree(part, ignore_errors=True)
        files = {}
        for rel in rels:
            data = (pathlib.Path(mod_folder) / rel).read_bytes()
            dest = part / "files" / rel
            dest.parent.mkdir(parents=True, exist_ok=True)
            dest.write_bytes(data)
            files[rel] = hashlib.sha256(data).hexdigest()
        (part / "record.json").write_text(json.dumps({"format": FORMAT, "files": files}, indent=1), encoding="utf-8")
        self.drop(key)
        os.replace(part, self.root / key)
        return files

    def drop(self, key):
        record = self.root / key / "record.json"
        if record.exists():
            record.unlink()     # first: a folder without it is no build
        shutil.rmtree(self.root / key, ignore_errors=True)

    def prune(self, used, days=STORE_DAYS):
        """Removes the builds no run took for `days` days, and what an ended run left half written."""
        old = time.time() - days * 86400
        for entry in list(self.root.iterdir()):
            try:
                stale = (entry.stat().st_mtime < time.time() - 86400 if ".part-" in entry.name
                         else entry.name not in used and (entry / "record.json").stat().st_mtime < old)
            except OSError:
                stale = entry.stat().st_mtime < old
            if stale:
                shutil.rmtree(entry, ignore_errors=True)


def mod_files(folder):
    return {rel: path for rel, path in listing(folder).items()}


class Prepared:
    """The copy under `work` for these inputs. bring() makes it equal the sources with every current build in place; build() builds what
    is asked and not there."""

    def __init__(self, work, copies, lumalink, sdk, names, platforms, how=(), check_all=False):
        self.work, self.tree = pathlib.Path(work), pathlib.Path(work) / "tree"
        self.hashes = Hashes(self.work / "hashes.json", trust=not check_all)
        self.store = Store(self.work / "mod-store")
        self.check_all = check_all
        self.sources = Sources(copies, self.hashes)
        # What a file includes, by the hash of its bytes and of the program that reads it: the same bytes are not read for it twice.
        self.reader = self.hashes.of(pathlib.Path(__file__).resolve())
        kept = {} if check_all else read_json(self.work / "includes.json", dict)
        if kept.get("reader") == self.reader and isinstance(kept.get("texts"), dict):
            self.sources.texts = kept["texts"]
        self.texts_before = len(self.sources.texts)
        self.platforms = platforms
        sdk_files, name_files = listing(sdk), listing(names)
        self.sdk_names = set(sdk_files)
        everything = list(self.sources.files.values()) + list(sdk_files.values()) + list(name_files.values())
        self.hashes.many(everything)
        self.base = digest_of(
            FORMAT, *["%s=%s" % (v, os.environ.get(v, "")) for v in VARIABLES],
            self.hashes.of(lumalink), compiler_identity(self.hashes, compiler_of(lumalink)),
            *["%s %s" % (n, self.hashes.of(p)) for n, p in sorted(sdk_files.items())],
            *["%s %s" % (n, self.hashes.of(p)) for n, p in sorted(name_files.items())],
            *[self.hashes.of(p) for p in (pathlib.Path(__file__).resolve(), *how)])
        # {mod: {"key", "files": {file: hash}}}: the build each mod folder of the copy holds.
        self.built = read_json(self.work / "built.json", dict)
        self.counts = {"written": 0, "removed": 0, "built": 0, "kept": 0, "reused": 0}

    def key(self, mod):
        return self.sources.key(mod, self.base, self.sdk_names, self.platforms)

    def sources_path(self, name):
        """A file of the copy by its path in this checkout, or by its place in the copy when it comes from elsewhere (LumaLink's)."""
        path = os.path.normpath(self.sources.files[name])
        return path[len(CHECKOUT):].replace("\\", "/") if os.path.normcase(path).startswith(os.path.normcase(CHECKOUT)) else name

    def inputs_of(self, mod, seen=()):
        """The files of the copy the mod is built from: its own, those they include, and the same of the mods it needs beside it."""
        outside, unknown = self.sources.reached(mod, self.sdk_names)
        found = set(self.sources.of_mod[mod]) | set(outside)
        if unknown:
            found |= {n for n in self.sources.files if n.startswith(self.sources.shared)}
        for need in self.sources.needs(mod):
            beside = mod.rsplit("/", 1)[0] + "/" + need
            if beside in self.sources.of_mod and beside not in seen:
                found |= self.inputs_of(beside, (*seen, mod))
        return found

    def save(self):
        write_whole(self.work / "built.json", json.dumps(self.built, indent=1, sort_keys=True))

    def holds(self, mod):
        """Whether the copy's folder of `mod` holds a whole build of its current key."""
        row = self.built.get(mod)
        key = self.key(mod)
        if key is None or not isinstance(row, dict) or row.get("key") != key or not row.get("files"):
            return False
        for rel, digest in row["files"].items():
            path = self.tree / mod / rel
            if not path.is_file() or self.hashes.of(path) != digest:
                return False
        return True

    def bring(self, own=()):
        """The copy equal to the sources, file by file; a mod's build stays only when it is whole and current. `own`: names of files the
        caller makes beside the copied ones (left alone; the caller writes them again)."""
        # What each mod's current build put there is not a file too many, and its luma.json is the build's (the platforms).
        keep = {}
        for mod in self.sources.mods:
            if self.holds(mod):
                keep.update({mod + "/" + rel: digest for rel, digest in self.built[mod]["files"].items()})
            elif mod in self.built:
                del self.built[mod]
        self.save()     # before the first change: an ended run leaves no row for a folder it had begun to change
        self.own = own
        present = listing(self.tree) if self.tree.is_dir() else {}
        left = set()
        for name, path in present.items():
            if name not in self.sources.files and name not in keep and name.rsplit("/", 1)[-1] not in own:
                os.unlink(path)
                self.hashes.forget(path)
                self.counts["removed"] += 1
                left.add(os.path.dirname(path))
        root = str(self.tree)
        for name, source in self.sources.files.items():
            if name not in keep and sync_file(source, present.get(name) or os.path.join(root, *name.split("/")), self.hashes, name in present):
                self.counts["written"] += 1
        remove_empty(self.tree, None if self.check_all else left)

    def sure(self, names):
        """These files of the copy read, here and where they come from; True when one was not what its size and time said. bring() is then due."""
        wrong = self.hashes.again([p for n in names for p in (self.sources.files.get(n), os.path.join(str(self.tree), *n.split("/"))) if p is not None])
        if wrong:
            self.sources.included.clear()
            self.sources.keys.clear()
        return wrong

    def sure_of(self, mod):
        """sure() of everything the mod is built from, and of what its build made."""
        row = self.built.get(mod)
        return self.sure(self.inputs_of(mod) | {mod + "/" + rel for rel in (row["files"] if isinstance(row, dict) and row.get("files") else ())})

    def take(self, mod):
        """A build of the mod's current key in the copy without building: there already, or from the store."""
        while self.sure_of(mod):
            self.bring(self.own)
        if self.holds(mod):
            self.counts["kept"] += 1
            return True
        key = self.key(mod)
        files = self.store.take(key, self.tree / mod) if key is not None else None
        if files is None:
            return False
        for rel in files:
            self.hashes.forget(self.tree / mod / rel)
        self.built[mod] = {"key": key, "files": files}
        self.counts["reused"] += 1
        return True

    def done(self, mod):
        """After a build of `mod` that went well: what it wrote, kept under its key."""
        sources = {name[len(mod) + 1:]: self.hashes.of(self.sources.files[name]) for name in self.sources.of_mod[mod]}
        wrote = []
        for rel, path in mod_files(self.tree / mod).items():
            self.hashes.forget(path)
            if not rel.startswith("tests/") and sources.get(rel) != self.hashes.of(path):
                wrote.append(rel)   # an example's tests/ is the caller's (write_example_suites), not the build's
        key = self.key(mod)
        self.counts["built"] += 1
        if key is not None and wrote:
            self.built[mod] = {"key": key, "files": self.store.keep(key, self.tree / mod, wrote)}

    def finish(self):
        self.save()
        if len(self.sources.texts) != self.texts_before:
            write_whole(self.work / "includes.json", json.dumps({"reader": self.reader, "texts": self.sources.texts}))
        self.store.prune({row["key"] for row in self.built.values() if isinstance(row, dict) and row.get("key")})
        self.hashes.save()
