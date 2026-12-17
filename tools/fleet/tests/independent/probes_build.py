"""Accelerated builds: the kept shaders of tools/dev/compile_rt_shaders.py, with the real compiler on a private copy of the shader folders.
Truth is the same program with NEBULA_SHADER_CACHE=0 in a folder of its own, and the compiler's own list of the files it reads."""
import glob
import os
import pathlib
import re
import shutil
import subprocess
import sys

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


@probe("build.shader.two-at-once", "broken", "compile_rt_shaders.py", "two builds in one folder at the same time: one of them fails, or the header is wrong")
def two(t):
    s = Shaders(t)
    both = [s.start() for _ in range(2)]
    ends = [(p.communicate(), p.returncode) for p in both]
    bad, words = s.same()
    codes = [c for _, c in ends]
    return bad or any(codes), "exits %s; then %s %s" % (codes, words, " ".join((o[1] or "")[-160:] for o, c in ends if c).replace("\n", " "))


@probe("build.shader.step-inputs", "broken", "runtime/src/render/rt/rt_sources.cmake",
       "a Python file of the shader step that the build does not name as its input: an edit of it starts no step")
def step_inputs(t):
    t.need("tools/dev/shader_cache.py")
    cmake = t.need("runtime/src/render/rt/rt_sources.cmake").read_text(encoding="utf-8")
    source = t.need("tools/dev/compile_rt_shaders.py").read_text(encoding="utf-8")
    uses = ["compile_rt_shaders.py"] + [n + ".py" for n in re.findall(r"^import (\w+)", source, re.M) if (t.tree / "tools/dev" / (n + ".py")).is_file()]
    inputs = "\n".join(l for l in cmake.splitlines() if "galaxy_rt_shader_inputs" in l or "DEPENDS" in l)
    left = [n for n in uses if n not in inputs]
    return bool(left), "uses %s, not named as inputs: %s" % (uses, left)
