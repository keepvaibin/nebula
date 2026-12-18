"""Accelerated builds: the kept shaders of tools/dev/compile_rt_shaders.py, with the real compiler on a private copy of the shader folders.
Truth is the same program with NEBULA_SHADER_CACHE=0 in a folder of its own, and the compiler's own list of the files it reads."""
import argparse
import glob
import inspect
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time
import types

from prove import Absent, probe

SMALL = ("near_time", "clear", "accumulate", "pose", "sharc_clear", "water_fft_rows", "water_ripple_fused")


def compiler():
    for place in [os.environ.get("GALAXY_DXC", "")] + sorted(glob.glob("D:/NebulaWork/deps/dxc-*/bin/x64/dxc.exe"), reverse=True) + [shutil.which("dxc") or ""]:
        if place and os.path.isfile(place):
            return place
    raise Absent("no dxc on this machine")


class Shaders:
    def __init__(self, t, small=True):
        t.need("tools/dev/shader_cache.py")
        self.dxc, self.root = compiler(), t.work / "tree"
        for rel in ("tools/dev", "runtime/shaders", "runtime/src/render/rt"):
            keep = shutil.ignore_patterns("__pycache__", "*.cpp", "*.h", "*_test.py")
            shutil.copytree(t.tree / rel, self.root / rel, ignore=keep)
        self.rt = self.root / "runtime/shaders/rt"
        self.table = self.rt / "shaders.tsv"
        if small:
            rows = self.table.read_text(encoding="utf-8").splitlines()
            kept = [r for r in rows if r.startswith("#") or r.startswith("name\t") or r.split("\t")[0] in SMALL or r.endswith("\traster")]
            self.table.write_text("\n".join(kept) + "\n", encoding="utf-8", newline="\n")
        self.out = t.work / "out"
        self.out.mkdir()
        self.n = 0

    def start(self, folder="kept", dxc=None, **env):
        place = self.out / folder
        place.mkdir(exist_ok=True)
        names = {k: v for k, v in os.environ.items() if k not in ("NEBULA_SHADER_CACHE", "JOBS", "RT_SHADER_NONCE")}
        return subprocess.Popen([sys.executable, "-X", "utf8", "-I", str(self.root / "tools/dev/compile_rt_shaders.py"), "dxil", dxc or self.dxc, str(place / "rt.h")],
                                env=dict(names, **env), stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, encoding="utf-8", errors="replace")

    def make(self, folder="kept", **more):
        """(exit code, its words, the header's bytes)."""
        p = self.start(folder, **more)
        out, err = p.communicate()
        header = self.out / folder / "rt.h"
        return p.returncode, (out + err).strip(), header.read_bytes() if header.is_file() else b""

    def same(self, **more):
        """(whether the kept build's result is not the whole build's, words), the header and the exit both."""
        self.n += 1
        code, said, header = self.make(**more)
        truth_code, truth_said, truth = self.make("whole%d" % self.n, NEBULA_SHADER_CACHE="0")
        bad = code != truth_code or (truth_code == 0 and header != truth)
        return bad, "kept: exit %s, %s; whole: exit %s%s" % (code, said[-110:].replace("\n", " "), truth_code, "" if bad is False else ", another header")


def edited(name, what, change):
    """Compiles, changes something, compiles again with the kept shaders and whole. True = a stale shader in a green build."""
    @probe("build.shader." + name, "broken", "compile_rt_shaders.py", what)
    def run(t):
        s = Shaders(t)
        code, said, first = s.make()
        assert code == 0, said
        change(s)
        bad, words = s.same()
        assert (s.out / ("whole%d" % s.n) / "rt.h").read_bytes() != first, "the change did not change the whole build's header: nothing was tested"
        return bad, words
    return run


def threads(path, words):
    text, n = re.subn(r"\[numthreads\([^)]*\)\]", "[numthreads(%s)]" % words, path.read_text(encoding="utf-8"), count=1)
    assert n == 1, path
    path.write_text(text, encoding="utf-8", newline="\n")


