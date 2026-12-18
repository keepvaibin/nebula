"""self_test.py: the proving suite's own tests. A wrong reader here would call a hole closed, so each part is given a case with a known answer and
a planted fault it must find.

    python -X utf8 -I tools/fleet/tests/independent/self_test.py
"""
import contextlib
import io
import pathlib
import struct
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import graph  # noqa: E402
import inputs_audit  # noqa: E402
import prove  # noqa: E402


def row(ident, outcome):
    return {"id": ident, "outcome": outcome}


class Verdict(unittest.TestCase):
    """prove.py's exit code."""

    def code(self, results, known=(), whole=True):
        return prove.verdict(results, {k: ["a", "gap", "x"] for k in known}, whole)[0]

    def test_outcomes(self):
        self.assertEqual([prove.outcome_of(k, s) for k in prove.KINDS for s in (True, False)],
                         [prove.FALSE_SUCCESS, prove.RIGHT, prove.RIGHT, prove.FALSE_FAILURE, prove.MOVED, prove.RIGHT])

    def test_exit(self):
        self.assertEqual(self.code([row("a", prove.RIGHT)]), 0)
        self.assertEqual(self.code([row("a", prove.FALSE_SUCCESS)], ["a"]), 0)
        for bad in (prove.FALSE_SUCCESS, prove.FALSE_FAILURE, prove.MOVED, prove.ERROR):
            self.assertEqual(self.code([row("a", bad)]), 1, bad)
        self.assertEqual(self.code([row("a", prove.ERROR)], ["a"]), 1, "an error is never a known finding")
        self.assertEqual(self.code([row("a", prove.RIGHT)], ["a"]), 1, "a mended finding must leave the list")
        self.assertEqual(self.code([row("a", prove.RIGHT)], ["b"]), 1, "a listed name no probe has")
        self.assertEqual(self.code([row("a", prove.RIGHT)], ["b"], whole=False), 0)
        self.assertEqual(self.code([]), 1, "no probe ran")

    def probed(self, function, kind="broken"):
        return prove.run_probe({"id": "x", "kind": kind, "method": "", "what": "", "run": function}, HERE)["outcome"]

    def test_probe_that_proves_nothing(self):
        self.assertEqual(self.probed(lambda t: (None, "")), prove.ERROR)
        self.assertEqual(self.probed(lambda t: (0, "")), prove.ERROR)
        self.assertEqual(self.probed(lambda t: sys.exit(0)), prove.ERROR)
        self.assertEqual(self.probed(lambda t: t.need("no/such/file") and (False, "")), prove.ABSENT)
        self.assertEqual(self.probed(lambda t: (False, "")), prove.RIGHT)

    def test_known_list(self):
        with tempfile.TemporaryDirectory() as folder:
            path = pathlib.Path(folder) / "k.tsv"
            for text, good in (("a\tb\tgap\tc\n", True), ("a\tb\tgap\n", False), ("a\tb\tfine\tc\n", False), ("a\tb\tgap\tc\n" * 2, False), ("a\t\tgap\tc\n", False)):
                path.write_text(text)
                with self.subTest(text):
                    if good:
                        self.assertEqual(list(prove.read_known(path)), ["a"])
                    else:
                        self.assertRaises(SystemExit, prove.read_known, path)

    def test_every_listed_name_is_a_probe(self):
        prove.load_probes()
        self.assertEqual(set(prove.read_known(HERE / "known-missed.tsv")) - set(prove.PROBES), set())
        for name in prove.PROBES:
            self.assertRegex(name, r"^[a-z0-9.-]+$")


def deps_log(records, version=4, cut=0):
    """A .ninja_deps file: each record (output, [inputs])."""
    ids, body = {}, b""
    for out, ins in records:
        for name in [out] + ins:
            if name not in ids:
                data = name.encode() + b"\0" * (-len(name) % 4)
                body += struct.pack("<I", len(data) + 4) + data + struct.pack("<I", ~len(ids) & 0xFFFFFFFF)
                ids[name] = len(ids)
        numbers = [ids[out]] + ([1, 0] if version == 4 else [1]) + [ids[n] for n in ins]
        body += struct.pack("<I", 0x80000000 | 4 * len(numbers)) + struct.pack("<%di" % len(numbers), *numbers)
    data = b"# ninjadeps\n" + struct.pack("<i", version) + body
    return data[:-cut] if cut else data


