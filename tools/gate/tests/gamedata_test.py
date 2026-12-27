"""gamedata_test.py: game data by key (tools/gate/gamedata.py, package T4), without the game, an importer or a disc.

    python -X utf8 -I tools/gate/tests/gamedata_test.py [--work FOLDER]

Everything is temporary: a git repository as the tree (crates/nebula-import and runtime/include/galaxy/store_version.inc), a
folder as game-data, a stand-in importer that writes a tiny game.pak with the real header (the 64-byte header of cook/store.rs).

  key_found_then_made       a key not in the folder is made by the importer from the disc's image into <disc>-<store>-<12
                            characters of the importer's hash>/game.pak and registered; asked again it is found and the
                            importer does not run
  key_follows_the_importer  a changed crates/nebula-import or store version is another key: made again
  made_data_is_checked      the data's header must say the key's store version and disc; a stand-in that writes another
                            is a fail and leaves no folder
  kinds_of_not_had          no disc image is env, no importer tool, an importer that exits 3 fail (and leaves no part folder)
  adopted_by_its_key        a folder is registered under the key its key.txt says when its game.pak is that disc's and store's; one that says
                            none is left where it is and reported; none is moved, changed or deleted; again changes nothing
  every_input               a change of any file the data is made by gives another key, and the crates' sources build in no other file
  removed_when_old          below the free-space floor, a folder made here that no run used for 14 days is removed; an adopted
                            folder is only unregistered; above the floor nothing is touched
  import_that_takes_too_much  one over the processor time or the memory of the budget is a fail that says which and leaves no folder, 2.0.0's
                            numbers among them; what a program took is read from the system
  header_read               the store version and the disc from the header; a file that is no store is refused
Exit 0 when every case holds.
"""
import datetime
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import gamedata  # noqa: E402

GIT = gamedata.GIT
IMPORTER = '''import pathlib, sys
args = sys.argv[1:]
assert args[0] == "import" and args[2] == "--output", args
image, out = pathlib.Path(args[1]), pathlib.Path(args[3])
store, disc, mode = [l.strip() for l in pathlib.Path(__file__).with_name("plan.txt").read_text().splitlines()[:3]]
if mode == "fail":
    sys.exit(3)
out.mkdir(parents=True)
head = bytearray(64)
head[:8] = b"NBSTORE\\0"
head[8:12] = int(store).to_bytes(4, "little")
head[48:54] = disc.encode()
(out / "game.pak").write_bytes(bytes(head) + image.read_bytes())
'''


def header(store, disc):
    head = bytearray(64)
    head[:8] = b"NBSTORE\0"
    head[8:12] = int(store).to_bytes(4, "little")
    head[48:54] = disc.encode()
    return bytes(head)


class World:
    def __init__(self, tmp):
        self.t = pathlib.Path(tmp)
        self.tree = self.t / "tree"
        self.root = self.t / "game-data"
        self.runs = []
        self.cost = None
        self.script = self.t / "importer.py"
        self.script.write_text(IMPORTER, encoding="utf-8")
        self.plan = self.t / "plan.txt"
        self.set_plan("37", "RMGE01", "ok")
        self.image = self.t / "disc.iso"
        self.image.write_bytes(b"DISC")
        self.tree.mkdir()
        self.sh("init", "-q", "-b", "main")
        for k, v in (("user.name", "keepvaibin"), ("user.email", "122556909+keepvaibin@users.noreply.github.com"),
                     ("commit.gpgsign", "false")):
            self.sh("config", k, v)
        self.commit("c1", store="37", importer="A")

    def set_plan(self, store, disc, mode):
        self.plan.write_text("%s\n%s\n%s\n" % (store, disc, mode), encoding="utf-8")

    def sh(self, *a):
        r = subprocess.run([GIT, "-C", str(self.tree), *a], capture_output=True, text=True)
        assert r.returncode == 0, "git %s: %s" % (" ".join(a), r.stderr)
        return r.stdout.strip()

    def commit(self, message, store=None, importer=None, cooked="1_000"):
        if store is not None:
            p = self.tree / "runtime" / "include" / "galaxy" / "store_version.inc"
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text(store + "\n", encoding="utf-8")
        if importer is not None:
            p = self.tree / "crates" / "nebula-import" / "src" / "lib.rs"
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text("// importer %s\npub const COOKED_GAME: u64 = %s;\n" % (importer, cooked), encoding="utf-8")
        (self.tree / "notes.txt").write_text(message + "\n", encoding="utf-8")
        self.sh("add", "-A")
        self.sh("commit", "-q", "-m", message)

    def data(self, images=None):
        def run(cmd, log):
            self.runs.append([str(c) for c in cmd])
            r = subprocess.run([sys.executable, str(self.script), *[str(c) for c in cmd[1:]]], capture_output=True, text=True)
            with open(log, "ab") as f:
                f.write((r.stdout + r.stderr).encode())
            return r.returncode, self.cost
        return gamedata.GameData(self.root, images if images is not None else {"RMGE01": self.image, "RMGP01": self.image}, GIT, run)

    def ensure(self, data, disc="RMGE01", importer=None, now=None):
        return data.ensure(disc, self.tree, importer or self.script, self.t / "make.log", now)

    def tree_hash(self):
        return gamedata.importer_tree_hash(GIT, self.tree)


