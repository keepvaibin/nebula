"""P-313's check: no hitch at a scene's start again (file 00 4.3: no hitch over one refresh at a scene's start).

    python -X utf8 -I tools/perf/restart_window.py RUN.LOG TIMELINE.bin

RUN.LOG is a real-time run's game log and TIMELINE.bin its --diagnostics timeline file (frame_timeline.h), from a run of
tests/pace/restart-120 (two falls in the Honeyhive: the play scene starts again twice). For each start of the play scene after
the first, it reads the two seconds before and after: the largest gap between two presents and the largest step's work (the
step minus its wait for the step clock). A restart passes when no gap reaches two refreshes (twice the run's median gap: one
refresh missed at most) and no step works 18 ms or more. Exit 0 when every restart passes, 1 when one fails, 2 when the run has
none to read.

The planted render-thread stutter (--diagnostics pace-fault: four refreshes once every 2 s) is refused: it gives gaps of 25 to
26 ms against a median of 8.34 at 120 Hz.
"""
import re
import statistics
import struct
import sys

GAME_FRAME, STEP_WAIT_BEGIN, STEP_WAIT_END, PRESENT_END = 26, 31, 32, 15
STEP_WORK_LIMIT_MS = 18.0
AROUND_S = 2.0


def read_timeline(path):
    """(ticks a second, records sorted by time); a record is (ticks, a, b, thread, event)."""
    data = open(path, "rb").read()
    if data[:8] != b"NBTL0001":
        raise SystemExit("restart_window: %s is not a timeline file" % path)
    freq, count = struct.unpack_from("<QQ", data, 16)
    count = min(count, (len(data) - 64) // 32)
    records = [struct.unpack_from("<QQQIH", data, 64 + 32 * i) for i in range(count)]
    records.sort()
    return freq, records


def main(argv):
    if len(argv) != 3:
        print(__doc__)
        return 2
    text = open(argv[1], encoding="utf-8", errors="replace").read()
    boot = re.search(r"\[\s*([0-9.]+)\] game: scene: \[initialize Scene: Boot\]", text)
    starts = [float(m.group(1)) for m in re.finditer(r"\[\s*([0-9.]+)\] game: scene: \[initialize Scene: Game\]", text)]
    freq, records = read_timeline(argv[2])
    frames = [r for r in records if r[4] == GAME_FRAME]
    presents = [r[0] for r in records if r[4] == PRESENT_END]
    if boot is None or len(starts) < 3 or not frames or len(presents) < 2:
        print("restart_window: no restart to read (the title's and the first play's scenes are the run's start)")
        return 2
    # The log's seconds against the timeline's ticks: the boot scene's start is the game's first frame.
    boot_s = float(boot.group(1))
    tick = lambda seconds: frames[0][0] + (seconds - boot_s) * freq
    gaps = [(b - a) * 1000.0 / freq for a, b in zip(presents, presents[1:])]
    median = statistics.median(gaps)
    waits, opened = [], None
    for r in records:
        if r[4] == STEP_WAIT_BEGIN:
            opened = r[0]
        elif r[4] == STEP_WAIT_END and opened is not None:
            waits.append((opened, r[0]))
            opened = None
    failed = False
    for seconds in starts[2:]:
        lo, hi = tick(seconds) - AROUND_S * freq, tick(seconds) + AROUND_S * freq
        gap = max(((b - a) * 1000.0 / freq for a, b in zip(presents, presents[1:]) if lo <= a <= hi), default=0.0)
        work = 0.0
        for f0, f1 in zip(frames, frames[1:]):
            if lo <= f0[0] <= hi:
                waited = sum(min(e, f1[0]) - max(b, f0[0]) for b, e in waits if b < f1[0] and e > f0[0])
                work = max(work, (f1[0] - f0[0] - waited) * 1000.0 / freq)
        ok = gap < 2.0 * median and work < STEP_WORK_LIMIT_MS
        failed = failed or not ok
        print("restart at %.3f s: largest present gap %.2f ms (a refresh %.2f ms), largest step work %.2f ms: %s"
              % (seconds, gap, median, work, "pass" if ok else "FAIL"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