NINJA = """build gen$:d/a.h | extra.txt: CUSTOM_COMMAND C$:/src/tool.py C$:/src/in$ put.json || order.stamp
  COMMAND = python C:/src/tool.py
build obj/a.obj: CXX_COMPILER C$:/src/a.cpp || gen$:d/a.h
build obj/b.obj: CXX_COMPILER $
    C$:/src/b.cpp
build app.exe: CXX_LINK obj/a.obj | C$:/src/app.def
build all: phony app.exe
"""
RULES = "rule CXX_COMPILER\n  deps = msvc\n  command = cl\nrule CXX_LINK\n  command = link\nrule CUSTOM_COMMAND\n  command = $COMMAND\n"


class Graphs(unittest.TestCase):
    def make(self, records=(("obj/a.obj", ["C:\\src\\A.h", "gen:d/a.h"]), ("obj/b.obj", ["C:/src/b.h"])), **more):
        folder = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory()))
        (folder / "build.ninja").write_text(NINJA)
        (folder / "rules.ninja").write_text(RULES)
        (folder / ".ninja_deps").write_bytes(deps_log(records, **more))
        return graph.Graph(folder / "build.ninja", folder / ".ninja_deps", "C:/src", "C:/out")

    def names(self, g, rel):
        return {k.replace("c:/out/", "") for k in g.reached(rel)}

    def test_reach(self):
        for version in (3, 4):
            g = self.make(version=version)
            self.assertEqual(self.names(g, "a.cpp"), {"obj/a.obj", "app.exe", "all"})
            self.assertEqual(self.names(g, "a.h"), {"obj/a.obj", "app.exe", "all"}, "a header, from the compiler's own list, in other letters")
            self.assertEqual(self.names(g, "b.h"), {"obj/b.obj"})
            self.assertEqual(self.names(g, "b.cpp"), {"obj/b.obj"}, "an input on the statement's second line")
            self.assertEqual(self.names(g, "in put.json"), {"gen:d/a.h", "extra.txt", "obj/a.obj", "app.exe", "all"}, "through a generated header")
            self.assertEqual(self.names(g, "app.def"), {"app.exe", "all"}, "an input after the bar")
            self.assertEqual(self.names(g, "unread.txt"), set())

    def test_order_only_is_no_input(self):
        g = self.make(records=(("obj/a.obj", []), ("obj/b.obj", [])))
        self.assertEqual(self.names(g, "in put.json"), {"gen:d/a.h", "extra.txt"})

    def test_last_record_counts(self):
        g = self.make(records=(("obj/a.obj", ["C:/src/old.h"]), ("obj/b.obj", []), ("obj/a.obj", ["C:/src/new.h"])))
        self.assertEqual(self.names(g, "old.h"), set())
        self.assertIn("app.exe", self.names(g, "new.h"))

    def test_never_built_is_said(self):
        self.assertEqual(len(self.make().silent), 0)
        self.assertEqual([e.outs for e in self.make(records=(("obj/a.obj", []),)).silent], [["obj/b.obj"]])
        self.assertEqual(len(self.make(cut=3).silent), 1, "a record cut short is none")

    def test_foreign_log(self):
        with tempfile.TemporaryDirectory() as folder:
            path = pathlib.Path(folder) / "d"
            path.write_bytes(deps_log([], version=9))
            self.assertRaises(ValueError, graph.read_deps, path)
            path.write_bytes(b"something else")
            self.assertRaises(ValueError, graph.read_deps, path)


class HiddenInputs(unittest.TestCase):
    def audit(self, inputs):
        root = pathlib.Path(self.enterContext(tempfile.TemporaryDirectory())).resolve()
        dev, folder = root / "tree" / "tools" / "dev", root / "graph"
        dev.mkdir(parents=True)
        folder.mkdir()
        (dev / "make.py").write_text("import helper\nopen('rows.tsv')\n")
        (dev / "helper.py").write_text("import deeper\n")
        (dev / "deeper.py").write_text("")
        (dev / "rows.tsv").write_text("")
        top = (root / "tree").as_posix()
        escaped = " ".join((top + "/tools/dev/" + n).replace(":", "$:").replace(" ", "$ ") for n in inputs)
        (folder / "build.ninja").write_text("build x.h: CUSTOM_COMMAND %s\n  COMMAND = python %s/tools/dev/make.py x.h\n" % (escaped, top))
        (folder / "rules.ninja").write_text("rule CUSTOM_COMMAND\n  command = $COMMAND\n")
        (folder / ".ninja_deps").write_bytes(deps_log([]))
        (folder / "ctest.txt").write_text("# Build directory: %s/out\n" % root.as_posix())
        rows, programs, unknown = inputs_audit.audit(root / "tree", folder, top)
        self.assertEqual((programs, unknown), (1, 0))
        return {r["hidden"].split("/")[-1] for r in rows}

    def test_hidden(self):
        self.assertEqual(self.audit(["make.py", "helper.py", "deeper.py", "rows.tsv"]), set())
        self.assertEqual(self.audit(["make.py", "helper.py", "rows.tsv"]), {"deeper.py"}, "an import of an import")
        self.assertEqual(self.audit(["make.py"]), {"helper.py", "deeper.py", "rows.tsv"})



