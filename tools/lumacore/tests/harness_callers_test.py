"""harness_callers_test.py: a test file's "callers" (the heap census's live blocks by call stack, P-343), without the game.

python -X utf8 -I tools/lumacore/tests/harness_callers_test.py [--work <folder>]

- "callers": true with "memory" and "census" is read, and the plan's memory line ends in "callers" (harness.cpp reads
  `memory <s> census <s> callers`);
- without it, or false, the line has no "callers";
- "callers": true without "census", or a value that is not true or false, is refused.
Exit 0 when every case holds.
"""
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402


def read(work, name, extra):
    folder = work / name
    folder.mkdir()
    test = {"harness": 1, "name": name, "about": "callers", "steps": [{"at": 100, "end": True}], "expect": []}
    test.update(extra)
    (folder / "test.json").write_text(json.dumps(test), encoding="utf-8")
    return luma_test.read_test(folder)


def memory_line(test):
    return [line for line in luma_test.plan_text(test, "out").splitlines() if line.startswith("memory")]


def refused(work, name, extra):
    try:
        read(work, name, extra)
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

    lines = memory_line(read(work, "on", {"memory": 10, "census": 300, "callers": True}))
    check(lines == ["memory 10 census 300 callers"], "callers with a census: %r" % lines)
    lines = memory_line(read(work, "off", {"memory": 10, "census": 300, "callers": False}))
    check(lines == ["memory 10 census 300"], "callers false: %r" % lines)
    lines = memory_line(read(work, "none", {"memory": 10, "census": 300}))
    check(lines == ["memory 10 census 300"], "no callers: %r" % lines)
    check(refused(work, "no-census", {"memory": 10, "callers": True}), "callers without a census is refused")
    check(refused(work, "not-bool", {"memory": 10, "census": 300, "callers": 1}), "callers 1 is refused")
    if failed:
        print("FAIL " + "\n  ".join(failed))
        return 1
    print("harness callers: holds")
    return 0


if __name__ == "__main__":
    sys.exit(main())
