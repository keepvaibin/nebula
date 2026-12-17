"""harness_mod_prepare_test.py: the kept copy and the kept builds of the mod tests (mod_prepare.py, mod_tests.prepare).

python -X utf8 -I tools/lumacore/tests/harness_mod_prepare_test.py

A made-up tree of mods and a builder that stands in for lumalink: what it writes is the bytes of everything a build may read, so a
kept build that should have been made again differs from a clean one. After every change the copy must equal a clean copy built
from nothing, file for file, and the mods built again must be the ones the change reaches and no others. Exit 0 when all hold.
"""
import argparse
import contextlib
import io
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import mod_prepare  # noqa: E402
import mod_tests  # noqa: E402

FAILED = []


def check(ok, what):
    print(("holds   " if ok else "BROKEN  ") + what)
    if not ok:
        FAILED.append(what)


CLOCK = [time.time_ns() - 10 ** 15]


def write(path, text):
    """The file, written some days ago and later than every one before it: a size and time old enough to be taken."""
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    CLOCK[0] += 10 ** 9
    os.utime(path, ns=(CLOCK[0], CLOCK[0]))


def files(root):
    return {p.relative_to(root).as_posix(): p.read_bytes() for p in root.rglob("*") if p.is_file()}


class World:
    """A checkout with five mods: a and b include one shared source, b through a header; c its own only; d needs a; e needs a mod that is
    nowhere beside it (a build would look in the installed game)."""

    def __init__(self, root):
        self.root = root
        self.mods = root / "tests" / "mods"
        s = self.mods / "s"
        write(self.mods / "src" / "one" / "one.c", '#include "../two/two.h"\nint one;\n')
        write(self.mods / "src" / "two" / "two.h", "#include <luma.h>\n#include <stdint.h>\nint two;\n")
        write(self.mods / "src" / "far" / "far.c", "int far;\n")
        bodies = {"a": '#include "../../../../src/one/one.c"\n', "b": '#  include "../../../../src/two/two.h"\n', "c": "int c;\n",
                  "d": '#include "own.h"\n', "e": "int e;\n"}
        for name, body in bodies.items():
            needs = {"d": [{"id": "a"}], "e": [{"id": "installed-one"}]}.get(name)
            write(s / "mods" / name / "luma.json", json.dumps({"id": name, **({"needs": needs} if needs else {})}))
            write(s / "mods" / name / "source" / "m.c", body)
            write(s / ("t-" + name) / "test.json", json.dumps({"harness": 1, "name": "t-" + name, "mods": ["../mods/" + name]}))
        write(s / "mods" / "d" / "source" / "own.h", "int own;\n")
        write(s / "suite.json", json.dumps({"harness": 1, "tests": ["t-" + n for n in bodies]}))
        write(root / "native" / "include" / "luma.h", "// sdk\n")
        write(root / "bin" / "luma" / "luma_types.json", "{}")
        write(root / "bin" / "luma" / "luma_functions.json", "[]")
        write(root / "lumalink.exe", "lumalink 1")
        write(root / "clang.exe", "clang 1")
        self.built = []
        self.refuse = set()

    def builder(self, lumalink, mod, names, sdk, log_folder, target=mod_tests.HOST_PLATFORM):
        """Everything a build reads, written into its library; luma.json gets the platform, as lumalink's does."""
        self.built.append(mod.name)
        if mod.name in self.refuse:
            (mod / "code").mkdir(exist_ok=True)
            (mod / "code" / "half.tmp").write_text("half", encoding="utf-8")
            return mod, "refused"
        text, todo, seen = [], [mod / "source" / "m.c"], set()
        while todo:
            p = pathlib.Path(os.path.normpath(todo.pop()))
            if p in seen or not p.is_file():
                continue
            seen.add(p)
            body = p.read_text(encoding="utf-8")
            text.append(body)
            todo += [p.parent / m for m in re.findall(r'#\s*include\s+"([^"]+)"', body)]
        for need in mod_tests.needed_ids(mod):
            beside = mod.parent / need / "code" / target / "mod.dll"
            text.append(beside.read_text(encoding="utf-8") if beside.exists() else "no " + need)
        for p in [lumalink, pathlib.Path(os.environ["LUMALINK_CLANG"])] + sorted(p for r in (sdk, names) for p in pathlib.Path(r).rglob("*") if p.is_file()):
            text.append(pathlib.Path(p).read_text(encoding="utf-8"))
        manifest = json.loads((mod / "luma.json").read_text(encoding="utf-8"))
        manifest["code"] = {"platforms": [target]}
        (mod / "luma.json").write_text(json.dumps(manifest), encoding="utf-8")
        library = mod / "code" / target / "mod.dll"
        library.parent.mkdir(parents=True, exist_ok=True)
        library.write_text("\n".join(text), encoding="utf-8")
        return mod, None

    def prepare(self, work, only=(), target=mod_tests.HOST_PLATFORM, check_all=False):
        self.built = []
        args = argparse.Namespace(only=list(only), bin=str(self.root / "bin"), jobs=2, target=target, check_all=check_all)
        (self.root / work).mkdir(exist_ok=True)
        made = []

        class Seen(mod_prepare.Hashes):
            def __init__(self, *a, **kw):
                super().__init__(*a, **kw)
                made.append(self)
        real, mod_prepare.Hashes = mod_prepare.Hashes, Seen
        try:
            with contextlib.redirect_stdout(io.StringIO()):
                tree, failed = mod_tests.prepare(args, self.root / "lumalink.exe", self.root / work, None)
        finally:
            mod_prepare.Hashes = real
        self.read = made[0].read
        return tree, {p.name: why for p, why in failed.items()}, sorted(self.built)


