"""check_sdk_headers.py: the game's headers build from their own folder, and the mod SDK a package carries builds alone.

    python -X utf8 -I tools/check_sdk_headers.py [TREE] [--cc <clang>]
    python -X utf8 -I tools/check_sdk_headers.py --self-test [--cc <clang>]

Three rules, each a line of output:

1. The shipped SDK is closed. A package carries native/include/luma* as luma/sdk (installer/build-native-setup.ps1,
   installer/package-linux.sh). Every header of the game's folder that one of those includes, by "name" or <name>, must be
   one of them too, or a mod built against the package finds no such file.
2. No header of native/include reaches out of its folder by a relative path ("../..."), save the one shared source
   listed in SHARED below. A folder copied whole (lumalink build --sdk, the self-description's include list) would
   otherwise read a runtime file a mod's tree never has. The screen effects' record lived in runtime/include and
   nebula_frame_list.h read it through ../../runtime: it is native/include/nebula_screen_lens_record.h now.
3. They compile. Each shipped SDK header, copied alone into an empty folder, as C++20, and as C11 too where it is made
   for both languages (it names __cplusplus, as every C header of the SDK does around its extern "C"; luma_hook.h and
   luma_types.h, which the module's rows are written with, are C++ alone); and the game's API
   (nebula_game_api.h, with NEBULA_GAME_API_VERSION and the NEBULA_OPTION_* values used) from the tree with only
   native/include on the include path, as C11 and as C++20. Every warning is an error (-Wall -Wextra -Werror).

--self-test plants each fault in a made-up folder and expects it refused, then expects a clean folder to pass.
Exit 0 when every rule holds, 1 when one does not, 2 when the check cannot run (no compiler).
"""
import argparse
import functools
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

# The only relative path out of native/include, and why it stays: nebula_limits.hlsli is the one source of the limits for
# C, the shaders, the cooker (crates/nebula-import/src/cook/limits.rs reads its bytes at build time) and the headers a
# mod's programs are built with on the player's machine (cook/programs.rs HEADERS, by that name). nebula_limits.h is not
# in the shipped SDK (rule 1 holds that), and a folder copied whole for a tree build sits beside runtime/.
SHARED = {"nebula_limits.h": {"../../runtime/src/render/materials/nebula_limits.hlsli"}}

INCLUDE = re.compile(r'^[ \t]*#[ \t]*include[ \t]*([<"])([^>"]+)[>"]', re.M)

API_USE_C = """#include "nebula_game_api.h"
_Static_assert(NEBULA_GAME_API_VERSION > 0, "the game's API names its version");
int nebula_sdk_header_use(void);
int nebula_sdk_header_use(void) { return (int)NEBULA_OPTION_DISTANCE_MODELS + (int)NEBULA_OPTION_LOOK; }
"""
API_USE_CXX = """#include "nebula_game_api.h"
static_assert(NEBULA_GAME_API_VERSION > 0, "the game's API names its version");
int nebula_sdk_header_use();
int nebula_sdk_header_use() { return static_cast<int>(NEBULA_OPTION_DISTANCE_MODELS) + static_cast<int>(NEBULA_OPTION_LOOK); }
"""


def shipped(folder: pathlib.Path):
    """The headers a package carries as its SDK: native/include/luma* (the installers copy luma*.h and luma*.ld)."""
    return sorted(p for p in folder.iterdir() if p.is_file() and p.name.startswith("luma"))


def includes(path: pathlib.Path):
    """(bracket, name) of each #include of a file, its text read as LF whatever the checkout wrote."""
    text = path.read_bytes().decode("utf-8", "replace").replace("\r", "")
    return [(m.group(1), m.group(2).strip()) for m in INCLUDE.finditer(text)]


def closed(folder: pathlib.Path):
    """Rule 1: the failures, one line each."""
    ours = {p.name for p in folder.iterdir() if p.is_file()}
    sdk = {p.name for p in shipped(folder)}
    failures = []
    for header in shipped(folder):
        for bracket, name in includes(header):
            if bracket == '"' and "/" in name.replace("\\", "/"):
                failures.append("%s includes %s: a path, which the SDK folder does not have" % (header.name, name))
            elif name in ours and name not in sdk:
                failures.append("%s includes %s, which the package's SDK does not carry (only luma*)" % (header.name, name))
            elif bracket == '"' and name not in ours:
                failures.append("%s includes \"%s\", which is not in the folder" % (header.name, name))
    return failures


