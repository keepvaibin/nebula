# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Compiled shaders kept by content, for compile_rt_shaders.py; and what a source includes, for compile_programs.py too.

A shader is compiled again only when something that decides its bytes changed: the compiler (its program and the
libraries beside it, by content), the command's options, or the text of the source and of every file it can include. What
a source can include is read from its `#include` lines, in any branch of any `#if`, so the set is never smaller than what
the compiler reads (`includes_check` compares the two). An include that names its file by a macro cannot be read so, and
the build refuses it (`refused`). A source with an include that is found nowhere takes every shader file of the folders as
its inputs.

Only a compile that said nothing is kept, so a kept shader is one that compiled with no message. A kept file holds its
own SHA-256 in front of the bytes: one cut short or changed on the disk is compiled again. Files are put in place by a
rename, so a build stopped half way leaves none that looks whole. NEBULA_SHADER_CACHE=0 compiles everything and keeps
nothing (the comparison a clean build is judged by)."""
import concurrent.futures
import hashlib
import os
import re
import subprocess
import sys
import threading
import time

FORMAT = b"nebula-shader-cache-2"
INCLUDE = re.compile(r'#[ \t]*include(?![A-Za-z0-9_])[ \t]*([^\n]*)')
QUOTED = re.compile(r'"([^"\n]+)"|<([^>\n]+)>')
# A string (kept), or a comment (a blank to the compiler).
COMMENT = re.compile(r'("(?:[^"\\\n]|\\.)*")|//[^\n]*|/\*.*?(?:\*/|\Z)', re.S)
# What a compiler is made of, beside its own program.
COMPILER_PARTS = ("dxcompiler.dll", "dxil.dll", "libdxcompiler.so", "libdxil.so", "libdxcompiler.dylib", "d3dcompiler_47.dll",
                  "../lib/libdxcompiler.so", "../lib/libdxil.so", "../lib/libdxcompiler.dylib")
KEEP_BYTES = 768 << 20  # shaders of earlier edits kept beside the ones in use, so that taking an edit back costs nothing


def jobs():
    asked = os.environ.get("JOBS", "")
    if asked.isdigit() and int(asked) > 0:
        return int(asked)
    return max(1, min(16, os.cpu_count() or 1))


def compiler_id(program):
    """The compiler by content: its program, the libraries beside it and the version line it prints."""
    import shutil
    found = shutil.which(program) or program
    real = os.path.realpath(found)
    digest = hashlib.sha256(FORMAT)
    for folder in {os.path.dirname(found), os.path.dirname(real)}:
        for part in COMPILER_PARTS:
            path = os.path.join(folder, part)
            if os.path.isfile(path):
                with open(path, "rb") as f:
                    digest.update(part.encode() + b"\0" + hashlib.sha256(f.read()).digest())
    with open(real, "rb") as f:
        digest.update(hashlib.sha256(f.read()).digest())
    said = subprocess.run([program, "--version"], capture_output=True)
    digest.update(said.stdout)
    return digest.hexdigest()


class Sources:
    """The shader files: their texts and what each can include."""

    def __init__(self, include_folders, every_folder):
        self.include_folders = [os.path.normpath(p) for p in include_folders]
        self.every_folder = [os.path.normpath(p) for p in every_folder]
        self._text = {}
        self._named = {}
        self._closures = {}
        self._every = None

    def text(self, path):
        path = os.path.normpath(path)
        if path not in self._text:
            with open(path, "rb") as f:
                self._text[path] = f.read()
        return self._text[path]

    def every(self):
        if self._every is None:
            self._every = sorted(os.path.normpath(os.path.join(folder, name)) for folder in self.every_folder
                                 for name in os.listdir(folder) if name.endswith((".hlsl", ".hlsli", ".h")))
        return self._every

    def includes(self, path):
        """([(name, whether the compiler reads the line)], [a line that names no file]) of one file. A name inside a
        comment counts as an input where such a file is (galaxy_native_spirv puts that file's text there too)."""
        path = os.path.normpath(path)
        if path not in self._named:
            raw = self.text(path).decode("utf-8", "replace").replace("\\\r\n", "").replace("\\\n", "").replace("\r\n", "\n")
            read = COMMENT.sub(lambda m: m.group(1) or " ", raw)
            names, unread = {}, []
            for text, real in ((raw, False), (read, True)):
                for line in INCLUDE.findall(text):
                    named = QUOTED.match(line)
                    if named:
                        name = named.group(1) or named.group(2)
                        names[name] = names.get(name, False) or real
                    elif real:
                        unread.append(line.strip())
            if "__has_include" in read:
                unread.append("__has_include")
            self._named[path] = (sorted(names.items()), unread)
        return self._named[path]

    def refused(self, source):
        """The includes of `source` and of what it reads that name no file, each a line for the build's message."""
        return ["%s: an #include that names no file (%s): its key could not hold what it reads" % (path, line)
                for path in self.closure(source)[0] for line in self.includes(path)[1]]

    def closure(self, source):
        """(the files `source` can read, whether every include was followed), the source first and the rest by name."""
        source = os.path.normpath(source)
        if source in self._closures:
            return self._closures[source]
        seen, pending, followed = {source}, [source], True
        while pending:
            path = pending.pop()
            names, unread = self.includes(path)
            if unread:
                followed = False
            for name, real in names:
                # Every place the name is found is an input, not only the first: the compiler's own order decides between
                # them, and a key that holds both is right whichever it takes.
                places = {os.path.normpath(os.path.join(folder, name)) for folder in [os.path.dirname(path)] + self.include_folders}
                found = [p for p in sorted(places) if os.path.isfile(p)]
                if not found and real:
                    followed = False
                for place in found:
                    if place not in seen:
                        seen.add(place)
                        pending.append(place)
        if not followed:
            seen.update(self.every())
        self._closures[source] = ([source] + sorted(seen - {source}), followed)
        return self._closures[source]


def key_of(compiler, command, files, root, sources):
    """`command`: the options with no path of this machine in them; `files`: the source's closure."""
    digest = hashlib.sha256(FORMAT + b"\0" + compiler.encode())
    for word in command:
        digest.update(b"\0" + word.encode())
    for path in files:
        digest.update(b"\1" + os.path.relpath(path, root).replace("\\", "/").encode() + b"\0")
        digest.update(hashlib.sha256(sources.text(path).replace(b"\r\n", b"\n")).digest())
    return digest.hexdigest()


class Store:
    def __init__(self, folder):
        self.folder = folder
        self.used = set()
        self.on = os.environ.get("NEBULA_SHADER_CACHE", "1") != "0"
        if self.on:
            os.makedirs(folder, exist_ok=True)

    def get(self, key):
        if not self.on:
            return None
        self.used.add(key)
        path = os.path.join(self.folder, key)
        try:
            with open(path, "rb") as f:
                data = f.read()
        except OSError:
            return None
        if len(data) <= 32 or hashlib.sha256(data[32:]).digest() != data[:32]:
            return None
        try:
            os.utime(path)
        except OSError:
            pass
        return data[32:]

    def put(self, key, data):
        if not self.on:
            return
        self.used.add(key)
        path = os.path.join(self.folder, key)
        temp = "%s.%d.%d.tmp" % (path, os.getpid(), threading.get_ident())
        with open(temp, "wb") as f:
            f.write(hashlib.sha256(data).digest() + data)
        for wait in (0.02, 0.1, 0.5, 2, None):
            try:
                os.replace(temp, path)
                return
            except PermissionError:
                # Another shader step of this folder reads or writes the same shader. Its key names all that decides its
                # bytes: what is there is as good, when it is whole.
                if self.get(key) == data:
                    os.remove(temp)
                    return
                if wait is None:
                    raise
                time.sleep(wait)

    def prune(self):
        """The oldest shaders no source of this tree compiles to now, past KEEP_BYTES of them, and the rests of stopped builds."""
        if not self.on:
            return
        spare = []
        for entry in os.scandir(self.folder):
            try:
                if entry.name.endswith(".tmp"):
                    # Not a file another step is writing at this moment.
                    if time.time() - entry.stat().st_mtime > 3600:
                        os.remove(entry.path)
                elif entry.name not in self.used:
                    spare.append((entry.stat().st_mtime, entry.stat().st_size, entry.path))
            except (OSError, ValueError, IndexError):
                continue
        total = 0
        for _, size, path in sorted(spare, reverse=True):
            total += size
            if total > KEEP_BYTES:
                try:
                    os.remove(path)
                except OSError:
                    pass


def write_if_changed(path, data):
    """Puts `data` at `path` by a rename, leaving a file that already holds it (and its time) alone. True when written."""
    try:
        with open(path, "rb") as f:
            if f.read() == data:
                return False
    except OSError:
        pass
    temp = "%s.%d.tmp" % (path, os.getpid())
    with open(temp, "wb") as f:
        f.write(data)
    os.replace(temp, path)
    return True


def write_depfile(path, output, files):
    """Every file `output` was made from, for ninja: one outside the folders the build names is an input as well."""
    def name(p):
        return os.path.abspath(p).replace("\\", "/").replace(" ", "\\ ").replace("#", "\\#").replace("$", "$$")

    text = name(output) + ":" + "".join(" \\\n  " + name(f) for f in sorted(set(files))) + "\n"
    write_if_changed(path, text.encode("utf-8"))


def compile_all(units, dxc, store, sources, root):
    """[(bytes or None, fault)] in the units' order. A unit is (label, source, options, target): `options` with no path,
    `target` the object file the compiler writes. The largest sources start first: one shader is most of the tracer's
    compile time, and started last it would run alone."""
    compiler = compiler_id(dxc)
    counts = {"kept": 0, "compiled": 0}
    lock = threading.Lock()

    def one(unit):
        label, source, options, target = unit
        files, followed = sources.closure(source)
        refused = [] if followed else sources.refused(source)
        if refused:
            return None, "%s: %s" % (label, refused[0])
        key = key_of(compiler, options + ["source:" + os.path.relpath(source, root).replace("\\", "/")], files, root, sources)
        data = store.get(key)
        if data is not None:
            write_if_changed(target, data)
            with lock:
                counts["kept"] += 1
            return data, ""
        if os.path.exists(target):
            os.remove(target)
        command = [dxc] + options
        for folder in sources.include_folders:
            command += ["-I", folder]
        done = subprocess.run(command + [source, "-Fo", target], capture_output=True, text=True, encoding="utf-8", errors="replace")
        said = (done.stdout + done.stderr).strip()
        if done.returncode != 0 or said or not os.path.exists(target):
            if os.path.exists(target):
                os.remove(target)
            return None, "%s: %s" % (label, said or "no output")
        with open(target, "rb") as f:
            data = f.read()
        # A source edited while it was compiled: its bytes may be of either text, so they are not kept under this one.
        again = Sources(sources.include_folders, sources.every_folder)
        if key_of(compiler, options + ["source:" + os.path.relpath(source, root).replace("\\", "/")], again.closure(source)[0], root, again) == key:
            store.put(key, data)
        with lock:
            counts["compiled"] += 1
        return data, ""

    def weight(unit):
        return -sum(len(sources.text(p)) for p in sources.closure(unit[1])[0])

    order = sorted(range(len(units)), key=lambda i: weight(units[i]))
    made = [None] * len(units)
    with concurrent.futures.ThreadPoolExecutor(jobs()) as pool:
        for i, result in zip(order, pool.map(lambda i: one(units[i]), order)):
            made[i] = result
    if all(fault == "" for _, fault in made):
        store.prune()
    return made, counts


def includes_check(dxc, units, sources):
    """The files the compiler itself reads for each unit (dxc -M) against `closure`: a list of what closure misses."""
    missed = []

    def one(unit):
        label, source, options, _ = unit
        command = [dxc] + [o for o in options if o != "-WX"]
        for folder in sources.include_folders:
            command += ["-I", folder]
        done = subprocess.run(command + ["-M", source], capture_output=True, text=True, encoding="utf-8", errors="replace")
        if done.returncode != 0:
            return ["%s: dxc -M: %s" % (label, (done.stdout + done.stderr).strip()[:300])]
        text = done.stdout.replace("\\\r\n", " ").replace("\\\n", " ")
        text = re.sub(r"^[^\n]*?:(?=\s)", "", text, count=1)
        # One file a line or parted by blanks; a blank inside a name is written `\ `.
        read = {os.path.normcase(os.path.abspath(p.replace("\\ ", " "))) for p in re.split(r"(?<!\\)\s+", text.strip()) if p}
        if not read:
            return ["%s: dxc -M named no file" % label]
        have = {os.path.normcase(os.path.abspath(p)) for p in sources.closure(source)[0]}
        return ["%s reads %s, which its key leaves out" % (label, p) for p in sorted(read - have)]

    with concurrent.futures.ThreadPoolExecutor(jobs()) as pool:
        for faults in pool.map(one, units):
            missed += faults
    return missed


if __name__ == "__main__":
    sys.exit("shader_cache.py is a part of compile_rt_shaders.py and compile_programs.py")
