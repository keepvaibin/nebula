"""harness_luma_cache_test.py: instrument.py's cache (NEBULA_LUMA_CACHE) gives the bytes a parse gives, and only then.

python -X utf8 -I tools/lumacore/tests/harness_luma_cache_test.py [--work DIR] [--tool DIR]

Two small trees, each with its own copy of the tool (from --tool, else from this tree) and its own build folder, in
folders of different names. No game, no game source. Whether a run parsed is read from what Python imported: gen_types
is imported only for a parse. Held: the same bytes with no cache, an empty one and a full one, and in the other tree;
only a header's date changed: no parse; a changed source, header, header outside the trees, flag, tool, a damaged or
torn entry, a new header earlier on the search path or one that answers __has_include: a parse, and its bytes (a new header
no include can mean: no parse). The two CPU levels and the speed profile share an entry, unless the source reads what
they change. And the cache stays under its limit, oldest first. Exit 0 when every case holds.
"""
import json
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent.parent
OUTPUTS = ("", ".numbers", ".types", ".rows", ".functions", ".texts", ".places", ".needs", ".left", ".globals", ".d")
SOURCE = """#include <away.h>
#include "helper.hpp"
#if __has_include("extra.hpp")
#include "extra.hpp"
#endif
struct Thing {
    int mValue;
    int get() const;
};
int Thing::get() const { return mValue * kFactor; }
int thingSum(const Thing& a, const Thing& b) { return a.get() + b.get() + kAway; }
"""

failed = []


def check(held, what):
    if not held:
        failed.append(what)
        print("FAIL", what)


def find_compiler():
    named = shutil.which("clang++") or "C:/Program Files/LLVM/bin/clang++.exe"
    if not os.path.isfile(named):
        return None
    r = subprocess.run([sys.executable, "-X", "utf8", str(HERE / "instrument.py"), "--check-libclang", "--compiler", named],
                       capture_output=True, text=True, errors="replace")
    return named if r.returncode == 0 else None


class Tree:
    def __init__(self, work, name, tool, compiler, away):
        self.top, self.build = work / name / "tree", work / name / "build-of-it"
        for rel in ("tools/lumacore/instrument.py", "tools/lumacore/gen_types.py", "tools/gate/selftest_guard.py"):
            source = tool.parent / rel.split("/", 1)[1] if rel.startswith("tools/gate") else tool / rel.rsplit("/", 1)[1]
            self.write(rel, source.read_bytes())
        self.write("src/Game/thing.cpp", SOURCE.encode())
        self.write("include/helper.hpp", b"#pragma once\nstatic const int kFactor = 3;\n")
        (self.top / "first").mkdir(parents=True, exist_ok=True)
        self.compiler, self.away, self.flags = compiler, away, []
        self.copy = self.build / "luma" / "Game" / "thing.cpp"
        self.copy.parent.mkdir(parents=True, exist_ok=True)

    def write(self, rel, data, age=60):
        path = self.top / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(data)
        # A file written since a run began is not kept by it: these stand a minute back, as a checkout's files do.
        os.utime(path, (time.time() - age,) * 2)

    def run(self, cache):
        """(parsed, {suffix: bytes}); the outputs are removed first, so each comes from this run."""
        for suffix in OUTPUTS:
            pathlib.Path(str(self.copy) + suffix).unlink(missing_ok=True)
        args = [self.compiler, "-I%s" % (self.top / "first").as_posix(), "-I%s" % (self.top / "include").as_posix(),
                "-isystem", self.away.as_posix(), "-iquote%s" % (self.top / "src/Game").as_posix(), "-std=gnu++17",
                *self.flags, "-c", str(self.copy)]
        commands = self.build / "compile_commands.json"
        entry = {"directory": str(self.build), "arguments": args, "file": str(self.copy)}
        commands.write_text("[\n" + json.dumps(entry, indent=2) + "\n]\n", encoding="utf-8")
        env = {k: v for k, v in os.environ.items() if k != "NEBULA_LUMA_CACHE"}
        if cache:
            env["NEBULA_LUMA_CACHE"] = str(cache)
        r = subprocess.run([sys.executable, "-X", "utf8", "-X", "importtime", "-B", str(self.top / "tools/lumacore/instrument.py"),
                            str(self.top / "src/Game/thing.cpp"), str(self.copy), "--commands", str(commands),
                            "--root", str(self.top / "src"), "--depfile", str(self.copy) + ".d"],
                           capture_output=True, text=True, encoding="utf-8", errors="replace", env=env)
        if r.returncode:
            sys.exit("harness_luma_cache_test.py: instrument.py failed:\n" + "\n".join(
                x for x in (r.stdout + r.stderr).splitlines() if not x.startswith("import time:"))[-3000:])
        parsed = any(x.startswith("import time:") and x.split("|")[-1].strip() == "gen_types" for x in r.stderr.splitlines())
        return parsed, {s: pathlib.Path(str(self.copy) + s).read_bytes() for s in OUTPUTS}


