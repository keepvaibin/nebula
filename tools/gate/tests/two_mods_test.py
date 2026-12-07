"""two_mods_test.py: the main level's two-mod check (N-2045). The tests that load two or more mods are found by their
test.json; those the mods lane ran and passed are read from its log, the rest run again by name; a test that passed
nowhere, or a tree with no such test, fails the check. The main and final levels hold it, on Direct3D 12's mods lane."""
import json
import pathlib
import sys
import tempfile
import types

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import gate  # noqa: E402


def write_test(root, suite, name, mods):
    folder = root / suite / name
    folder.mkdir(parents=True)
    (folder / "test.json").write_text(json.dumps({"harness": 1, "name": name, "mods": mods}), encoding="utf-8")


def main():
    failures = []

    def check(ok, what):
        if not ok:
            failures.append(what)

    with tempfile.TemporaryDirectory() as tmp:
        t = pathlib.Path(tmp)
        root = t / "mods"
        write_test(root, "fs", "2311-two-mods", ["../mods/a", "../mods/b"])
        write_test(root, "fs", "2301-one-mod", ["../mods/a"])
        write_test(root, "time", "2204-rates-three", ["../mods/a", "../mods/b", "../mods/c"])
        write_test(root, "draw", "2404-no-mods", [])
        (root / "bad" / "9999-broken").mkdir(parents=True)
        (root / "bad" / "9999-broken" / "test.json").write_text("{", encoding="utf-8")
        names = gate.two_mod_tests(root)
        check(names == ["fs/2311-two-mods", "time/2204-rates-three"], "the tests with two or more mods: %s" % names)
        check(len(gate.two_mod_tests()) >= 10, "the tree has its two-mod tests (tests/mods)")

        work = t / "work"
        work.mkdir()
        g = types.SimpleNamespace(work=work)
        asked = []

        def runner(verdicts_given):
            def run_tests(g_, renderer, label, only):
                asked.append((renderer, label, list(only)))

                def fn(log):
                    pathlib.Path(log).write_text("".join("%-40s %-7s %-14s %s\n" % (n, renderer, verdicts_given.get(n, "fail"), "")
                                                         for n in only), encoding="utf-8")
                    return True, ""
                return fn
            return run_tests

        lane = work / "mods-d3d12.log"
        lane.write_text("fs/2311-two-mods                         d3d12   pass           \n"
                        "time/2204-rates-three                    d3d12   pass           \n", encoding="utf-8")
        asked.clear()
        ok, detail = gate.two_mods_check(g, "d3d12", root, runner({}))(work / "two-mods.log")
        check(ok and asked == [], "both passed in the mods lane: nothing runs again (%s, %s)" % (detail, asked))

        lane.write_text("fs/2311-two-mods                         d3d12   pass           \n", encoding="utf-8")
        asked.clear()
        ok, detail = gate.two_mods_check(g, "d3d12", root, runner({"time/2204-rates-three": "pass"}))(work / "two-mods.log")
        check(ok and asked == [("d3d12", "two-mods", ["time/2204-rates-three"])],
              "a test the lane did not run (a short set) runs here by name: %s %s" % (detail, asked))

        lane.write_text("fs/2311-two-mods                         d3d12   fail           x\n", encoding="utf-8")
        asked.clear()
        ok, detail = gate.two_mods_check(g, "d3d12", root, runner({"fs/2311-two-mods": "fail", "time/2204-rates-three": "pass"}))(
            work / "two-mods.log")
        check(not ok and "fs/2311-two-mods fail" in detail, "a test that fails again fails the check: %s" % detail)

        lane.unlink()
        ok, detail = gate.two_mods_check(g, "d3d12", root, runner({"fs/2311-two-mods": "pass"}))(work / "two-mods.log")
        check(not ok and "time/2204-rates-three fail" in detail, "no lane log: all run here, one fails: %s" % detail)

        empty = t / "empty"
        empty.mkdir()
        ok, detail = gate.two_mods_check(g, "d3d12", empty, runner({}))(work / "two-mods.log")
        check(not ok and "no test" in detail, "a tree with no two-mod test fails: %s" % detail)

    check(gate.TWO_MODS_LEVELS == ("main", "final") and gate.TWO_MODS_RENDERER == "d3d12", "main and final, Direct3D 12")
    planned = (pathlib.Path(gate.__file__).parent / "planned.tsv").read_text(encoding="utf-8")
    check("\ntwo-mods\t" not in planned, "two-mods is built: its planned.tsv line is gone")

    for f in failures:
        print("FAIL:", f)
    print("two_mods_test: %d failures" % len(failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
