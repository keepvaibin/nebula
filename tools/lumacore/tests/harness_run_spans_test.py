"""harness_run_spans_test.py: run_spans.py splits a run's time as its log says, and leaves empty what the log does not.

python -X utf8 -I tools/lumacore/tests/harness_run_spans_test.py

A run folder is written with known times; no game runs. Exit 0 when every case holds.
"""
import json
import os
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent.parent))
import run_spans  # noqa: E402

LOG = """[    0.010] boot: main at 110 ms
[    0.060] boot: settings and mods at 160 ms
[boot] renderer window and display 50 ms (210 ms)
[boot] renderer streamline: device set 1500 ms (1710 ms)
[boot] renderer device and streamline 2000 ms (3710 ms)
[    4.010] boot: renderer started at 4110 ms
[    4.030] boot: first game frame at 4130 ms
[    6.030] extension: harness: frame 0 is game frame 20
[    8.030] host: the game ended
"""


def run_of(root, name, log, seconds):
    folder = root / name
    folder.mkdir()
    (folder / "plan.txt").write_text("")
    (folder / "run.log").write_text(log, encoding="utf-8")
    (folder / "result.json").write_text(json.dumps({"test": name, "renderer": "d3d12", "verdict": "pass", "frames": 120, "seconds": seconds}))
    at = folder.stat().st_ctime + 1.0
    os.utime(folder / "plan.txt", (at, at))
    os.utime(folder / "result.json", (at + seconds + 3.0,) * 2)
    return run_spans.spans_of(folder)


def main():
    failures = []

    def check(got, want, what):
        ok = got == want or (isinstance(want, float) and isinstance(got, (int, float)) and abs(got - want) < 0.005)
        print("%-7s %s%s" % ("holds" if ok else "FAILS", what, "" if ok else ": %r, not %r" % (got, want)))
        if not ok:
            failures.append(what)
    with tempfile.TemporaryDirectory() as t:
        whole = run_of(pathlib.Path(t), "whole", LOG, 8.63)
        for key, want in (("renderer", "d3d12"), ("main", 0.11), ("boot", 0.05), ("window", 0.05), ("device", 2.0), ("sl_device", 1.5), ("rest", 0.4),
                          ("frame", 0.02), ("zero", 2.0), ("steps", 2.0), ("exit", 0.5), ("place", 1.0), ("after", 3.0), ("total", 12.63)):
            check(whole.get(key), want, "%s is %s" % (key, want))
        parts = sum(whole[k] for k in run_spans.FIELDS if k not in ("game", "total", "place", "after"))
        check(parts, whole["game"], "the spans of the game add up to it")
        cut = run_of(pathlib.Path(t), "cut", "".join(LOG.splitlines(True)[:5]), 5.0)
        check(cut.get("zero"), None, "a run that never reached frame 0 has no such span")
        check(cut.get("steps"), None, "nor one of its steps")
    print("run_spans: holds" if not failures else "run_spans: FAILS")
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