def differing(a, b):
    return [s or ".cpp" for s in OUTPUTS if a[s] != b[s]]


def held_and_parsed(tree, cache, what, parse):
    """A run with the cache: whether it parsed, and its bytes against a run of the same state without one."""
    parsed, got = tree.run(cache)
    want = tree.run(None)[1]
    check(parsed == parse, "%s: %s" % (what, "taken from the cache, not parsed" if parse else "parsed, not taken from the cache"))
    check(not differing(got, want), "%s: other bytes than without the cache: %s" % (what, differing(got, want)))
    return got


def cases(work, tool, compiler):
    away = work / "away"
    away.mkdir()
    (away / "away.h").write_bytes(b"static const int kAway = 1;\n")
    a, b = Tree(work, "one", tool, compiler, away), Tree(work, "the-second-one", tool, compiler, away)
    cache = work / "cache"

    without = a.run(None)[1]
    empty = held_and_parsed(a, cache, "an empty cache", True)
    check(not differing(without, empty), "an empty cache changed the result: %s" % differing(without, empty))
    check(len(list(cache.rglob("*.entry"))) == 1, "no entry was kept")
    held_and_parsed(a, cache, "a full cache", False)

    got = held_and_parsed(b, cache, "the other tree", False)
    for suffix, data in got.items():
        check(b"/one/" not in data and b"\\one\\" not in data, "the other tree's %s names the first tree" % (suffix or ".cpp"))
    check(b"the-second-one" in got[""] and b"the-second-one" in got[".d"], "the other tree's result does not name it")

    a.write("include/helper.hpp", (a.top / "include/helper.hpp").read_bytes(), age=30)
    held_and_parsed(a, cache, "only a header's date changed", False)
    a.write("include/helper.hpp", b"#pragma once\nstatic const int kFactor = 4;\n")
    held_and_parsed(a, cache, "a changed header", True)
    held_and_parsed(a, cache, "a changed header, again", False)

    a.write("src/Game/thing.cpp", SOURCE.encode() + b"int thingZero() { return 0; }\n")
    held_and_parsed(a, cache, "a changed source", True)

    (away / "away.h").write_bytes(b"static const int kAway = 22;\n")
    held_and_parsed(a, cache, "a changed header outside the tree", True)

    a.flags = ["-DTHING=1"]
    held_and_parsed(a, cache, "a changed flag", True)
    a.flags = []

    for name in ("instrument.py", "gen_types.py"):
        path = a.top / "tools/lumacore" / name
        a.write("tools/lumacore/" + name, path.read_bytes() + b"# changed\n")
        held_and_parsed(a, cache, "a changed " + name, True)

    one = work / "cache-one"
    held_and_parsed(a, one, "the damaged case's first run", True)
    for entry in one.rglob("*.entry"):
        data = bytearray(entry.read_bytes())
        data[-1] ^= 1
        entry.write_bytes(bytes(data))
    held_and_parsed(a, one, "a damaged entry", True)
    held_and_parsed(a, one, "the entry put right", False)
    # Torn entries, as a machine that stops leaves them: cut short, its full length with zeros at the end, all zeros;
    # and one longer than it says. Each is refused, and the run that refuses it writes a whole one.
    torn = (("a cut entry", lambda d: d[:len(d) // 2]), ("an entry whose end is zeros", lambda d: d[:-64] + bytes(64)),
            ("an entry of zeros", lambda d: bytes(len(d))), ("an entry longer than it says", lambda d: d + b"\0"))
    for what, tear in torn:
        for entry in one.rglob("*.entry"):
            entry.write_bytes(tear(entry.read_bytes()))
        held_and_parsed(a, one, what, True)
        held_and_parsed(a, one, what + ", put right", False)
    check(not list(one.rglob("*.part")), "a half-written file is left")

    a.write("first/helper.hpp", b"#pragma once\nstatic const int kFactor = 5;\n")
    got = held_and_parsed(a, one, "a new header earlier on the search path", True)
    check("first/helper.hpp" in got[".d"].decode().replace("\\", "/"), "the new header earlier on the path is not the one read")
    a.write("include/unrelated.hpp", b"#pragma once\n")
    held_and_parsed(a, one, "a new header that no include can mean", False)
    a.write("first/away.h", b"static const int kAway = 4;\n")
    held_and_parsed(a, one, "a new header that shadows one outside the tree", True)
    a.write("include/extra.hpp", b"#pragma once\nstatic const int kExtra = 1;\n")
    held_and_parsed(a, one, "a new header that answers __has_include", True)

    if platform.machine().lower() in ("amd64", "x86_64"):
        levels(a, work / "cache-levels")


def levels(a, cache):
    """The two CPU levels and the speed profile: one entry answers them all while nothing reads what they change."""
    a.flags = ["-march=x86-64-v2"]
    low = held_and_parsed(a, cache, "the lower CPU level first", True)
    a.flags = ["-march=x86-64-v3"]
    high = held_and_parsed(a, cache, "the higher CPU level, which nothing here reads", False)
    check(not differing(low, high), "the two CPU levels' results differ: %s" % differing(low, high))
    a.flags = ["-march=x86-64-v3", "-flto=thin", "-fprofile-instr-use=%s" % (a.top / "no-such.profdata").as_posix(),
               "-Wprofile-instr-out-of-date"]
    held_and_parsed(a, cache, "the speed profile and ThinLTO", False)
    # A source that asks for the level: each level its own result, and never the other's.
    a.write("src/Game/thing.cpp", SOURCE.encode() + b"#ifdef __AVX2__\nint thingWide() { return 8; }\n#endif\n")
    a.flags = ["-march=x86-64-v2"]
    low = held_and_parsed(a, cache, "a source that reads the level, the lower one", True)
    a.flags = ["-march=x86-64-v3"]
    high = held_and_parsed(a, cache, "a source that reads the level, the higher one", True)
    check(differing(low, high), "a source that reads __AVX2__ has one result for both levels")
    a.flags = ["-march=x86-64-v2"]
    held_and_parsed(a, cache, "the lower level again", False)
    a.flags = []


def seal(instrument):
    """The entry's own seal: whole or nothing, by its size and by its hash, each alone."""
    body = bytes(range(256)) * 4
    data = instrument.sealed(body)
    check(instrument.unsealed(data) == body, "a whole entry is refused")
    check(instrument.unsealed(data + b"x") is None, "an entry longer than it says is taken (the size)")
    check(instrument.unsealed(data[:-1] + bytes([data[-1] ^ 1])) is None, "an entry with a changed byte is taken (the hash)")
    check(instrument.unsealed(data[:-64] + bytes(64)) is None, "an entry whose end is zeros is taken")
    for cut in (0, 5, 20, len(data) // 2, len(data) - 1):
        check(instrument.unsealed(data[:cut]) is None, "an entry cut to %d bytes is taken" % cut)


def trim(work, tool):
    sys.path.insert(0, str(tool))
    import instrument
    seal(instrument)
    root = work / "trimmed-cache"
    for i in range(5):
        path = root / "ab" / ("key%d" % i) / "x.entry"
        path.parent.mkdir(parents=True)
        path.write_bytes(b"x" * 1000)
        os.utime(path, (time.time() - 1000 + i,) * 2)
    instrument.trim_cache(root, 3000)
    left = sorted(p.parent.name for p in root.rglob("*.entry"))
    check(left == ["key3", "key4"], "over the limit, %s are left, not the two used last" % left)
    path.write_bytes(b"x" * 9000)
    instrument.trim_cache(root, 3000)
    check(path.is_file(), "the size was looked at twice within an hour")


def main():
    def option(flag, default):
        return sys.argv[sys.argv.index(flag) + 1] if flag in sys.argv else default

    compiler = find_compiler()
    if not compiler:
        print("luma cache: skipped, no clang++ with a libclang the row generator can use on this machine")
        return 0
    tool = pathlib.Path(option("--tool", str(HERE))).resolve()
    base = option("--work", None)
    if base:
        pathlib.Path(base).mkdir(parents=True, exist_ok=True)
    work = pathlib.Path(tempfile.mkdtemp(prefix="luma-cache-", dir=base)).resolve()
    try:
        cases(work, tool, compiler)
        trim(work, tool)
    finally:
        shutil.rmtree(work, ignore_errors=True)
    print("luma cache: %s" % ("PASS" if not failed else "%d failed" % len(failed)))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
