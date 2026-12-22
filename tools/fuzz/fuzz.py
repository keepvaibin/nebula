"""fuzz.py: every fuzz target of tools/fuzz built and run for a fixed time from its stored corpus (N-2046; docs/plan/04-GATE-AND-MAIN.md
section 3.3, "Fuzzing"). The long run's part `fuzz` (tools/gate/gate.py fuzz_part) runs it.

  python -X utf8 -I tools/fuzz/fuzz.py run --work DIR [--seconds 300] [--llvm DIR] [--only NAME,...] [--keep DIR]

A target is a libFuzzer program, tools/fuzz/<name>.cpp. Each C++ target's second line is its build (`// clang++ ...`), run from the
tree's root; cook_fuzz links the importer (crates/nebula-import) as a static library built with coverage counters, so libFuzzer is
guided through the Rust cook too, library_fuzz the validator (crates/luma-validate) the same way, and mod_import_fuzz links zlib, liblzma and libarchive from third_party/archive, built by the
game's own cmake/archive_deps.cmake (tools/fuzz/archive) with coverage counters and AddressSanitizer. A target starts from
tests/fuzz/<name>/ (the inputs that once failed: they must pass now; for mod_import_fuzz also its seed-* archives) and, for
cook_fuzz, every file of tests/hostile with its kind's byte first, for mod_import_fuzz every zip, 7z and rar of tests/hostile. An input that crashes, hangs (-timeout) or takes more memory than
-rss_limit_mb is a failure: it is copied into tests/fuzz/<name>/ of the tree, so the corpus keeps it, and the run fails naming it.

--keep DIR: the corpus a target grows is kept in DIR/<name> (D-47): the next run starts from it with the stored inputs and
seeds added, and adds what it finds. After a run that found no failure the folder is merged (libFuzzer -merge=1) to the
inputs that still add coverage, so it does not grow without end. Without --keep each run starts from the stored inputs
and seeds alone, in WORK/corpus. A failing input is replayed by every later run, from tests/fuzz/<name>/.

Each target ends with one line `TARGET <name> pass|fail <detail>`; the run ends with `VERDICT pass|fail`.
"""
import argparse
import os
import pathlib
import re
import shutil
import subprocess
import sys
import time

TREE = pathlib.Path(__file__).resolve().parents[2]
FUZZ = TREE / "tools" / "fuzz"
STORED = TREE / "tests" / "fuzz"
HOSTILE = TREE / "tests" / "hostile"
WINDOWS = os.name == "nt"
EXE = ".exe" if WINDOWS else ""

# cook_fuzz.cpp's kNames, in its order: a seed's first byte is the index of its kind (the file's ending, lower case).
COOK_KINDS = ("arc", "brlan", "brlyt", "tbl", "kcl", "gst", "bti", "baa", "ast", "bcsv", "bmd", "bck", "post")
# Seeds by the ending of a hostile file: those a kind of cook_fuzz reads.
SEED_KINDS = {"arc": "arc", "brlan": "brlan", "tbl": "tbl", "kcl": "kcl", "gst": "gst", "bti": "bti", "baa": "baa", "hlsl": "post"}
# Coverage counters for the Rust code, as cargo-fuzz asks for them (stable Rust); overflow checks on, so an overflow is a crash.
SANCOV = ["-Cpasses=sancov-module", "-Cllvm-args=-sanitizer-coverage-level=4", "-Cllvm-args=-sanitizer-coverage-inline-8bit-counters",
          "-Cllvm-args=-sanitizer-coverage-pc-table", "-Cllvm-args=-sanitizer-coverage-trace-compares", "-Coverflow-checks=on",
          "-Cdebug-assertions=on"]
# One cook may use the budget's 2 GiB (luma_validate::budget::MOD_FILE); past that and a little more is a fault.
RSS_LIMIT_MB = 3072
INPUT_SECONDS = 60


def say(text):
    print(text, flush=True)