def entry(s):
    old = s.table.read_text(encoding="utf-8")
    new = old.replace("\tsharc_clear\ttable", "\tsharc_resolve\ttable")
    assert new != old
    s.table.write_text(new, encoding="utf-8", newline="\n")


edited("source-edited", "a shader's own text changes", lambda s: threads(s.rt / "rt_clear.hlsl", "3, 5, 1"))
edited("entry-changed", "shaders.tsv names another entry of the same file", entry)


@probe("build.shader.nothing-changed", "good", "compile_rt_shaders.py", "compiled again with no change: the same header, and nothing compiled")
def unchanged(t):
    s = Shaders(t)
    s.make()
    bad, words = s.same()
    return not bad and " 0 compiled" in words, words


@probe("build.shader.every-file", "broken", "shader_cache.Sources.closure",
       "a planted #error in each shader file in turn: a file the compiler reads that the kept build does not notice")
def every_file(t):
    s = Shaders(t, small=False)
    code, said, _ = s.make()
    assert code == 0, said
    folders = [s.rt, s.rt.parent / "water", s.rt.parent / "pbr"]
    missed, over, tested = [], [], 0
    from concurrent.futures import ThreadPoolExecutor
    rows = [r.split("\t") for r in s.table.read_text(encoding="utf-8").splitlines() if r and not r.startswith("#")]
    rows = [r for r in rows if len(r) >= 4 and (s.rt / r[1]).is_file()]

    def reads(row):
        done = subprocess.run([s.dxc, "-nologo", "-T", "lib_6_6" if row[3] == "raster" else "cs_6_6", "-E", row[2], "-HV", "2021", "-I", str(s.rt), "-M", str(s.rt / row[1])],
                              capture_output=True, text=True, encoding="utf-8", errors="replace")
        assert done.returncode == 0, done.stderr[:200]
        return {os.path.normcase(os.path.abspath(p)) for p in re.findall(r"[A-Za-z]:\S+|/\S+", done.stdout) if p.rstrip("\\").endswith((".hlsl", ".hlsli", ".h"))}
    with ThreadPoolExecutor(12) as pool:
        truth = list(pool.map(reads, rows))
    for path in sorted(p for f in folders for p in f.iterdir() if p.suffix in (".hlsl", ".hlsli", ".h")):
        if path.name == "rt_bindings.hlsli":
            continue        # its two copies are compared first, so a change of one is refused before any compile
        wanted = sum(os.path.normcase(os.path.abspath(path)) in r for r in truth)
        old = path.read_bytes()
        path.write_bytes(b'#error "planted"\n' + old)
        try:
            code, said, _ = s.make()
        finally:
            path.write_bytes(old)
        tested += 1
        failed = len(re.findall(r"^\S+ \S+ \(dxil\): ", said, re.M))
        if (wanted > 0) != (code != 0) or failed != wanted:
            (missed if failed < wanted else over).append("%s: %d read it, %d failed" % (path.name, wanted, failed))
    return bool(missed), "%d files tested, %d unnoticed %s, %d beyond the truth %s" % (tested, len(missed), missed[:5], len(over), over[:3])


def with_include(line, where):
    """The first compile with a shader that includes `where` by `line`; the change is then in that file."""
    def run(t):
        s = Shaders(t)
        target = s.rt / "rt_clear.hlsl"
        path = (s.rt / where).resolve()
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text("#define PROBE_THREADS 4\n", encoding="utf-8", newline="\n")
        threads(target, "PROBE_THREADS, 5, 1")
        target.write_text(line + "\n" + target.read_text(encoding="utf-8"), encoding="utf-8", newline="\n")
        code, said, first = s.make()
        if code != 0 and "that names no file" in said:
            return False, "refused: an #include it cannot follow"
        assert code == 0, said
        path.write_text("#define PROBE_THREADS 6\n", encoding="utf-8", newline="\n")
        bad, words = s.same()
        assert (s.out / ("whole%d" % s.n) / "rt.h").read_bytes() != first, "the change did not change the whole build's header: nothing was tested"
        return bad, words
    return run


