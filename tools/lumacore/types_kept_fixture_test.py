"""types_kept_fixture_test.py --commands COMPILE_COMMANDS [--out DIR] [--libclang PATH]

gen_types.py keeps what the headers' parse gave (luma_types_read.kept) for the next run. Here, on a copy of the types fixture:
after each change below, a run beside a kept reading writes the same bytes as a run in an empty folder, and the headers are
read again exactly when something they stand on changed. Exit 0 only when every case holds.
"""
import json
import os
import pathlib
import shutil
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
OUTPUTS = ("luma_types_table.cpp", "luma_types.json", "luma_types.left", "luma_functions.json", "luma_numbers.json", "luma_texts.left")


def option(flag, default=None):
    return sys.argv[sys.argv.index(flag) + 1] if flag in sys.argv else default


def main():
    commands = pathlib.Path(option("--commands") or sys.exit(__doc__)).resolve()
    out = pathlib.Path(option("--out", str(HERE.parents[1] / "build" / "types-kept"))).resolve()
    if out.exists():
        shutil.rmtree(out)
    tree, defined, kept = out / "tree", out / "defined", out / "warm" / "luma_types_read.kept"
    shutil.copytree(HERE / "tests" / "types_fixture", tree)
    # The generator takes a tree of its own repository: a copy of it, in a folder that stands for one.
    tool = out / "tools" / "lumacore" / "gen_types.py"
    tool.parent.mkdir(parents=True)
    for name in ("gen_types.py", "instrument.py"):
        shutil.copyfile(HERE / name, tool.parent / name)
    (out / "tools" / "gate").mkdir()
    shutil.copyfile(HERE.parent / "gate" / "selftest_guard.py", out / "tools" / "gate" / "selftest_guard.py")
    defined.mkdir()
    mine = out / "compile_commands.json"
    shutil.copyfile(commands, mine)
    header = sorted(tree.rglob("*.h*"))[0]
    text, failed = header.read_bytes(), []

    def run(folder):
        command = [sys.executable, "-X", "utf8", "-B", str(tool), "--commands", str(mine), "--out", str(folder),
                   "--tree", str(tree), "--defined", str(defined), "--depfile", str(folder / "d")]
        if option("--libclang"):
            command += ["--libclang", option("--libclang")]
        done = subprocess.run(command, capture_output=True, text=True, encoding="utf-8", errors="replace")
        # "vtables" is said by a run that read the headers, and by no other.
        return done.returncode, '"vtables"' in done.stdout, done.stderr

    def case(what, reads, fails=False):
        code, read, said = run(out / "warm")
        shutil.rmtree(out / "cold", ignore_errors=True)
        cold = run(out / "cold")[0]
        # The folders' own names are in the depfile alone; compared without them.
        pairs = [(out / "warm" / n, out / "cold" / n) for n in OUTPUTS]
        differ = [] if fails else [a.name for a, b in pairs if a.exists() != b.exists() or a.exists() and a.read_bytes() != b.read_bytes()]
        depfiles = [f.read_text(encoding="utf-8") if f.exists() else "none: " + str(f) for f in (out / "warm/d", out / "cold/d")]
        if not fails and set(depfiles[0].replace("/warm/", "/cold/").split()) != set(depfiles[1].split()):  # in order of name
            differ.append("the depfile")
        right = (code != 0) == (cold != 0) == fails and not differ and (fails or read == reads)
        print("%s  %s%s" % ("ok   " if right else "WRONG", what, "" if right else ": exit %d and %d, read %s, differ %s\n%s" % (
            code, cold, read, differ, said[-800:])), flush=True)
        if not right:
            failed.append(what)

    case("the first run", True)
    case("nothing changed", False)
    (defined / "a.cpp.types").write_text(json.dumps({"records": [], "enums": [], "aliases": [], "globals": [], "left": [
        ["global", "fxKept", "a.cpp", 3, "internal linkage: no name a mod can bind"]], "named": []}), encoding="utf-8")
    case("a unit's list changed", False)
    stat = header.stat()
    header.write_bytes(text + b"\nstruct FxKeptProbe { int kept; };\n")
    case("a header changed", True)
    header.write_bytes(text + b"\nstruct FxKeptProbe { int kepT; };\n")
    os.utime(header, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    case("the same length, and an older time", True)
    header.write_bytes(text + b"\nstruct FxKeptProbe { int };\n")
    case("a header that does not parse", True, fails=True)
    header.write_bytes(text)
    os.utime(header, ns=(stat.st_atime_ns, stat.st_mtime_ns))
    case("the header put back", True)
    (header.parent / "FxKeptNew.hpp").write_text("#pragma once\nstruct FxKeptNew { float added; };\n", encoding="utf-8")
    case("a header added", True)
    (header.parent / "FxKeptNew.hpp").unlink()
    case("and taken away", True)
    data = bytearray(kept.read_bytes())
    data[len(data) // 2] ^= 1
    kept.write_bytes(data)
    case("a damaged reading", True)
    kept.write_bytes(kept.read_bytes()[:100])
    case("a cut reading", True)
    rows = json.loads(mine.read_text(encoding="utf-8"))
    for row in rows:
        if "command" in row:
            row["command"] += " -DFX_KEPT=1"
        else:
            row["arguments"].append("-DFX_KEPT=1")
    mine.write_text(json.dumps(rows), encoding="utf-8")
    case("another define in the command", True)
    case("and again", False)
    # Files that were not there when the headers were read: no text that was read changes when they come.
    first, second = out / "first", out / "second"
    for folder in (first, second, header.parent / "asked"):
        folder.mkdir()
    for row in rows:
        if "command" in row:
            row["command"] += " -I%s -I%s" % (first.as_posix(), second.as_posix())
        else:
            row["arguments"] += ["-I" + first.as_posix(), "-I" + second.as_posix()]
    mine.write_text(json.dumps(rows), encoding="utf-8")
    (second / "fx_size.inc").write_text("#define FX_SIZE 2\n", encoding="utf-8")
    (out / "outside.inc").write_text("#define FX_OUTSIDE 1\n", encoding="utf-8")
    header.write_bytes(text + b"""
#include <fx_size.inc>
#include "asked/there.inc"
#if __has_include("fx_asked.inc")
struct FxKeptHas { char asked[3]; };
#endif
struct FxKeptSize { char sized[FX_SIZE]; };
""")
    (header.parent / "asked" / "there.inc").write_text('#include "../fx_far.inc"\n', encoding="utf-8")
    (header.parent / "fx_far.inc").write_text("\n", encoding="utf-8")
    case("a header that reads files of other endings", True)
    case("and once more", False)
    (first / "fx_size.inc").write_text("#define FX_SIZE 5\n", encoding="utf-8")
    case("a new file in an earlier folder", True)
    (header.parent / "fx_asked.inc").write_text("\n", encoding="utf-8")
    case("the answer of a __has_include", True)
    (header.parent / "fx_size.inc").write_text("#define FX_SIZE 7\n", encoding="utf-8")
    case("a new file beside the header", True)
    (first / "fx_size.inc").unlink()
    case("the one in the earlier folder gone again", True)
    case("and nothing more", False)
    tool.write_bytes(tool.read_bytes() + b"# another generator\n")
    case("an edited generator", True)
    if failed:
        sys.exit("types_kept_fixture_test.py: FAILED: " + ", ".join(failed))
    print("types_kept_fixture_test.py: pass")


if __name__ == "__main__":
    main()