def targets(only):
    names = sorted(p.stem for p in FUZZ.glob("*_fuzz.cpp"))
    if only:
        wanted = [n.strip() for n in only.split(",") if n.strip()]
        unknown = [n for n in wanted if n not in names]
        if unknown:
            raise SystemExit("no such fuzz target: %s (there are %s)" % (", ".join(unknown), ", ".join(names)))
        names = [n for n in names if n in wanted]
    return names


def find_llvm(given):
    """The folder of clang++: --llvm, else $NEBULA_LLVM/bin, else LLVM's Windows install, else PATH's."""
    for folder in (given, os.environ.get("NEBULA_LLVM") and pathlib.Path(os.environ["NEBULA_LLVM"]) / "bin",
                   pathlib.Path("C:/Program Files/LLVM/bin") if WINDOWS else None):
        if folder and (pathlib.Path(folder) / ("clang++" + EXE)).is_file():
            return pathlib.Path(folder)
    found = shutil.which("clang++")
    if found:
        return pathlib.Path(found).parent
    raise SystemExit("no clang++: give --llvm or set NEBULA_LLVM")


def run(cmd, log, cwd=TREE, env=None, timeout=None):
    """cmd's output appended to log; its exit code (124 on a timeout)."""
    with open(log, "ab") as f:
        f.write(("$ %s\n" % " ".join(str(c) for c in cmd)).encode())
        f.flush()
        try:
            return subprocess.run([str(c) for c in cmd], cwd=cwd, env=env, stdout=f, stderr=subprocess.STDOUT, timeout=timeout).returncode
        except subprocess.TimeoutExpired:
            f.write(b"timed out\n")
            return 124


def written_build(name):
    """The build line a C++ target gives in its head (its first `// clang++ ...` line among the first five), as arguments
    after clang++ (its own -o dropped)."""
    lines = (FUZZ / ("%s.cpp" % name)).read_text(encoding="utf-8").splitlines()
    line = next((l for l in lines[:5] if l.startswith("// clang++ ")), "")
    if not line:
        raise SystemExit("tools/fuzz/%s.cpp: no build line (// clang++ ...) in its first five lines" % name)
    words = line[len("// clang++ "):].split()
    if "-o" in words:
        at = words.index("-o")
        del words[at:at + 2]
    return words


def host_triple():
    """rustc's host, given as --target so that RUSTFLAGS reach the crates and not the build scripts (as cargo-fuzz does):
    a build script built with coverage counters would not link."""
    text = subprocess.run(["rustc", "-vV"], capture_output=True, text=True, check=True).stdout
    found = re.search(r"^host: (\S+)", text, re.M)
    if not found:
        raise RuntimeError("rustc -vV names no host")
    return found.group(1)


def rust_library(work, log, package="nebula-import"):
    """`package` (the importer) as a static library with coverage counters: (library, the system libraries it needs)."""
    target = work / "cargo"
    triple = host_triple()
    # The C library as the C++ targets have it (on Windows the DLL one, which AddressSanitizer's runtime needs).
    # --cfg nebula_fuzz: the mod file budget a fuzz build has (luma_validate::budget::MOD_FILE), within -rss_limit_mb and -timeout.
    env = dict(os.environ, CARGO_TARGET_DIR=str(target), RUSTFLAGS=" ".join(SANCOV + ["--cfg", "nebula_fuzz"]))
    out = work / "cargo.log"
    code = run(["cargo", "rustc", "--release", "--locked", "--offline", "--target", triple, "-p", package, "--lib", "--crate-type",
                "staticlib", "--", "--print", "native-static-libs"], out, env=env)
    text = out.read_text(encoding="utf-8", errors="replace")
    with open(log, "a", encoding="utf-8") as f:
        f.write(text)
    if code != 0:
        raise RuntimeError("%s did not build as a static library (%s)" % (package, out))
    stem = package.replace("-", "_")
    library = target / triple / "release" / (stem + ".lib" if WINDOWS else "lib%s.a" % stem)
    found = re.findall(r"native-static-libs: (.*)", text)
    if not library.is_file() or not found:
        raise RuntimeError("no static library, or cargo named no system libraries (%s)" % out)
    # MSVC names libraries as files (ws2_32.lib) and linker options (/defaultlib:libcmt); clang++'s driver takes them as
    # -l flags and -Wl, options. The GNU linkers' -l flags pass as they are.
    system = []
    for word in found[-1].split():
        if WINDOWS and word.lower().endswith(".lib"):
            system.append("-l" + word[:-4])
        elif WINDOWS and word.startswith("/"):
            system.append("-Wl," + word)
        else:
            system.append(word)
    return library, system