def same_as_clean(world, tree, **kw):
    """Whether the copy equals one made from nothing (the same selection and target)."""
    shutil.rmtree(world.root / "clean", ignore_errors=True)
    clean, _, _ = world.prepare("clean", **kw)
    a, b = files(tree), files(clean)
    return a == b, sorted(k for k in set(a) | set(b) if a.get(k) != b.get(k))


def cases(root):
    world = World(root)
    os.environ["LUMALINK_CLANG"] = str(root / "clang.exe")
    real = {n: getattr(mod_tests, n) for n in ("TREE", "TESTS", "EXAMPLES", "INCLUDED", "build_one")}
    mod_tests.TREE, mod_tests.TESTS, mod_tests.EXAMPLES, mod_tests.INCLUDED = root, world.mods, root / "examples", []
    (root / "examples").mkdir()
    mod_tests.build_one = world.builder
    src, s = world.mods / "src", world.mods / "s"
    try:
        tree, failed, built = world.prepare("work")
        check(built == ["a", "b", "c", "d", "e"] and not failed, "the first run builds every mod: %s %s" % (built, failed))
        tree, _, built = world.prepare("work")
        check(built == ["e"], "nothing changed: only the mod whose need is not beside it is built again: %s" % built)
        world.prepare("work", only=["s/t-c"])
        checkout = sorted(pathlib.Path(p).relative_to(root).as_posix() for p in world.read if pathlib.Path(p).is_relative_to(root) and not pathlib.Path(p).is_relative_to(root / "work"))
        check(checkout == ["tests/mods/s/mods/c/luma.json", "tests/mods/s/mods/c/source/m.c", "tests/mods/s/suite.json", "tests/mods/s/t-c/test.json"],
              "a run of one test reads that test's files of the checkout and no other: %s" % checkout)

        def after(change, want, what, **kw):
            change()
            tree, failed, built = world.prepare("work", **kw)
            same, differ = same_as_clean(world, tree, **kw)
            check(built == sorted(want) and same and not failed, "%s: built %s (expected %s), differs from a clean copy in %s %s" % (what, built, sorted(want), differ, failed))

        after(lambda: write(src / "two" / "two.h", "#include <luma.h>\nint two_changed;\n"), "abde", "a header reached through a shared source")
        after(lambda: write(src / "one" / "one.c", '#include "../two/two.h"\nint one_changed;\n'), "ade", "a shared source, and the mod that needs a mod of it")
        after(lambda: write(src / "far" / "far.c", "int far_changed;\n"), "e", "a shared source no mod includes")
        after(lambda: write(s / "mods" / "c" / "source" / "m.c", "int c_changed;\n"), "ce", "a mod's own source")
        after(lambda: write(s / "mods" / "c" / "source" / "new.h", "int new;\n"), "ce", "a file added to a mod")
        after(lambda: (s / "mods" / "c" / "source" / "new.h").unlink(), "e", "the file taken away again: the earlier build, from the store")
        after(lambda: write(s / "t-c" / "test.json", json.dumps({"harness": 1, "name": "t-c", "mods": ["../mods/c"], "about": "x"})), "e", "a test's test.json")
        after(lambda: write(root / "native" / "include" / "luma.h", "// sdk 2\n"), "abcde", "the SDK")
        after(lambda: write(root / "bin" / "luma" / "luma_types.json", '{"t":1}'), "abcde", "the game's self-description")
        after(lambda: write(root / "lumalink.exe", "lumalink 2"), "abcde", "the lumalink program")
        after(lambda: write(root / "clang.exe", "clang 2"), "abcde", "the compiler")

        # A change of the same size, its time put back: no size and time tells it, so what is taken is read all the same, and the rest by a run of everything.
        p = s / "mods" / "c" / "source" / "m.c"
        was = p.stat()
        write(p, "int c_chAnged;\n")
        os.utime(p, ns=(was.st_atime_ns, was.st_mtime_ns))
        _, _, built = world.prepare("work", only=["s/t-a"])
        check(built == [], "a change with the old size and time, in a run that does not use the file, is nothing to it: %s" % built)
        tree, _, built = world.prepare("work", only=["s/t-c"])
        check(built == ["c"] and (tree / "tests/mods/s/mods/c/source/m.c").read_text(encoding="utf-8") == "int c_chAnged;\n", "and in one that does, it is built again: %s" % built)
        was = (p := s / "t-c" / "test.json").stat()
        write(p, p.read_text(encoding="utf-8").replace('"x"', '"y"'))
        os.utime(p, ns=(was.st_atime_ns, was.st_mtime_ns))
        tree, _, _ = world.prepare("work", only=["s/t-c"])
        check('"y"' in (tree / "tests/mods/s/t-c/test.json").read_text(encoding="utf-8"), "a test.json of the old size and time is played as it is now")
        library = next((tree / "tests/mods/s/mods/c/code").rglob("mod.dll"))
        was = library.stat()
        library.write_text(library.read_text(encoding="utf-8").replace("int", "iNt"), encoding="utf-8")
        os.utime(library, ns=(was.st_atime_ns, was.st_mtime_ns))
        world.prepare("work", only=["s/t-c"])
        check("iNt" not in library.read_text(encoding="utf-8"), "a built library damaged with its size and time kept is put right")
        write(s / "mods" / "c" / "source" / "m.c", "int c_chaNged;\n")
        tree, _, built = world.prepare("work", check_all=True)
        check("c" in built and same_as_clean(world, tree)[0], "a run that reads every file leaves the copy as a clean one: %s" % built)

        # Another selection leaves the rest as it is.
        _, _, built = world.prepare("work", only=["s/t-a"])
        check(built == [], "a selection whose mods are there builds none: %s" % built)
        tree, _, built = world.prepare("work", only=["s/t-d"])
        check(built == [] and (tree / "tests/mods/s/mods/a/code").is_dir(), "another selection brings the mod it needs: %s" % built)

        # Another platform and back.
        after(lambda: None, "abcde", "another platform", target="android-arm64")
        after(lambda: None, "e", "this computer's again: from the store")

        # A library changed or lost in the copy, and in the store too.
        library = tree / "tests/mods/s/mods/c/code" / mod_tests.HOST_PLATFORM / "mod.dll"
        after(lambda: library.write_text("broken", encoding="utf-8"), "e", "a library changed in the copy: the kept one again")
        after(lambda: library.unlink(), "e", "a library lost from the copy: the kept one again")
        key = json.loads((root / "work" / "built.json").read_text(encoding="utf-8"))["tests/mods/s/mods/c"]["key"]
        kept = root / "work" / "mod-store" / key / "files" / "code" / mod_tests.HOST_PLATFORM / "mod.dll"

        def both():
            library.write_text("broken", encoding="utf-8")
            kept.write_text("broken too", encoding="utf-8")
        after(both, "ce", "the kept one changed as well: built again")

        # A run ended in the middle: the copy half changed, the rows of the folders it had begun gone, a store folder without its record.
        def ended():
            shutil.rmtree(tree / "tests/mods/s/mods/a/code")
            (tree / "tests/mods/s/mods/b/source/m.c").unlink()
            (tree / "tests/mods/s/mods/b/source/stray.c").write_text("x", encoding="utf-8")
            (root / "work" / "mod-store" / "0000.part-1" / "files").mkdir(parents=True)
        after(ended, "e", "a run ended in the middle")
        (root / "work" / "built.json").write_text("{ cut sho", encoding="utf-8")
        (root / "work" / "hashes.json").write_text("[1", encoding="utf-8")
        after(lambda: None, "e", "both record files cut short")

        # A build that fails is told, keeps nothing, and is tried again; what needs it fails with it.
        world.refuse = {"a"}
        write(src / "one" / "one.c", '#include "../two/two.h"\nint fails;\n')
        _, failed, built = world.prepare("work")
        check(failed == {"a": "refused", "d": "needs a, whose build failed"}, "a build that fails: %s" % failed)
        _, failed, built = world.prepare("work")
        check("a" in built and set(failed) == {"a", "d"}, "and is tried again: %s" % built)
        world.refuse = set()
        after(lambda: None, "ade", "and once it goes well the copy holds nothing of the failed one")

        # An include this reader cannot follow takes in every shared source.
        after(lambda: write(s / "mods" / "c" / "source" / "m.c", '#define H "../../../../src/far/far.c"\n#include H\n'), "ce", "an include through a macro")
        after(lambda: write(src / "far" / "far.c", "int far_again;\n"), "ce", "then a change of a shared source it does not name")

        # Names that are no test.
        origins = mod_tests.origins_of(tree, root / "runs", None)
        check(mod_tests.unknown_names(["s", "s/t-a", "s/t-z", "z"], origins) == ["s/t-z", "z"], "a selection that names no suite or test is told")
        asked = argparse.Namespace(only=["s/t-a"], by_name={"s/t-a"}, renderer="d3d12", bin=None)
        test = tree / "tests/mods/s/t-a/test.json"
        test.write_text(json.dumps({"harness": 1, "name": "t-a", "renderers": ["vulkan"]}), encoding="utf-8")
        rows, units, _ = mod_tests.plan_origin(asked, "", tree / "tests/mods", root / "runs", {})
        check(len(rows) == 1 and rows[0][2] == "not-run" and not units, "a test asked for by name that does not run here is no pass: %s" % rows)
        asked.by_name = set()
        check(mod_tests.plan_origin(asked, "", tree / "tests/mods", root / "runs", {})[0] == [], "and in a set it is left out as before")

        # LumaLink is built in one environment from every shell.
        before = dict(os.environ)
        try:
            os.environ["PKG_CONFIG_PATH"] = "/mingw64/lib/pkgconfig"
            login = mod_tests.cargo_environment()
            del os.environ["PKG_CONFIG_PATH"]
            check(os.name != "nt" or login == mod_tests.cargo_environment(), "a login shell's PKG_CONFIG_PATH does not reach LumaLink's build")
        finally:
            os.environ.clear()
            os.environ.update(before)

        # Mods built for another computer are not played on this one.
        told = subprocess.run([sys.executable, "-X", "utf8", "-I", str(pathlib.Path(mod_tests.__file__)), "--renderer", "vulkan", "--bin", str(root),
                               "--work", str(root / "other"), "--build-for", "linux-x64"], capture_output=True, text=True)
        check(told.returncode != 0 and "--build-only" in told.stderr, "--build-for without --build-only is refused: %s" % told.stderr.strip()[-120:])

        # --list: a mod with nothing to build (a texture) is an input of the test that names it, and of no other.
        write(s / "mods" / "data" / "luma.json", '{"luma": 1, "id": "data"}')
        write(s / "mods" / "data" / "layers" / "base" / "a.png", "pixels")
        write(s / "t-a" / "test.json", json.dumps({"harness": 1, "name": "t-a", "mods": ["../mods/a", {"path": "../mods/data"}]}))
        write(s / "t-after" / "test.json", json.dumps({"harness": 1, "name": "t-after", "continue_from": "t-a"}))
        write(s / "suite.json", json.dumps({**json.loads((s / "suite.json").read_text(encoding="utf-8")), "tests": ["t-a", "t-after"]}))
        args = argparse.Namespace(only=[], bin=str(root / "bin"), jobs=2, target=mod_tests.HOST_PLATFORM, check_all=False, renderer="d3d12")
        told = io.StringIO()
        with contextlib.redirect_stdout(told):
            ready = mod_tests.bring_copy(args, root / "lumalink.exe", root / "work", None)
            mod_tests.list_tests(args, ready, mod_tests.origins_of(ready.tree, root / "runs", None))
        rows = {r["id"]: r for r in map(json.loads, (line for line in told.getvalue().splitlines() if line.startswith("{")))}
        users = sorted(i for i, r in rows.items() if any(f.endswith("data/layers/base/a.png") for f in r["inputs"]))
        check(users == ["s/t-a", "s/t-after"], "a data mod's file is an input of its test and of the one that continues it, and of no other: %s" % users)
        check(any(f.endswith("s/t-a/test.json") for f in rows["s/t-after"]["inputs"]), "the test a chain starts from is an input of the next")
        check(not any(f.endswith("s/t-after/test.json") for f in rows["s/t-a"]["inputs"]), "and not the other way round")
        check(any(f.endswith("src/two/two.h") for f in rows["s/t-a"]["inputs"]), "and so is a header its other mod includes through another")

        # What a file includes is kept by its bytes: another reader's word, or a damaged file, is not taken.
        args.only = ["s/t-a"]

        def key_of_a():
            with contextlib.redirect_stdout(io.StringIO()):
                again = mod_tests.bring_copy(args, root / "lumalink.exe", root / "work", None)
                key = again.key("tests/mods/s/mods/a")
                again.finish()
            return key, again
        right, again = key_of_a()
        kept = root / "work" / "includes.json"
        check(kept.is_file() and key_of_a()[0] == right, "a mod's key is the same with the kept reading")
        check(key_of_a()[1].sources.texts == again.sources.texts != {}, "and the reading is kept")
        for text, what in (('{"reader": "x", "texts": {}}', "another reader's"), ('{"reader"', "a damaged one"), ("[]", "one of another form")):
            kept.write_text(text, encoding="utf-8")
            check(key_of_a()[0] == right, "%s is not taken" % what)
        wrong = json.loads(kept.read_text(encoding="utf-8"))
        kept.write_text(json.dumps({"reader": "old program", "texts": {d: [[], False] for d in wrong["texts"]}}), encoding="utf-8")
        check(key_of_a()[0] == right, "nor an older program's, which found no include")

        # An earlier run's result never answers for this one.
        test.write_text(json.dumps({"harness": 1, "name": "declared"}), encoding="utf-8")
        old = root / "runs" / "runs" / "s" / "declared" / "d3d12" / "result.json"
        write(old, json.dumps({"verdict": "pass"}))
        units = mod_tests.plan_origin(asked, "", tree / "tests/mods", root / "runs", {})[1]
        check(len(units) == 1 and not old.exists(), "a run filed under the test's own name is emptied first")
        write(old, json.dumps({"verdict": "pass"}))
        real_rmtree, shutil.rmtree = shutil.rmtree, lambda *a, **k: None
        try:
            rows, units, judged = mod_tests.plan_origin(asked, "", tree / "tests/mods", root / "runs", {})
        finally:
            shutil.rmtree = real_rmtree
        check([r[2] for r in rows] == ["not-run"] and not units and not judged, "and when it cannot be, the test is not run: %s" % rows)
        unit = {"run_root": root / "runs", "suite": tree / "tests/mods/s", "tests": ["t-a"]}
        for code, verdict, agrees in ((0, "pass", True), (1, "fail", True), (3, "pass", False), (0, "fail", False)):
            write(old, json.dumps({"verdict": verdict}))
            check((not mod_tests.died_after(asked, [dict(unit, code=code)])) == agrees, "a runner's exit code %d beside a %s" % (code, verdict))
    finally:
        for n, v in real.items():
            setattr(mod_tests, n, v)


if __name__ == "__main__":
    with tempfile.TemporaryDirectory() as folder:
        cases(pathlib.Path(folder).resolve())
    print("mod_prepare: %s" % ("holds" if not FAILED else "%d broken" % len(FAILED)))
    sys.exit(1 if FAILED else 0)
