# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""release_fps.py on copies of the tree's own notes and site pages: a whole measures file fills them, a faulty one
writes nothing, and the blanked table holds TBD in every figure."""
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import release_fps  # noqa: E402

GOOD = "driver\t621.47\n" + "".join("\t".join(r) + "\t%d.4\t%d\n" % (900 + i, 100 + i) for i, r in enumerate(release_fps.ROWS))
FILES = (release_fps.NOTES, release_fps.PAGE, release_fps.HTML)
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


with tempfile.TemporaryDirectory(prefix="release-fps-") as folder:
    root = pathlib.Path(folder)
    for name in FILES:
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_bytes((HERE.parent / name).read_bytes())
    source = root / "measures.tsv"
    before = [(root / n).read_bytes() for n in FILES]
    for what, text in (("a row short", GOOD.rsplit("\n", 2)[0] + "\n"), ("no driver", GOOD.split("\n", 1)[1]),
                       ("a low above the average", GOOD.replace("\t900.4\t100", "\t90\t100")),
                       ("a row not in the table", GOOD + "Low\t1080p\tOff\t50\t40\n"), ("an empty figure", GOOD.replace("900.4", ""))):
        source.write_text(text, encoding="utf-8")
        check(release_fps.main(["fill", str(source), "--root", folder]) == 1, "planted: %s is refused" % what)
        check([(root / n).read_bytes() for n in FILES] == before, "planted: %s writes nothing" % what)
    check(release_fps.main(["blank", "--root", folder]) == 0, "blank")
    notes = (root / release_fps.NOTES).read_text(encoding="utf-8")
    check(notes.count("| TBD | TBD |") == len(release_fps.ROWS), "every figure of the notes is TBD")
    source.write_text(GOOD, encoding="utf-8")
    check(release_fps.main(["fill", str(source), "--root", folder]) == 0, "a whole measures file fills the table")
    notes, page, html = ((root / n).read_text(encoding="utf-8") for n in FILES)
    check("TBD" not in notes and "| Ultra | 1440p | DLSS Quality | 905 | 105 |" in notes, "the notes hold the figures")
    check('"cell_6_3": "905"' in page and "<td>905</td>" in html, "the site holds the figures")
    check(all("NVIDIA driver 621.47" in " ".join(t.split()) for t in (notes, page, html)), "the driver is named")
if failures:
    print("release_fps_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_fps_test.py: passed")
