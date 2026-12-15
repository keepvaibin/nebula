"""harness_scaled_box_test.py: a colour box names pixels of the test's window, whatever the screen's scale.

python -X utf8 -I tools/lumacore/tests/harness_scaled_box_test.py [--work <folder>]

Judges run folders written here with luma_test.evaluate, for a test of a 1280x720 window that checks one box:
- the picture at the window's size, and at 150% and 200% of it: the box is found at the same place;
- the colour a box off that place: the check fails at every size;
- a picture of another shape: the box is taken as it is.
Exit 0 when every case holds.
"""
import json
import pathlib
import struct
import sys
import tempfile
import zlib

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

BOX = [1025, 550, 20, 20]
COLOUR = (203, 107, 227)


def write_png(path, width, height, box):
    """A green picture with `box` in COLOUR."""
    x, y, w, h = box
    plain = b"\0" + bytes((20, 180, 20)) * width
    marked = b"\0" + bytes((20, 180, 20)) * x + bytes(COLOUR) * w + bytes((20, 180, 20)) * (width - x - w)
    raw = b"".join(marked if y <= row < y + h else plain for row in range(height))

    def chunk(kind, data):
        return struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))

    path.write_bytes(b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) +
                     chunk(b"IDAT", zlib.compress(raw, 1)) + chunk(b"IEND", b""))


def judge(work, name, width, height, box):
    folder = work / name
    folder.mkdir()
    (folder / "test.json").write_text(json.dumps({
        "harness": 1, "name": name, "about": "a box", "bare": True,
        "steps": [{"at": 4, "picture": "counters"}, {"at": 10, "end": True}],
        "expect": [{"picture": "counters", "box": BOX, "mean_rgb": list(COLOUR), "within": 25}]}), encoding="utf-8")
    test = luma_test.read_test(folder)
    run = folder / "run"
    (run / "pictures").mkdir(parents=True)
    write_png(run / "pictures" / "counters.png", width, height, box)
    (run / "run.log").write_text("host: started\n", encoding="utf-8")
    (run / "facts.jsonl").write_text(json.dumps({"frame": 10, "key": "harness.end", "value": {"frame": 10}}) + "\n",
                                     encoding="utf-8")
    _, _, checks, _ = luma_test.evaluate(test, "vulkan", run, {"code": 0, "seconds": 1.0, "mods": []})
    return [c["result"] for c in checks if c["check"].startswith("picture counters box")]


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(result, wanted, what):
        if result != [wanted]:
            failed.append("%s: %s, not %s" % (what, result, wanted))

    for percent in (100, 150, 200):
        size = (1280 * percent // 100, 720 * percent // 100)
        there = [round(v * percent / 100) for v in BOX]
        check(judge(work, "at-%d" % percent, *size, there), "pass", "the box at %d%%" % percent)
        off = [there[0] - 3 * there[2], there[1], there[2], there[3]]
        check(judge(work, "off-%d" % percent, *size, off), "fail", "the colour beside the box at %d%%" % percent)
    check(judge(work, "taller", 1280, 800, BOX), "pass", "another shape, the box as it is")

    print("\n".join(failed) if failed else "harness scaled box: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
