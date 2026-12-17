"""Compares the key of every kept mod build (tools/lumacore/mod_prepare.py) with what the compiler itself reads.

    python -X utf8 -I mod_truth.py --tree CHECKOUT --lumalink LUMALINK_CHECKOUT --work PRIVATE_FOLDER [--clang CLANG]

For every source file of every mod, clang lists the files it reads (-MM). A file of the copy that the compiler reads and the key does not
hold is one whose change would leave a stale mod in the run. Exit 1 when there is one, or when the compiler could not read a source.
LUMALINK_CHECKOUT holds target/release/lumalink, tests/game and lumakit. No mod is built and no game runs."""
import argparse
import concurrent.futures
import os
import pathlib
import re
import subprocess
import sys

CODE = (".c", ".cc", ".cpp", ".cxx")


def reads(make_rule):
    """The files of a -MM rule. A space in a name is written as a backslash and a space."""
    body = make_rule.replace("\\\r\n", " ").replace("\\\n", " ").split(": ", 1)[1]
    return [x.replace("\\ ", " ") for x in re.split(r"(?<!\\)\s+", body) if x]


def main():
    p = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    p.add_argument("--tree", required=True, type=pathlib.Path)
    p.add_argument("--lumalink", required=True, type=pathlib.Path)
    p.add_argument("--work", required=True, type=pathlib.Path)
    p.add_argument("--clang", default="C:/Program Files/LLVM/bin/clang.exe" if os.name == "nt" else "clang")
    args = p.parse_args()
    sys.path.insert(0, str(args.tree.resolve() / "tools" / "lumacore"))
    import mod_prepare
    import mod_tests
    names, sdk = args.work / "names", args.tree.resolve() / "native" / "include"
    names.mkdir(parents=True, exist_ok=True)
    (names / "luma_types.json").write_text("{}")
    exe = args.lumalink / "target" / "release" / ("lumalink.exe" if os.name == "nt" else "lumalink")
    ready = mod_prepare.Prepared(args.work, mod_tests.copies(args.lumalink), exe, sdk, names, lambda mod: ["windows-x64"], check_all=True)
    ready.bring()
    tree = ready.tree.resolve()

    def truth(mod):
        found, refused = set(), []
        for source in sorted((tree / mod / "source").rglob("*")):
            if source.suffix.lower() not in CODE:
                continue
            cmd = [args.clang, "-MM", "-MG", "-w", "-I", str(sdk), "-I", str(tree / mod / "source"), str(source)]
            r = subprocess.run(cmd + (["-std=c++20"] if source.suffix != ".c" else []), capture_output=True, text=True, errors="replace")
            if r.returncode:
                refused.append(r.stderr.strip()[:200])
                continue
            for name in reads(r.stdout):
                path = pathlib.Path(os.path.abspath(name))
                if path.is_file() and path.is_relative_to(tree):
                    found.add(path.relative_to(tree).as_posix())
        return mod, found, refused

    count, files, missed, refused = 0, set(), [], []
    with concurrent.futures.ThreadPoolExecutor(8) as pool:
        for mod, found, bad in pool.map(truth, ready.sources.mods):
            held = {name.lower() for name in ready.inputs_of(mod)}
            count += len(found)
            files |= found
            missed += [(mod, name) for name in sorted(found) if name.lower() not in held]
            refused += [(mod, why) for why in bad]
    print("%d mods, %d reads by the compiler, %d files, %d missed by a key, %d sources the compiler refused" % (
        len(ready.sources.mods), count, len(files), len(missed), len(refused)))
    for row in (missed + refused)[:20]:
        print("  %s: %s" % row)
    return 1 if missed or refused or not count else 0


if __name__ == "__main__":
    sys.exit(main())
