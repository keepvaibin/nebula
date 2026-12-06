"""harness_rises_test.py: the runner's rises_at_most check (a number a run writes again and again grew by at most VALUE),
without the game.

python -X utf8 -I tools/lumacore/tests/harness_rises_test.py [--work <folder>]

Judges run folders written here (facts.jsonl, as a run leaves it) with luma_test.evaluate:
- a flat series passes; a series grown past VALUE fails and the check's actual is the rise;
- the rise is the lowest of the last writes less the lowest of the first, each end a quarter of the writes and at least
  three: one peak at either end is not growth, nor a swing whose high fell on the last three of 40 writes; growth all
  through 40 writes still fails;
- `field` reads a member of each write's object (process.memory's private bytes);
- fewer than six writes fail the check (nothing to judge);
- the test file refuses rises_at_most in `after` and with `when`.
Exit 0 when every case holds.
"""
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402


def write_test(folder, expect, steps=None):
    folder.mkdir()
    (folder / "test.json").write_text(json.dumps({
        "harness": 1, "name": folder.name, "about": "rises_at_most",
        "steps": steps or [{"at": 100, "end": True}], "expect": expect}), encoding="utf-8")


def judge(work, name, expect, series):
    folder = work / name
    write_test(folder, expect)
    test = luma_test.read_test(folder)
    run = folder / "run"
    run.mkdir()
    lines = [json.dumps({"frame": 10 * i, "key": key, "value": value}) for i, (key, value) in enumerate(series)]
    lines.append(json.dumps({"frame": 100, "key": "harness.end", "value": {"frame": 100}}))
    (run / "facts.jsonl").write_text("\n".join(lines) + "\n", encoding="utf-8")
    (run / "run.log").write_text("host: started\n[loss] draws-no-material=0 draws-no-pipeline=0 textures-blank=0 "
                                 "sound-reads-missing=0\n", encoding="utf-8")
    _, _, checks, _ = luma_test.evaluate(test, "d3d12", run, {"code": 0, "seconds": 1.0, "mods": []})
    return [c for c in checks if "rises_at_most" in c["check"]]


def refused(work, name, expect):
    try:
        write_test(work / name, expect)
        luma_test.read_test(work / name)
    except luma_test.HarnessError:
        return True
    return False


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    rule = [{"fact": "mod.text-store.bytes", "rises_at_most": 100}]
    flat = [("mod.text-store.bytes", v) for v in (1000, 1010, 990, 1005, 1000, 995, 1008, 1001)]
    found = judge(work, "flat", rule, flat)
    check(len(found) == 1 and found[0]["result"] == "pass", "a flat series passes: %s" % found)

    grown = [("mod.text-store.bytes", 1000 + 50 * i) for i in range(8)]
    found = judge(work, "grown", rule, grown)
    check(len(found) == 1 and found[0]["result"] == "fail" and found[0]["actual"] == 250,
          "a series grown by 250 fails with its rise: %s" % found)

    peaks = [("mod.text-store.bytes", v) for v in (5000, 1000, 1000, 1000, 1000, 1000, 1000, 9000)]
    found = judge(work, "peaks", rule, peaks)
    check(len(found) == 1 and found[0]["result"] == "pass" and found[0]["actual"] == 0,
          "a peak at either end is not growth: %s" % found)

    # 40 writes swinging 1000 / 1030 in runs of four, low first and high last: the last three alone read a rise of 30;
    # each quarter (ten writes) holds a low, so the rise is 0.
    swing_rule = [{"fact": "mod.text-store.bytes", "rises_at_most": 20}]
    swing = [("mod.text-store.bytes", 1000 if (i // 4) % 2 == 0 else 1030) for i in range(40)]
    check(swing[-1][1] == 1030 and swing[0][1] == 1000, "the swing series ends high")
    found = judge(work, "swing", swing_rule, swing)
    check(len(found) == 1 and found[0]["result"] == "pass" and found[0]["actual"] == 0,
          "a swing ending high is not growth: %s" % found)

    # 40 writes growing 10 each (390 in all): the first quarter's lowest 1000, the last quarter's 1300.
    steady = [("mod.text-store.bytes", 1000 + 10 * i) for i in range(40)]
    found = judge(work, "steady", swing_rule, steady)
    check(len(found) == 1 and found[0]["result"] == "fail" and found[0]["actual"] == 300,
          "growth through 40 writes fails with three quarters of it: %s" % found)

    field_rule = [{"fact": "process.memory", "field": "private", "rises_at_most": 4096}]
    memory = [("process.memory", {"private": (1 << 20) * (1 + i // 3), "heap": 7}) for i in range(6)]
    found = judge(work, "field", field_rule, memory)
    check(len(found) == 1 and found[0]["result"] == "fail", "field reads the member (1 MB to 2 MB is a rise): %s" % found)

    few = [("mod.text-store.bytes", 1000)] * 5
    found = judge(work, "few", rule, few)
    check(len(found) == 1 and found[0]["result"] == "fail", "five writes are too few: %s" % found)

    check(refused(work, "with-when", [{"fact": "mod.text-store.bytes", "rises_at_most": 1, "when": "all"}]),
          "rises_at_most with when is refused")
    check(refused(work, "not-a-number", [{"fact": "mod.text-store.bytes", "rises_at_most": "lots"}]),
          "rises_at_most takes a number")
    try:
        write_test(work / "in-after", [], steps=[{"at": 10, "after": {"fact": "mod.text-store.bytes", "rises_at_most": 1}},
                                                 {"at": 100, "end": True}])
        luma_test.read_test(work / "in-after")
        check(False, "rises_at_most in after is refused")
    except luma_test.HarnessError:
        pass

    print("\n".join(failed) if failed else "harness rises_at_most: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
