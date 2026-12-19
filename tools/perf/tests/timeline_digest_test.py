"""timeline_digest.py against files made here: every event the header names is known by its number, both format versions
read, a wait that never ended is named (what a hang was in), a slow frame is reported with what led to it, and a cut or
unknown file is refused."""
import pathlib
import re
import struct
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[3]
DIGEST = ROOT / "tools" / "perf" / "timeline_digest.py"
sys.path.insert(0, str(DIGEST.parent))
import timeline_digest  # noqa: E402

HZ = 1_000_000  # ticks a second: a tick is a microsecond


def made(folder, name, version, records, count=None):
    path = pathlib.Path(folder) / name
    head = b"NBTL0001" + struct.pack("<7Q", version, HZ, len(records) if count is None else count, len(records), 42, 0, 0)
    path.write_bytes(head + b"".join(struct.pack("<QQQIHH", *r, 1) for r in records))
    return path


def digest(path):
    run = subprocess.run([sys.executable, "-X", "utf8", "-I", str(DIGEST), str(path)], capture_output=True, text=True, encoding="utf-8")
    return run.returncode, run.stdout + run.stderr


def main():
    header = (ROOT / "runtime/include/galaxy/frame_timeline.h").read_text(encoding="utf-8")
    body = header.split("enum class Event", 1)[1].split("};", 1)[0]
    named = {int(n): name for name, n in re.findall(r"^\s*(\w+) = (\d+),", body, re.M)}
    assert len(named) >= 30 and named == timeline_digest.EVENTS, sorted(set(named.items()) ^ set(timeline_digest.EVENTS.items()))

    # (moment, a, b, thread, event): a render thread that presents, waits for the queue, then a gap of 1.5 s.
    play = [(1000, 1, 0, 7, 14), (1400, 1, 0, 7, 15), (2000, 3, 4, 9, 40), (2600, 0, 0, 9, 41), (3000, 0, 4096, 7, 44),
            (9000, 0, 0, 7, 45), (1_503_000, 1_502_000, 0, 7, 46)]
    with tempfile.TemporaryDirectory() as folder:
        code, text = digest(made(folder, "rolled.bin", 2, play))
        assert code == 0, text
        assert "render-queue ms n=1 mean=0.600" in text and "ring-made ms n=1 mean=6.000" in text, text
        assert "[timeline-slow] gap-ms=1502.0 last: " in text and "RingMakeEnd@-1494.0" in text, text
        assert "[timeline-open]" not in text, text
        # The watchdog's file: the history wait begun, never ended, 10 s before the last event.
        code, text = digest(made(folder, "hang.bin", 2, play[:2] + [(5000, 8, 0, 7, 42), (10_005_000, 0, 0, 9, 26)]))
        assert code == 0 and "[timeline-open] HistoryWaitBegin thread=7 for-ms=10000.000" in text, text
        code, text = digest(made(folder, "whole.bin", 1, play))
        assert code == 0, text
        code, text = digest(made(folder, "later.bin", 3, play))
        assert code != 0 and "format version 3" in text, text
        code, text = digest(made(folder, "cut.bin", 2, play, count=len(play) + 1))
        assert code != 0 and "cut short" in text, text
    print("timeline_digest_test.py: pass")


if __name__ == "__main__":
    main()
