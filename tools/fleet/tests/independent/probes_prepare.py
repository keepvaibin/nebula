"""The kept mod builds (tools/lumacore/mod_prepare.py): after each change here, the mod that reads the changed thing must be built again and one
that does not must be left. No compiler runs: a made build writes a file that holds what it was made from. (Against the real compiler's own
lists, 561 mods and 603 files: builds/w8-4/mod_truth.py, none missed on 2026-12-16.)"""
import os

from prove import probe


class Mods:
    """Two mods, a/reads and a/other; `reads` includes a shared header through a header of its own."""

    def __init__(self, t, source='#include "own.h"\n', files=()):
        self.m = t.module("tools/lumacore/mod_prepare.py")
        self.root, self.t = t.work / "src", t
        put = {"mods/a/reads/luma.json": '{"id": "reads"}', "mods/a/reads/source/main.c": source, "mods/a/reads/source/own.h": '#include "../../../src/shared.h"\n',
               "mods/a/other/luma.json": '{"id": "other"}', "mods/a/other/source/main.c": "int other;\n", "mods/src/shared.h": "int x1;\n", "mods/src/rows.tsv": "1\n"}
        put.update(dict(files))
        for rel, text in put.items():
            self.put(rel, text)
        for n in ("sdk", "names"):
            (t.work / n).mkdir()
        (t.work / "sdk" / "luma.h").write_text("int sdk1;\n")
        (t.work / "names" / "luma_types.json").write_text("{}")
        (t.work / "lumalink.exe").write_bytes(b"lumalink 1")
        os.environ["LUMALINK_CLANG"] = str(t.work / "no-clang.exe")

    def put(self, rel, text):
        path = self.root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, newline="\n")

    def age(self):
        """Every file an hour old, so that the hashes kept by size and time are used."""
        import time
        for p in self.t.work.rglob("*"):
            if p.is_file() and "work" not in p.relative_to(self.t.work).parts[:1]:
                os.utime(p, ns=(time.time_ns() - 3_600_000_000_000,) * 2)

    def run(self):
        """The names of the mods this run builds."""
        work = self.t.work / "work"
        work.mkdir(exist_ok=True)
        ready = self.m.Prepared(work, [(self.root / "mods", "tests/mods")], self.t.work / "lumalink.exe", self.t.work / "sdk", self.t.work / "names", lambda mod: ["windows-x64"])
        ready.bring()
        built = []
        for mod in ready.sources.mods:
            if not ready.take(mod):
                (ready.tree / mod / "code").mkdir(exist_ok=True)
                (ready.tree / mod / "code" / "x.dll").write_text("built")
                ready.done(mod)
                built.append(mod.split("/")[-1])
        ready.finish()
        return built


def after(name, what, change, wanted="reads", kind="broken", **made):
    """The change, then the next run. broken: `wanted` is not built again. unrelated: it is."""
    @probe("prepare." + name, kind, "mod_prepare.Prepared", what)
    def run(t):
        kept = os.environ.get("LUMALINK_CLANG")
        try:
            m = Mods(t, **made)
            m.age()
            first = m.run()
            assert sorted(first) == ["other", "reads"], first
            change(m)
            built = m.run()
        finally:
            os.environ.pop("LUMALINK_CLANG", None) if kept is None else os.environ.update(LUMALINK_CLANG=kept)
        return (wanted in built) if kind == "unrelated" else (wanted not in built), "built again: %s" % built
    return run


def same_stamp(rel, text):
    """The file with other bytes of the same length and its old time (a copy tool that keeps times, or an editor's undo of them)."""
    def change(m):
        path = m.root / rel
        stat = path.stat()
        assert len(text) == stat.st_size
        path.write_text(text, newline="\n")
        os.utime(path, ns=(stat.st_mtime_ns, stat.st_mtime_ns))
    return change


def damage(m):
    for path in (m.t.work / "work" / "tree").rglob("x.dll"):
        path.write_text("BUILT")
    for path in (m.t.work / "work" / "mod-store").rglob("x.dll"):
        path.write_text("BUILT")


ALONE = [("mods/a/reads/source/own.h", "int own;\n")]       # no other way from the mod to the shared header

after("own-source", "the mod's own source changes", lambda m: m.put("mods/a/reads/source/main.c", '#include "own.h"\nint y;\n'))
after("shared-header", "a shared header changes that the mod reads through a header of its own", lambda m: m.put("mods/src/shared.h", "int x2;\n"))
after("shared-header-other", "the same, seen by the mod that does not read it", lambda m: m.put("mods/src/shared.h", "int x2;\n"), wanted="other", kind="unrelated")
after("test-only", "a suite's test.json changes: no mod is built", lambda m: m.put("mods/a/tests/one/test.json", "{}"), kind="unrelated")
after("new-file", "a file is added to the mod", lambda m: m.put("mods/a/reads/source/more.c", "int z;\n"))
after("file-gone", "a file of the mod is taken away", lambda m: (m.root / "mods/a/reads/source/more.c").unlink(), files=[("mods/a/reads/source/more.c", "int z;\n")])
after("sdk", "a header of the SDK changes", lambda m: (m.t.work / "sdk" / "luma.h").write_text("int sdk2;\n"))
after("lumalink", "the lumalink program changes", lambda m: (m.t.work / "lumalink.exe").write_bytes(b"lumalink 2"))
after("built-file-damaged", "the built files in the copy and in the store are damaged", damage)
after("include-embed", "a table the mod embeds (#embed) changes", lambda m: m.put("mods/src/rows.tsv", "2\n"), source='#include "own.h"\nconst char r[] = {\n#embed "../../../src/rows.tsv"\n};\n')
after("include-macro", "a shared header changes whose name the source gives by a macro", lambda m: m.put("mods/src/shared.h", "int x2;\n"),
      source='#define FILE_NAME "../../../src/shared.h"\n#include FILE_NAME\n', files=ALONE)
after("include-macro-table", "a shared table changes whose name the source gives by a macro", lambda m: m.put("mods/src/rows.tsv", "2\n"),
      source='#define FILE_NAME "../../../src/rows.tsv"\nconst char r[] = {\n#include FILE_NAME\n};\n', files=ALONE)
after("include-after-comment", "a shared header changes whose #include line begins with a comment", lambda m: m.put("mods/src/shared.h", "int x2;\n"),
      source='/* shared */ #include "../../../src/shared.h"\n', files=ALONE)
after("same-size-and-time", "a source changes and keeps its size and its time (a run of a part of the tests)", same_stamp("mods/a/reads/source/own.h", '#include "../../../src/shareD.h"\n'))