class Selection(unittest.TestCase):
    def test_a_build_that_reads_nothing_of_the_tree_is_refused(self):
        import selection_audit
        with self.assertRaises(SystemExit):
            selection_audit.enough("a build", 0, 12000)
        selection_audit.enough("a build", 2500, 12000)


class Inventory(unittest.TestCase):
    TEXT = "## To Agent 1 (18:00)\n### A4-01, defect: one\n- `gate.a`\n**A4-02, gap: two** (`look.b`)\n## Second look\n### To Agent 3: x\n**A4-03, defect: three.** words\n"

    def made(self, now, verdicts=None):
        import inventory
        rows = lambda outcomes: {"commit": "c", "dirty": False, "counts": {}, "results": [
            {"id": i, "kind": "broken", "method": "m", "what": "w", "outcome": o, "detail": ""} for i, o in outcomes.items()]}
        said = {"A4-03": {"state": "mended", "seen_on": "x", "note": ""}} if verdicts is None else verdicts
        return {f["id"]: f for f in inventory.inventory(self.TEXT, said, rows({"gate.a": prove.FALSE_SUCCESS}), rows(now))["findings"]}

    def test_states(self):
        got = self.made({"gate.a": prove.RIGHT, "loop.look.b": prove.FALSE_SUCCESS})
        self.assertEqual({k: (v["state"], v["to"], v["probes"]) for k, v in got.items()},
                         {"A4-01": ("mended", "Agent 1", ["gate.a"]), "A4-02": ("open", "Agent 1", ["loop.look.b"]), "A4-03": ("mended", "Agent 3", [])})

    def test_the_user_is_not_named(self):
        import inventory
        for text in (r"C:\\Users\\someone\\AppData\\Local\\Temp\\x", "c:/Users/someone/AppData/Local/Temp/x", r"'C:\\Users\\some", r"D:\Users\someone"):  # release-check: allow
            self.assertNotIn("some", inventory.scrubbed(text))
        self.assertEqual(inventory.scrubbed("three users of D:/work"), "three users of D:/work")

    def test_a_finding_nothing_decides_is_refused(self):
        with self.assertRaises(SystemExit):
            self.made({"gate.a": prove.RIGHT, "loop.look.b": prove.RIGHT}, {})
        with self.assertRaises(SystemExit):
            self.made({"gate.a": prove.RIGHT, "loop.look.b": prove.RIGHT}, {"A4-03": {"state": "open"}, "A4-09": {"state": "open"}})


class ShadowRows(unittest.TestCase):
    def test_kinds(self):
        import shadow_rows
        row = lambda n, failed, exit_code=0: {"trial": n, "narrow": {"build_exit": exit_code}, "whole": {"build_exit": 0, "failed": {t: "x" for t in failed}}}
        rows = [row(0, ["a", "noisy"]), row(1, ["b", "noisy"]), row(2, ["noisy"]), row(3, []), row(4, ["c"], 1), row(5, ["d"]), row(6, []), row(7, [])]
        done, often = shadow_rows.judged(rows, lambda r: None if r["trial"] == 5 else {"a"})
        self.assertEqual(often, {"noisy"})
        self.assertEqual([(k, m) for _, k, m in done], [("found", []), ("MISSED", ["b"]), ("seen by no test", []), ("seen by no test", []), ("did not build", []),
                                                        ("no list of what was played", []), ("seen by no test", []), ("seen by no test", [])])

    def test_what_no_miss_proves(self):
        import shadow_rows
        self.assertLess(shadow_rows.least(59), 0.05)
        self.assertGreater(shadow_rows.least(58), 0.05)
        self.assertEqual(shadow_rows.least(0), 1.0)


if __name__ == "__main__":
    with contextlib.redirect_stdout(io.StringIO()):
        suite = unittest.defaultTestLoader.loadTestsFromModule(sys.modules["__main__"])
    sys.exit(not unittest.TextTestRunner().run(suite).wasSuccessful())