def contained(folder: pathlib.Path):
    """Rule 2: the failures, one line each."""
    failures = []
    for header in sorted(p for p in folder.iterdir() if p.is_file() and p.suffix in (".h", ".hpp", ".inc")):
        for bracket, name in includes(header):
            if bracket != '"':
                continue
            path = name.replace("\\", "/")
            if path.startswith("../") or "/../" in path:
                if path in SHARED.get(header.name, set()):
                    continue
                failures.append("%s includes %s: out of native/include" % (header.name, name))
    return failures


@functools.lru_cache(maxsize=None)
def system_headers():
    """On a Mac, the C library's headers are in Xcode's SDK, and a clang that is not Apple's own does not look there (the builds
    name it too: platform/apple/toolchain.cmake). Elsewhere the compiler finds them itself."""
    if sys.platform != "darwin":
        return ()
    return ("-isysroot", subprocess.run(["xcrun", "--sdk", "macosx", "--show-sdk-path"], capture_output=True, text=True, check=True).stdout.strip())


def compile_one(cc: str, source: pathlib.Path, include: pathlib.Path, cxx: bool):
    """Compiles one file for syntax with every warning an error; the compiler's output where it failed, else None."""
    language = ["-x", "c++", "-std=c++20"] if cxx else ["-x", "c", "-std=c11"]
    command = [cc, *system_headers(), *language, "-fsyntax-only", "-Wall", "-Wextra", "-Werror", "-I", str(include), str(source)]
    run = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")
    if run.returncode == 0:
        return None
    return (run.stdout + run.stderr).strip().splitlines()[:6]


def compiles(cc: str, folder: pathlib.Path):
    """Rule 3: the failures, one line each, and how many compiles ran."""
    failures = []
    runs = 0
    with tempfile.TemporaryDirectory(prefix="nebula_sdk_") as work:
        work = pathlib.Path(work)
        sdk = work / "sdk"
        sdk.mkdir()
        for header in shipped(folder):
            shutil.copy2(header, sdk / header.name)
        for header in shipped(folder):
            if header.suffix != ".h":
                continue
            both = "__cplusplus" in header.read_bytes().decode("utf-8", "replace")
            for cxx in ((False, True) if both else (True,)):
                source = work / ("use_%s.%s" % (header.stem, "cpp" if cxx else "c"))
                source.write_text('#include "%s"\n' % header.name, encoding="utf-8")
                runs += 1
                out = compile_one(cc, source, sdk, cxx)
                if out:
                    failures.append("the SDK's %s alone does not compile as %s: %s" % (header.name, "C++20" if cxx else "C11",
                                                                                     " | ".join(out)))
        if (folder / "nebula_game_api.h").is_file():
            for cxx, text in ((False, API_USE_C), (True, API_USE_CXX)):
                source = work / ("use_api.%s" % ("cpp" if cxx else "c"))
                source.write_text(text, encoding="utf-8")
                runs += 1
                out = compile_one(cc, source, folder, cxx)
                if out:
                    failures.append("nebula_game_api.h does not compile as %s with native/include alone: %s"
                                    % ("C++20" if cxx else "C11", " | ".join(out)))
    return failures, runs


def check(folder: pathlib.Path, cc: str, quiet=False):
    """Every rule over a folder; the failures."""
    failures = []
    one = closed(folder)
    two = contained(folder)
    three, runs = compiles(cc, folder)
    if not quiet:
        print("shipped SDK closed: %d headers (luma*), %s" % (len(shipped(folder)), "holds" if not one else "%d failures" % len(one)))
        print("no path out of the folder: %s" % ("holds" if not two else "%d failures" % len(two)))
        print("compiles alone (C11, C++20, -Werror): %d compiles, %s" % (runs, "hold" if not three else "%d failures" % len(three)))
    return one + two + three