def find_cmake():
    """$NEBULA_CMAKE, else CMake's Windows install, else PATH's (on Windows an MSYS2 cmake there is passed over: it builds for MSYS2)."""
    for given in (os.environ.get("NEBULA_CMAKE"), "C:/Program Files/CMake/bin/cmake.exe" if WINDOWS else None):
        if given and pathlib.Path(given).is_file():
            return given
    found = shutil.which("cmake")
    if found and not (WINDOWS and "msys" in found.lower()):
        return found
    raise SystemExit("no cmake: set NEBULA_CMAKE")


def archive_libraries(llvm, work, log):
    """zlib, liblzma and libarchive for mod_import_fuzz, as the game builds them (cmake/archive_deps.cmake through
    tools/fuzz/archive), with coverage counters and AddressSanitizer: the clang++ arguments that compile and link against them.
    On Windows clang-cl builds them, for the static C library a fuzz target links there (tools/fuzz/archive/toolchain.cmake)."""
    build_dir = work / "archive"
    shutil.rmtree(build_dir, ignore_errors=True)
    compiler = llvm / ("clang-cl.exe" if WINDOWS else "clang")
    flags = "-fsanitize=address -fsanitize=fuzzer-no-link" + (" /Zi /O1" if WINDOWS else " -g -O1")
    # LLVM's folder, and on Windows that of AddressSanitizer's DLL, for a check that runs the program it built.
    folders = [str(llvm)] + [str(d) for d in (llvm.parent / "lib" / "clang").glob("*/lib/windows")]
    env = dict(os.environ, CFLAGS=flags, PATH=os.pathsep.join(folders + [os.environ.get("PATH", "")]))
    cmd = [find_cmake(), "-S", FUZZ / "archive", "-B", build_dir, "-DCMAKE_BUILD_TYPE=Release", "-DCMAKE_C_COMPILER=%s" % compiler,
           "-DCMAKE_TOOLCHAIN_FILE=%s" % (FUZZ / "archive" / "toolchain.cmake")]
    if shutil.which("ninja"):
        cmd += ["-G", "Ninja"]
    if run(cmd, log, env=env) != 0:
        raise RuntimeError("the archive libraries did not build (see %s)" % log)
    prefix = build_dir / "archive-deps"
    names = ("archive.lib", "lzma.lib", "libzs.lib") if WINDOWS else ("libarchive.a", "liblzma.a", "libz.a")
    libraries = [prefix / "lib" / n for n in names]
    missing = [str(l) for l in libraries if not l.is_file()]
    if missing:
        raise RuntimeError("the archive build left no %s (see %s)" % (", ".join(missing), log))
    system = ["-ladvapi32", "-lbcrypt"] if WINDOWS else []
    return ["-I", TREE / "runtime" / "include", "-I", prefix / "include", "-DLIBARCHIVE_STATIC"], libraries + system