# The files of other folders that no data is made by: the crates' tests read them (the lava's shader too: lava_picture.rs compares one number),
# and the rule check of the surfaces' code (census_invariants.rs).
TESTS_OWN = r"native/tests/.*|tests/mods/.*|runtime/src/render/pbr/.*|runtime/include/galaxy/render/pbr/.*|runtime/shaders/pbr/.*|runtime/shaders/rt/rt_thick_lava\.hlsli"


class Cases(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.w = World(self.tmp.name)

    def test_key_found_then_made(self):
        w = self.w
        data = w.data()
        pak, how, key = w.ensure(data)
        self.assertEqual((how, key), ("made", "RMGE01-37-" + w.tree_hash()[:12]))
        self.assertEqual(pak, w.root / key / "game.pak")
        self.assertEqual(gamedata.read_header(pak), (37, "RMGE01"))
        self.assertEqual(len(w.runs), 1)
        self.assertEqual(w.runs[0][1:3], ["import", str(w.image)], "from the disc's image")
        self.assertTrue(w.runs[0][4].endswith(key + ".part"), "into a folder of its own until whole")
        self.assertFalse((w.root / (key + ".part")).exists())
        row = data.registry.find(key)
        self.assertEqual((row["how"], pathlib.Path(row["path"])), ("made", pak))
        pak2, how2, key2 = w.ensure(w.data())
        self.assertEqual((pak2, how2, key2), (pak, "found", key))
        self.assertEqual(len(w.runs), 1, "found: the importer did not run")

    def test_the_key_is_twelve_characters_of_the_tree_hash(self):
        self.assertEqual(gamedata.key_of("RMGP01", 40, "0123456789abcdef0123"), "RMGP01-40-0123456789ab")

    def test_key_follows_the_importer_and_the_store_version(self):
        w = self.w
        data = w.data()
        _, _, key1 = w.ensure(data)
        w.commit("importer changes", importer="B")
        _, how, key2 = w.ensure(data)
        self.assertEqual(how, "made")
        self.assertNotEqual(key1, key2)
        self.assertTrue((w.root / key1 / "game.pak").is_file() and (w.root / key2 / "game.pak").is_file(), "the old one stays")
        w.set_plan("38", "RMGE01", "ok")
        w.commit("store 38", store="38")
        _, how, key3 = w.ensure(data)
        self.assertEqual((how, key3[:10]), ("made", "RMGE01-38-"))
        w.commit("docs only")  # nothing under the importer changed: the same key
        self.assertEqual(w.ensure(data)[1], "found")

    def test_made_data_is_checked(self):
        w = self.w
        data = w.data()
        w.set_plan("36", "RMGE01", "ok")
        with self.assertRaises(gamedata.DataError) as caught:
            w.ensure(data)
        self.assertEqual(caught.exception.kind, "fail")
        self.assertIn("store 36", str(caught.exception))
        w.set_plan("37", "RMGP01", "ok")
        with self.assertRaises(gamedata.DataError) as caught:
            w.ensure(data)
        self.assertIn("RMGP01", str(caught.exception))
        self.assertEqual([p.name for p in w.root.iterdir() if p.name != "registry.tsv" and not p.name.endswith(".lock")], [],
                         "no folder is left for data that is not the key's")

    def test_data_larger_than_the_room_asked_for(self):
        w = self.w
        w.commit("c2", importer="B", cooked="67")
        with self.assertRaises(gamedata.DataError) as caught:
            w.ensure(w.data())
        self.assertEqual(caught.exception.kind, "fail", "68 bytes made, 67 stated")
        self.assertIn("COOKED_GAME", str(caught.exception))
        w.commit("c3", importer="C", cooked="68")
        self.assertEqual(w.ensure(w.data())[1], "made")

    def test_an_import_that_takes_too_much(self):
        w, data = self.w, self.w.data()
        for cost, said in (((4775.0, 1741.0), ["4775 s", "1741 MB"]), ((gamedata.IMPORT_SECONDS + 1.0, 700.0), ["processor time"]),
                           ((500.0, gamedata.IMPORT_MB + 1.0), ["memory"])):
            w.cost = cost
            with self.assertRaises(gamedata.DataError) as c:
                w.ensure(data)
            self.assertEqual(c.exception.kind, "fail")
            for word in said:
                self.assertIn(word, str(c.exception))
            self.assertFalse(any(p.is_dir() for p in w.root.iterdir()), "nothing is left")
        w.cost = (500.0, 800.0)
        self.assertEqual(w.ensure(data)[1], "made")

    @unittest.skipUnless(os.name == "nt", "the system's numbers are read on Windows")
    def test_what_a_program_took_is_read(self):
        log = self.w.t / "cost.log"
        busy = "import time; held = bytearray(200 << 20); began = time.process_time()\nwhile time.process_time() - began < 0.5: pass"
        code, (seconds, mb) = gamedata.GameData(self.w.root).run([sys.executable, "-c", busy], log)
        self.assertEqual(code, 0)
        self.assertTrue(0.5 <= seconds < 30 and 200 <= mb < 1000, (seconds, mb))

    def test_kinds_of_not_had(self):
        w = self.w
        with self.assertRaises(gamedata.DataError) as caught:
            w.ensure(w.data(images={}))
        self.assertEqual(caught.exception.kind, "env", "no disc image on this machine")
        with self.assertRaises(gamedata.DataError) as caught:
            w.ensure(w.data(), importer=w.t / "missing.exe")
        self.assertEqual(caught.exception.kind, "tool", "no importer")
        w.set_plan("37", "RMGE01", "fail")
        with self.assertRaises(gamedata.DataError) as caught:
            w.ensure(w.data())
        self.assertEqual(caught.exception.kind, "fail", "the importer exited 3")
        self.assertIn("exited 3", str(caught.exception))
        self.assertEqual([p.name for p in w.root.iterdir() if p.suffix == ".part"], [])

    def test_key_follows_every_input_of_the_importer(self):
        w = self.w
        keys = {w.tree_hash()}
        for path in gamedata.IMPORTER_INPUTS:
            p = w.tree / path
            if path in ("crates/luma-validate", "crates/nebula-import", "data/placeholder"):
                p = p / "src" / "more.txt"
            p.parent.mkdir(parents=True, exist_ok=True)
            p.write_text("one\n", encoding="utf-8")
            w.commit("%s changes" % path)
            keys.add(w.tree_hash())
        self.assertEqual(len(keys), len(gamedata.IMPORTER_INPUTS) + 1, "a change of any input gives another key")
        (w.tree / "runtime" / "src" / "other.cpp").write_text("x\n", encoding="utf-8")
        w.commit("another file")
        self.assertIn(w.tree_hash(), keys)

    def test_every_file_the_crates_build_in_is_an_input(self):
        """The sources of this repository: a file outside the crate that one builds in is in IMPORTER_INPUTS, or a test's own (TESTS_OWN)."""
        root = HERE.parent.parent.parent
        inputs = [root / p for p in gamedata.IMPORTER_INPUTS] + [root / gamedata.STORE_FILE]
        found, missing = 0, []
        for crate in ("nebula-import", "luma-validate"):
            for source in sorted((root / "crates" / crate).rglob("*.rs")):
                if source.name.endswith("_tests.rs") or "tests" in source.relative_to(root / "crates" / crate).parts:
                    continue
                text = source.read_text(encoding="utf-8")
                for m in re.finditer(r'(?:include(?:_str|_bytes)?!\(\s*|#\[path\s*=\s*)"([^"]+)"', text):
                    path = (source.parent / m.group(1)).resolve()
                    name = path.relative_to(root.resolve()).as_posix()
                    if any(path == i.resolve() or i.resolve() in path.parents for i in inputs):
                        found += 1
                    elif not re.fullmatch(TESTS_OWN, name):
                        missing.append("%s: %s" % (source.relative_to(root).as_posix(), name))
        self.assertEqual(missing, [])
        self.assertGreater(found, 40, "the search finds the files that are built in")

    # --- folders made elsewhere ------------------------------------------------------------------------------------------

    def folder_of(self, disc):
        folder = self.w.t / ("made-%s" % disc)
        folder.mkdir()
        (folder / "game.pak").write_bytes(header(37, disc))
        (folder / "key.txt").write_text("%s-37-%s\n" % (disc, self.w.tree_hash()[:12]), encoding="utf-8")
        return folder

    def test_adopted_by_the_key_the_folder_says(self):
        w = self.w
        data = w.data()
        pak, _, key = w.ensure(data)
        self.assertEqual((pak.parent / "key.txt").read_text(encoding="utf-8"), key + "\n")
        other = gamedata.GameData(w.t / "other", images={}, git=GIT)
        silent = w.t / "us-pak-37"
        silent.mkdir()
        (silent / "game.pak").write_bytes(header(37, "RMGE01"))
        wrong = w.t / "wrong"
        wrong.mkdir()
        (wrong / "game.pak").write_bytes(header(37, "RMGP01"))
        (wrong / "key.txt").write_text(key + "\n", encoding="utf-8")
        broken = w.t / "us-pak-41"
        broken.mkdir()
        (broken / "game.pak").write_bytes(b"not a store")
        report = {pathlib.Path(f).name: (k, t) for f, k, t in other.adopt([pak.parent, silent, wrong, broken])}
        self.assertEqual(report[key][0], key)
        self.assertEqual([report[n][0] for n in ("us-pak-37", "wrong", "us-pak-41")], [None] * 3)
        self.assertIn("which importer made it", report["us-pak-37"][1])
        self.assertIn("RMGP01", report["wrong"][1])
        self.assertIn("not a game store", report["us-pak-41"][1])
        rows = other.registry.read()
        self.assertEqual([(r["key"], r["how"]) for r in rows], [(key, "adopted")])
        self.assertEqual(other.ensure("RMGE01", w.tree, w.script, w.t / "log.txt")[1:], ("found", key), "no cook")
        self.assertIn("already registered", other.adopt([pak.parent])[0][2])

    # --- removal ---------------------------------------------------------------------------------------------------------------

    def test_removed_when_old(self):
        w = self.w
        data = w.data()
        _, _, made_key = w.ensure(data)
        folder = self.folder_of("RMGP01")
        data.adopt([folder])
        old = datetime.datetime.now() - datetime.timedelta(days=20)
        data.registry.change(lambda rows: [dict(r, **{"last used": gamedata.stamp(old)}) for r in rows])
        enough = 400 * 10 ** 9
        self.assertEqual(data.clean(enough), [], "with room to spare nothing is touched")
        self.assertTrue((w.root / made_key / "game.pak").is_file())
        done = dict(data.clean(100 * 10 ** 9))
        self.assertIn("removed", done[made_key])
        self.assertFalse((w.root / made_key).exists(), "the folder the gate made is removed")
        adopted_key = [k for k in done if k != made_key][0]
        self.assertIn("unregistered", done[adopted_key])
        self.assertTrue((folder / "game.pak").is_file(), "an adopted folder is never deleted")
        self.assertEqual(data.registry.read(), [])

    def test_a_folder_used_lately_stays(self):
        w = self.w
        data = w.data()
        _, _, key = w.ensure(data)
        data.registry.change(lambda rows: [dict(r, **{"last used": gamedata.stamp(datetime.datetime.now() - datetime.timedelta(days=13))})
                                           for r in rows])
        self.assertEqual(data.clean(0), [], "13 days is not 14")
        w.ensure(data)  # a find touches it
        self.assertLess((datetime.datetime.now() - datetime.datetime.fromisoformat(data.registry.find(key)["last used"])).total_seconds(), 60)

    def test_header_read(self):
        w = self.w
        p = w.t / "x.pak"
        p.write_bytes(header(37, "RMGJ01") + b"data")
        self.assertEqual(gamedata.read_header(p), (37, "RMGJ01"))
        p.write_bytes(b"short")
        with self.assertRaises(ValueError):
            gamedata.read_header(p)
        with self.assertRaises(ValueError):
            gamedata.read_header(w.t / "missing.pak")

    def test_the_command_lists_and_adopts(self):
        w = self.w
        import contextlib
        import io
        folder = self.folder_of("RMGE01")
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(gamedata.main(["adopt", "--root", str(w.root), "--folders", str(folder)]), 0)
            self.assertEqual(gamedata.main(["list", "--root", str(w.root)]), 0)
        self.assertIn("RMGE01-37-", out.getvalue())
        self.assertIn("adopted", out.getvalue())


def main():
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("gamedata_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