def self_test(cc: str):
    """Plants each fault in a made-up folder; each must be refused, and the clean folder must pass."""
    clean = {
        "luma.h": '#ifndef LUMA_H\n#define LUMA_H\n#include <stdint.h>\n#include "luma_extra.h"\n#ifdef __cplusplus\nextern "C" {\n#endif\n'
                  'typedef uint32_t luma_u32;\n#ifdef __cplusplus\n}\n#endif\n#endif\n',
        "luma_extra.h": "#ifndef LUMA_EXTRA_H\n#define LUMA_EXTRA_H\nenum { LUMA_EXTRA = 1 };\n#endif\n",
        "luma_cxx.h": "#pragma once\nnamespace luma { inline int cxx_only() { return 1; } }\n",
        "nebula_record.h": "#ifndef NEBULA_RECORD_H\n#define NEBULA_RECORD_H\ntypedef struct NebulaRecord { int a; } NebulaRecord;\n#endif\n",
        "nebula_game_api.h": '#ifndef NEBULA_GAME_API_H\n#define NEBULA_GAME_API_H\n#include "luma.h"\n#include "nebula_record.h"\n'
                             "#define NEBULA_GAME_API_VERSION 7\nenum { NEBULA_OPTION_LOOK = 3, NEBULA_OPTION_DISTANCE_MODELS = 9 };\n#endif\n",
    }
    plants = [
        ("an SDK header that includes a header the package does not carry",
         "luma_extra.h", lambda t: t.replace("enum {", '#include "nebula_record.h"\nenum {')),
        ("an SDK header that includes one by a path",
         "luma.h", lambda t: t.replace('"luma_extra.h"', '"../luma_extra.h"')),
        ("a game header that reaches into runtime/",
         "nebula_record.h", lambda t: t.replace("typedef", '#include "../../runtime/include/galaxy/record.h"\ntypedef')),
        ("an SDK header that does not compile alone",
         "luma_extra.h", lambda t: t.replace("enum { LUMA_EXTRA = 1 };", "enum { LUMA_EXTRA = 1 } ;\nstatic int luma_unused(int x) { return x }\n")),
        ("an SDK header with a warning (an unused static function)",
         "luma_extra.h", lambda t: t.replace("enum {", "static int luma_unused(void) { return 0; }\nenum {")),
        ("an SDK header made for both languages that is C++ alone",
         "luma.h", lambda t: t.replace("typedef uint32_t luma_u32;", "typedef uint32_t luma_u32;\nnamespace luma { }")),
        ("a C++ SDK header that does not compile",
         "luma_cxx.h", lambda t: t.replace("return 1;", "return undeclared_name;")),
        ("the game's API without its version",
         "nebula_game_api.h", lambda t: t.replace("#define NEBULA_GAME_API_VERSION 7\n", "")),
        ("the game's API valid in C++ only",
         "nebula_game_api.h", lambda t: t.replace("#endif\n", "namespace nebula { int x; }\n#endif\n")),
    ]
    bad = 0

    def made(files):
        root = pathlib.Path(tempfile.mkdtemp(prefix="nebula_sdk_self_"))
        for name, text in files.items():
            (root / name).write_text(text, encoding="utf-8")
        return root

    root = made(clean)
    try:
        failures = check(root, cc, quiet=True)
        print("self-test: the clean folder %s" % ("passes" if not failures else "FAILS: " + "; ".join(failures)))
        bad += bool(failures)
    finally:
        shutil.rmtree(root, ignore_errors=True)
    for what, name, plant in plants:
        files = dict(clean)
        files[name] = plant(files[name])
        if files[name] == clean[name]:
            print("self-test: %s: the plant changed nothing" % what)
            bad += 1
            continue
        root = made(files)
        try:
            failures = check(root, cc, quiet=True)
        finally:
            shutil.rmtree(root, ignore_errors=True)
        print("self-test: %s: %s" % (what, "refused (%s)" % failures[0][:140] if failures else "NOT REFUSED"))
        bad += not failures
    print("self-test: %s" % ("every plant refused" if not bad else "%d wrong" % bad))
    return 0 if not bad else 1


def main():
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("tree", nargs="?", default=str(pathlib.Path(__file__).resolve().parents[1]))
    parser.add_argument("--cc", default=r"C:\Program Files\LLVM\bin\clang.exe" if sys.platform == "win32" else "clang")
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if shutil.which(args.cc) is None and not pathlib.Path(args.cc).is_file():
        print("no compiler: %s" % args.cc)
        return 2
    if args.self_test:
        return self_test(args.cc)
    folder = pathlib.Path(args.tree) / "native" / "include"
    if not (folder / "luma.h").is_file():
        print("no native/include/luma.h under %s" % args.tree)
        return 2
    failures = check(folder, args.cc)
    for line in failures:
        print("FAIL " + line)
    print("sdk headers: %s" % ("every rule holds" if not failures else "%d failures" % len(failures)))
    return 0 if not failures else 1


if __name__ == "__main__":
    sys.exit(main())