def build(name, llvm, work, log):
    """The target's program in work/bin."""
    exe = work / "bin" / (name + EXE)
    exe.parent.mkdir(parents=True, exist_ok=True)
    clang = llvm / ("clang++" + EXE)
    # On Windows, libFuzzer's runtime is built without the C++ library's AddressSanitizer annotations, and the linker
    # refuses objects that differ (/failifmismatch annotate_string): the targets are built without them too.
    annotations = ["-D_DISABLE_STRING_ANNOTATION", "-D_DISABLE_VECTOR_ANNOTATION"] if WINDOWS else []
    if name in ("cook_fuzz", "library_fuzz"):
        library, system = rust_library(work, log, "nebula-import" if name == "cook_fuzz" else "luma-validate")
        # The Rust library and the C code cargo builds in it (zstd) use the C library's DLL (/MD, rustc's default): the
        # program is linked against it too, with AddressSanitizer's runtime for it (the driver's default is the static one).
        runtime = ["-fms-runtime-lib=dll"] if WINDOWS else []
        cmd = ([clang, "-std=c++20", "-g", "-O1", "-fsanitize=fuzzer,address"] + runtime + annotations
               + [FUZZ / ("%s.cpp" % name), library] + system + ["-o", exe])
    elif name == "mod_import_fuzz":
        include, libraries = archive_libraries(llvm, work, log)
        cmd = ([clang, "-std=c++20", "-g", "-O1", "-fsanitize=fuzzer,address"] + annotations + include
               + [FUZZ / "mod_import_fuzz.cpp"] + libraries + ["-o", exe])
    else:
        cmd = [clang] + annotations + written_build(name) + ["-o", exe]
    if run(cmd, log) != 0 or not exe.is_file():
        raise RuntimeError("%s did not build (see %s)" % (name, log))
    if WINDOWS:
        # AddressSanitizer's runtime on Windows is a library of LLVM's, found beside the program.
        for dll in (llvm.parent / "lib" / "clang").glob("*/lib/windows/clang_rt.asan_dynamic-x86_64.dll"):
            shutil.copy2(dll, exe.parent / dll.name)
    return exe


def seeds(name, folder):
    """The target's corpus to start from: its stored inputs, for cook_fuzz the hostile files with their kind's byte first, and
    for library_fuzz the validator's test libraries."""
    folder.mkdir(parents=True, exist_ok=True)
    count = 0
    for f in sorted((STORED / name).glob("*")) if (STORED / name).is_dir() else []:
        if f.is_file() and not f.name.startswith("."):
            shutil.copy2(f, folder / f.name)
            count += 1
    if name == "cook_fuzz":
        for f in sorted(HOSTILE.glob("*/*")):
            kind = SEED_KINDS.get(f.suffix.lower().lstrip("."))
            if kind is None or f.stat().st_size > (1 << 20):
                continue
            (folder / ("hostile-%s-%s" % (f.parent.name, f.name))).write_bytes(bytes([COOK_KINDS.index(kind)]) + f.read_bytes())
            count += 1
    if name == "library_fuzz":
        for f in sorted((TREE / "crates" / "luma-validate" / "tests" / "data").glob("*/*")):
            if f.suffix.lower() in (".dll", ".exe", ".so", ".dylib"):
                shutil.copy2(f, folder / ("data-%s-%s" % (f.parent.name, f.name)))
                count += 1
    if name == "mod_import_fuzz":
        for f in sorted(HOSTILE.glob("*/*")):
            if f.suffix.lower() in (".zip", ".7z", ".rar") and f.stat().st_size <= (1 << 20):
                shutil.copy2(f, folder / ("hostile-%s-%s" % (f.parent.name, f.name)))
                count += 1
    return count


def merge(exe, corpus, work, log):
    """The kept corpus cut to the inputs that add coverage (libFuzzer -merge=1): the number kept, or None when the merge
    failed (the folder is then left as the run grew it)."""
    merged = corpus.with_name(corpus.name + ".merging")
    shutil.rmtree(merged, ignore_errors=True)
    merged.mkdir(parents=True)
    code = run([exe, "-merge=1", "-timeout=%d" % INPUT_SECONDS, "-rss_limit_mb=%d" % RSS_LIMIT_MB, merged, corpus], log, cwd=work,
               timeout=30 * INPUT_SECONDS)
    kept = [f for f in merged.iterdir() if f.is_file()]
    if code != 0 or not kept:
        shutil.rmtree(merged, ignore_errors=True)
        return None
    old = corpus.with_name(corpus.name + ".old")
    shutil.rmtree(old, ignore_errors=True)
    corpus.rename(old)
    merged.rename(corpus)
    shutil.rmtree(old, ignore_errors=True)
    return len(kept)