INCLUDES = [
    ("include-plain", '#include "zz_probe.hlsli"', "zz_probe.hlsli", "an included file changes"),
    ("include-other-folder", '#include "../water/zz_probe.hlsli"', "../water/zz_probe.hlsli", "an included file of the water folder changes"),
    ("include-macro", '#define PROBE_FILE "zz_probe.hlsli"\n#include PROBE_FILE', "zz_probe.hlsli", "a file included by a macro's name changes"),
    ("include-macro-inc", '#define PROBE_FILE "zz_probe.inc"\n#include PROBE_FILE', "zz_probe.inc", "a .inc file included by a macro's name changes"),
    ("include-macro-elsewhere", '#define PROBE_FILE "../zz/zz_probe.hlsli"\n#include PROBE_FILE', "../zz/zz_probe.hlsli",
     "a file of a fourth folder, included by a macro's name, changes"),
    ("include-after-comment", '/* probe */ #include "zz_probe.hlsli"', "zz_probe.hlsli", "a file changes whose #include line begins with a comment"),
]
for name, line, where, what in INCLUDES:
    probe("build.shader." + name, "broken", "shader_cache.Sources.closure", what)(with_include(line, where))


@probe("build.shader.kept-file-damaged", "broken", "shader_cache.Store.get", "every kept file has one byte changed in its middle")
def damaged(t):
    s = Shaders(t)
    s.make()
    for path in (s.out / "kept" / "rt_objects" / "kept").iterdir():
        data = bytearray(path.read_bytes())
        data[len(data) // 2] ^= 1
        path.write_bytes(data)
    return s.same()


@probe("build.shader.kept-file-cut", "broken", "shader_cache.Store.get", "every kept file is cut (a full drive)")
def cut(t):
    s = Shaders(t)
    s.make()
    for path in (s.out / "kept" / "rt_objects" / "kept").iterdir():
        path.write_bytes(path.read_bytes()[:-7])
    return s.same()


@probe("build.shader.other-compiler", "broken", "shader_cache.compiler_id", "the compiler's library is another build (a byte after its end): its shaders must be made again")
def other_compiler(t):
    s = Shaders(t)
    copy = t.work / "dxc"
    shutil.copytree(pathlib.Path(s.dxc).parent, copy)
    s.make(dxc=str(copy / "dxc.exe"))
    with open(copy / "dxcompiler.dll", "ab") as f:
        f.write(b"\0")
    code, said, _ = s.make(dxc=str(copy / "dxc.exe"))
    return " 0 compiled" in said, "exit %s, %s" % (code, said[-100:])


@probe("build.shader.after-a-nonce", "broken", "compile_rt_shaders.py", "a build with RT_SHADER_NONCE (cold pipelines), then one without: no name of the first may stay")
def nonce(t):
    s = Shaders(t)
    s.make(RT_SHADER_NONCE="abc123")
    return s.same()


@probe("build.shader.killed", "broken", "shader_cache.Store.put", "the build is killed in its middle, then made again")
def killed(t):
    import time
    s = Shaders(t)
    p = s.start()
    time.sleep(0.9)
    p.kill()
    p.communicate()
    return s.same()


@probe("build.shader.two-at-once", "broken", "compile_rt_shaders.py", "two builds in one folder at the same time: both end, and the header is wrong")
def two(t):
    s = Shaders(t)
    both = [s.start() for _ in range(2)]
    ends = [(p.communicate(), p.returncode) for p in both]
    bad, words = s.same()
    codes = [c for _, c in ends]        # an exit that is not 0 is no false success: build.shader.kept-file-open asks for it
    return bad, "exits %s; then %s %s" % (codes, words, " ".join((o[1] or "")[-160:] for o, c in ends if c).replace("\n", " "))


@probe("build.shader.kept-file-open", "good", "shader_cache.Store.put", "another build reads the same kept shader while this one puts it there: the bytes are the same, so the build goes on")
def kept_file_open(t):
    m = t.module("tools/dev/shader_cache.py")
    store = m.Store(str(t.work / "kept"))
    store.put("key", b"shader")
    with open(t.work / "kept" / "key", "rb"):
        try:
            store.put("key", b"shader")
        except OSError as error:
            return False, "%s: %s" % (type(error).__name__, str(error)[:60])
    return store.get("key") == b"shader", ""


@probe("build.shader.step-inputs", "broken", "runtime/src/render/rt/rt_sources.cmake",
       "a Python file of the shader step that the build does not name as its input: an edit of it starts no step")
def step_inputs(t):
    t.need("tools/dev/shader_cache.py")
    cmake = t.need("runtime/src/render/rt/rt_sources.cmake").read_text(encoding="utf-8")
    source = t.need("tools/dev/compile_rt_shaders.py").read_text(encoding="utf-8")
    uses = ["compile_rt_shaders.py"] + [n + ".py" for n in re.findall(r"^import (\w+)", source, re.M) if (t.tree / "tools/dev" / (n + ".py")).is_file()]
    inputs = " ".join(c for c in re.findall(r"^\s*\w+\([^()]*(?:\([^()]*\)[^()]*)*\)", re.sub(r"(?m)^\s*#.*$", "", cmake), re.M) if "galaxy_rt_shader_inputs" in c)
    left = [n for n in uses if n not in inputs]
    return bool(left), "uses %s, not named as inputs: %s" % (uses, left)


# fast_build.py: what ninja cannot see -----------------------------------------------------------------------------------------------------

def fast(t):
    return t.module("tools/dev/fast_build.py")


class Work:
    """A git tree with one source, and whole calls of fast_build.run on it. The tools, the configure and ninja are stood in for: an object is made
    again by ninja's own rule alone, when its source is newer than it."""

    def __init__(self, t):
        self.fast, self.tree, self.root = fast(t), t.work / "tree", t.work / "root"
        self.tree.mkdir()
        self.source, self.object = self.tree / "a.cpp", self.root / "msvc" / "Nebula.exe"
        self.at = time.time_ns() - 10 ** 12
        self.write("text A\n", 0)
        for words in (["init", "-q"], ["add", "-A"], ["-c", "user.name=t", "-c", "user.email=t@example.invalid", "commit", "-qm", "one"]):  # release-check: allow
            subprocess.run(["git", "-c", "core.hooksPath=none", "-c", "core.autocrlf=false", "-C", str(self.tree), *words], check=True, capture_output=True,
                           env={k: v for k, v in os.environ.items() if not k.startswith("GIT_")})

    def write(self, text, at):
        self.source.write_text(text, newline="\n")
        os.utime(self.source, ns=(self.at + at * 10 ** 9,) * 2)

    def build(self, later, ok=True, meanwhile=None, killed=False):
        """`meanwhile`: done after the build has read the tree and before ninja compiles; `killed`: the process ends when ninja has compiled."""
        f = self.fast

        class Killed(BaseException):
            pass

        def ninja(folder, targets, jobs):
            if meanwhile:
                meanwhile()
            if not self.object.exists() or self.source.stat().st_mtime_ns > self.object.stat().st_mtime_ns:
                self.object.write_bytes(self.source.read_bytes())
                at = max(self.at + later * 10 ** 9, self.source.stat().st_mtime_ns + 1)
                os.utime(self.object, ns=(at, at))
            if killed:
                # What a killed process does: nothing more. No fault is told and nothing is written down after it.
                f.note_moved = lambda *a, **k: (_ for _ in ()).throw(Killed())
                raise Killed()
            if not ok:
                raise f.Failed("another file's fault")
            return {"start": time.time(), "compiled": time.time(), "edges": [], "text": ""}
        f.find_vs, f.build_environment, f.tool_ids = (lambda: self.root), (lambda *a: dict(os.environ)), (lambda *a: {})
        f.Folder.configure, f.Folder.build = (lambda *a: False), ninja
        args = argparse.Namespace(tree=str(self.tree), root=str(self.root), host=None, profile="release", targets=["Nebula"], bin=None, renderers="d3d12", pak=None, jobs=2,
                                  deps=None, dxc=".", ninja="ninja")
        result = {"spans": {}, "targets": {}}
        kept = os.environ.get("NEBULA_NO_MEASURE_WAIT")
        os.environ["NEBULA_NO_MEASURE_WAIT"] = "1"
        try:
            f.run(args, result)
            assert ok and not killed
        except Killed:
            assert killed
        except f.Failed:
            assert not ok
        finally:
            if kept is None:
                del os.environ["NEBULA_NO_MEASURE_WAIT"]

    def stale(self):
        return self.object.read_bytes() != self.source.read_bytes(), "the object holds %r, the source %r" % (self.object.read_text(), self.source.read_text())


@probe("build.fast.older-copy", "broken", "fast_build.freshen", "an edit was built; the earlier file is put back with its own older time")
def older_copy(t):
    w = Work(t)
    w.build(10)
    w.write("text B\n", 20)
    w.build(30)
    w.write("text A\n", 0)
    w.build(40)
    return w.stale()


@probe("build.fast.older-copy-after-failure", "broken", "fast_build.freshen",
       "the same when the build of the edit ended red after it had compiled this file (another file's fault, a stop, an edit while it built)")
def older_after_failure(t):
    w = Work(t)
    w.build(10)
    w.write("text B\n", 20)
    w.build(30, ok=False)
    w.write("text A\n", 0)
    w.build(40)
    return w.stale()


@probe("build.fast.killed", "broken", "fast_build.run", "the build of an edit was killed after it had compiled this file; then the earlier file is put back with its older time")
def killed_build(t):
    w = Work(t)
    w.build(10)
    w.write("text B\n", 20)
    w.build(30, killed=True)
    w.write("text A\n", 0)
    again(w)
    w.build(40)
    return w.stale()


@probe("build.fast.killed-while-edited", "broken", "fast_build.run",
       "the file was edited while a build ran, that build compiled the edit and was killed; then the earlier file is put back with its older time")
def killed_while_edited(t):
    w = Work(t)
    w.build(10)
    (w.tree / "b.cpp").write_text("another edit\n", newline="\n")
    w.build(30, killed=True, meanwhile=lambda: w.write("text B\n", 25))
    w.write("text A\n", 0)
    again(w)
    w.build(40)
    return w.stale()


@probe("build.fast.branch-and-back", "broken", "fast_build.run", "another branch is built and the first one is checked out again, its file with the time of before (a copy of the folder, a restored backup)")
def branch_and_back(t):
    w = Work(t)
    git = lambda *a: subprocess.run(["git", "-c", "core.hooksPath=none", "-c", "core.autocrlf=false", "-c", "user.name=t", "-c", "user.email=t@example.invalid", "-C", str(w.tree), *a],  # release-check: allow
                                    check=True, capture_output=True, env={k: v for k, v in os.environ.items() if not k.startswith("GIT_")})
    w.build(10)
    git("checkout", "-qb", "other")
    w.write("text B\n", 20)
    git("commit", "-qam", "two")
    w.build(30)
    git("checkout", "-q", "-")
    os.utime(w.source, ns=(w.at, w.at))
    w.build(40)
    return w.stale()


def again(w):
    """A new process: the program's own module, as it is on the disk."""
    import importlib
    w.fast = importlib.reload(w.fast)


@probe("build.fast.same-size-and-time", "broken", "fast_build.Tree", "a file is replaced by another text of the same length that carries the same time")
def same_time(t):
    w = Work(t)
    w.build(10)
    subprocess.run(["git", "-C", str(w.tree), "status"], capture_output=True)
    w.write("text C\n", 0)
    w.build(40)
    return w.stale()


@probe("build.fast.deps-dropped", "broken", "fast_build.Folder.configure",
       "a folder was configured once with --deps (sources that were not checked); without --deps the next build keeps them, and its result says it is a release build")
def deps_dropped(t):
    f = fast(t)
    (t.work / "deps" / "sdl3-src").mkdir(parents=True)
    tree = types.SimpleNamespace(folder=t.work / "tree")
    tree.folder.mkdir()
    # A cmake that does what matters here: the named settings go into the cache beside what it holds.
    script = t.work / "cmake.py"
    script.write_text("import pathlib, sys\nat = pathlib.Path(sys.argv[sys.argv.index('-B') + 1])\ncache = at / 'CMakeCache.txt'\n"
                      "held = dict(l.split('=', 1) for l in cache.read_text().splitlines()) if cache.is_file() else {}\n"
                      "held.update(a[2:].replace('=', ':STRING=', 1).split('=', 1) for a in sys.argv if a.startswith('-D'))\n"
                      "held['CMAKE_HOME_DIRECTORY:STRING'] = sys.argv[sys.argv.index('-S') + 1]\n"
                      "cache.write_text(''.join('%s=%s\\n' % x for x in held.items()))\n(at / 'build.ninja').write_text('')\n")
    cmake = t.work / "cmake.cmd"
    cmake.write_text('@"%s" -I "%s" %%*\n' % (sys.executable, script))
    ninja = t.work / "ninja.exe"
    ninja.write_bytes(b"")
    for deps in (str(t.work / "deps"), None):
        _, settings, why = f.settings_of(types.SimpleNamespace(profile="release", deps=deps), tree)
        # The FidelityFX folder and the rest are the release's own; `NAME=VALUE` with a space would be split by cmd.exe.
        settings = {k: v for k, v in settings.items() if " " not in v}
        folder = f.Folder("msvc", tree.folder, t.work / "root", settings, str(cmake), ninja.as_posix(), dict(os.environ), t.work)
        folder.configure(*["the rules"] * (len(inspect.signature(f.Folder.configure).parameters) - 1))
        held = f.cache_values(folder.at)
        assert bool(why) == bool(deps) and (not deps or "FETCHCONTENT_SOURCE_DIR_SDL3" in held), (why, held)
    left = [k for k in held if k.startswith("FETCHCONTENT_SOURCE_DIR_") and k not in settings]
    return bool(left), "still from the unchecked folder: %s; local_only %s" % (left, bool(why))


def staged(name, what, spoil, kind="broken"):
    @probe("build.fast." + name, kind, "fast_build.stage", what)
    def run(t):
        f = fast(t)
        made, bin_folder = t.work / "made", t.work / "bin"
        made.mkdir()
        for n in ("Nebula.exe", "game.dll"):
            (made / n).write_bytes(b"first " + n.encode())
        plan = {n: made / n for n in ("Nebula.exe", "game.dll")}
        f.stage(plan, bin_folder)
        (made / "game.dll").write_bytes(b"later game.dll")
        spoil(f, made, bin_folder, plan)
        try:
            f.stage(plan, bin_folder)
        except f.Env as error:
            return False, "refused: %s" % error
        wrong = [n for n in plan if (bin_folder / n).read_bytes() != (made / n).read_bytes()]
        extra = sorted(p.name for p in bin_folder.iterdir() if p.name not in plan and p.name != "stage.json")
        return (not wrong and not extra) if kind == "good" else bool(wrong or extra), "wrong %s, beyond the plan %s" % (wrong, extra)
    return run


def half_way(f, made, bin_folder, plan):
    real = f.shutil.copyfile
    f.shutil = types.SimpleNamespace(copyfile=lambda *a: (_ for _ in ()).throw(OSError("no space left")))
    try:
        f.stage(plan, bin_folder)
    except f.Env:
        pass
    finally:
        import shutil
        f.shutil = shutil
    assert f.shutil.copyfile is real


staged("stage", "one program was built again: the folder holds the new one", lambda *a: None, "good")
staged("stage-half-way", "the stage before ended half way, with the drive full", half_way)
staged("stage-by-hand", "a program of the folder was replaced by hand", lambda f, made, b, plan: (b / "Nebula.exe").write_bytes(b"by hand"))
staged("stage-strange", "somebody put a library beside the programs", lambda f, made, b, plan: (b / "other.dll").write_bytes(b"x"))
staged("stage-missing", "a program of the folder was deleted", lambda f, made, b, plan: (b / "Nebula.exe").unlink())


# Whose fault a red build is. A machine's fault is played again as it is; a source's fault is told to the author. ----------------------------

FAULTS = [
    ("locked-program", "machine", "LINK : fatal error LNK1104: cannot open file 'Nebula.exe'"),
    ("library-not-there", "source", "LINK : fatal error LNK1104: cannot open file 'galaxy_sound_new.lib'"),
    ("heap", "machine", "a.cpp(12): fatal error C1060: compiler is out of heap space"),
    ("full-drive", "machine", "LINK : fatal error LNK1180: insufficient disk space to complete link"),
    ("write-fails", "machine", "a.cpp : fatal error C1085: Cannot write compiler generated file: 'a.obj': No space left on device"),
    ("no-commit", "machine", "c1xx : fatal error C3859: Failed to create virtual memory for PCH\nc1xx: note: the paging file is too small for this operation to complete."),
    ("lld-full", "machine", "lld-link: error: failed to write output 'smg_game.dll': no space on device"),
    ("no-header", "source", "a.cpp(3): fatal error C1083: Cannot open include file: 'galaxy/new.h': No such file or directory"),
    ("syntax", "source", "a.cpp(12): error C2143: syntax error: missing ';' before '}'"),
    ("unresolved", "source", "a.obj : error LNK2019: unresolved external symbol f\nNebula.exe : fatal error LNK1120: 1 unresolved externals"),
    ("assert-names-memory", "source", "a.cpp(9): error C2338: static_assert failed: 'the pool is out of memory for 64 lamps'"),
    ("clang", "source", "a.cpp:4:1: error: use of undeclared identifier 'out of memory'"),
    ("shader", "source", "error: validation errors\nrt_sun.hlsl:20:5: error: no matching function for call to 'f'"),
    ("test-tool", "source", "Traceback (most recent call last):\n  File \"compile_rt_shaders.py\", line 9\nPermissionError: rt_table.tsv: Permission denied by the table's own rule"),
]


def fault(name, whose, text):
    @probe("build.fault." + name, "broken", "fast_build.judge", "%s: the %s's fault, told as the other's" % (text.splitlines()[0][:110], whose))
    def run(t):
        f = fast(t)
        log = t.work / "build.log"
        said = "[1/9] cl a.cpp\n[2/9] cl b.cpp\nFAILED: x\ncl.exe /c a.cpp\n%s\nninja: build stopped: subcommand failed.\n" % text
        log.write_text(said)
        told = "machine" if isinstance(f.judge("msvc", 1, said, log), f.Env) else "source"
        return told != whose, "told as the %s's" % told
    return run


for row in FAULTS[:-1]:      # the last is a case no rule on words can decide, kept here as the reason that a failed job's words are not enough
    fault(*row)


@probe("build.fault.both", "broken", "fast_build.judge", "one job ran out of heap and another has a syntax error: the source's fault must be told")
def fault_both(t):
    f = fast(t)
    log = t.work / "build.log"
    said = "[1/9] x\nFAILED: a\n%s\n[2/9] y\nFAILED: b\n%s\nninja: build stopped: subcommand failed.\n" % (FAULTS[2][2], FAULTS[8][2])
    log.write_text(said)
    return isinstance(f.judge("msvc", 1, said, log), f.Env), ""