def fuzz(name, exe, work, seconds, log, keep=None):
    """Runs the target for `seconds`: (passed, detail). Its failing inputs go into tests/fuzz/<name>/; with `keep`, the corpus it
    grows stays in keep/<name> for the next run."""
    if keep is not None:
        corpus = keep / name
        corpus.mkdir(parents=True, exist_ok=True)
        before = sum(1 for f in corpus.iterdir() if f.is_file())
    else:
        corpus = work / "corpus" / name
        shutil.rmtree(corpus, ignore_errors=True)
    started_with = seeds(name, corpus)
    found = work / "found" / name
    shutil.rmtree(found, ignore_errors=True)
    found.mkdir(parents=True)
    cmd = [exe, corpus, "-max_total_time=%d" % seconds, "-timeout=%d" % INPUT_SECONDS, "-rss_limit_mb=%d" % RSS_LIMIT_MB,
           "-artifact_prefix=%s%s" % (found, os.sep), "-print_final_stats=1"]
    began = time.time()
    code = run(cmd, log, cwd=work, timeout=seconds + 10 * INPUT_SECONDS)
    took = time.time() - began
    failing = sorted(found.glob("*"))
    for f in failing:
        (STORED / name).mkdir(parents=True, exist_ok=True)
        shutil.copy2(f, STORED / name / f.name)
    text = pathlib.Path(log).read_text(encoding="utf-8", errors="replace")
    runs = re.findall(r"stat::number_of_executed_units:\s*(\d+)", text)
    detail = "%s inputs in %.0f s from %d seeds" % (runs[-1] if runs else "?", took, started_with)
    if keep is not None:
        grown = sum(1 for f in corpus.iterdir() if f.is_file())
        kept = merge(exe, corpus, work, log) if not failing and code == 0 else None
        detail += "; kept corpus %d before, %d after the run%s" % (before, grown, "" if kept is None else ", %d merged" % kept)
    if failing:
        return False, "%s; failing inputs kept in tests/fuzz/%s: %s" % (detail, name, ", ".join(f.name for f in failing))
    if code != 0:
        return False, "%s; it ended with %d and kept no input (see %s)" % (detail, code, log)
    return True, detail


# Targets this system does not build, with why: they run on Linux (Icarus), where they were proved.
# cook_fuzz on Windows: the importer's C code (zstd) is built for the C library's DLL, and AddressSanitizer's runtime
# thunk for it then defines malloc, calloc and free twice at the link (the static C library leaves zstd's DLL imports
# unresolved instead).
NOT_HERE = {"cook_fuzz": "not built on Windows (the C library's DLL and AddressSanitizer's thunk both define malloc); "
                         "it runs on Linux"} if WINDOWS else {}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    sub = parser.add_subparsers(dest="command", required=True)
    r = sub.add_parser("run")
    r.add_argument("--work", required=True, type=pathlib.Path)
    r.add_argument("--seconds", type=int, default=300, help="each target's time")
    r.add_argument("--llvm", type=pathlib.Path)
    r.add_argument("--only", default="")
    r.add_argument("--keep", type=pathlib.Path, help="where each target's grown corpus is kept between runs")
    args = parser.parse_args(argv)
    args.work.mkdir(parents=True, exist_ok=True)
    llvm = find_llvm(args.llvm)
    passed = True
    for name in targets(args.only):
        if name in NOT_HERE:
            say("TARGET %s skip %s" % (name, NOT_HERE[name]))
            continue
        log = args.work / ("%s.log" % name)
        log.write_bytes(b"")
        try:
            exe = build(name, llvm, args.work, log)
            ok, detail = fuzz(name, exe, args.work, args.seconds, log, args.keep)
        except RuntimeError as e:
            ok, detail = False, str(e)
        passed &= ok
        say("TARGET %s %s %s" % (name, "pass" if ok else "fail", detail))
    say("VERDICT %s" % ("pass" if passed else "fail"))
    return 0 if passed else 1


if __name__ == "__main__":
    sys.exit(main())
