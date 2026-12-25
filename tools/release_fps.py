# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The ray tracing frame rate table of a release, filled from the final measures.

    python -X utf8 -I tools/release_fps.py blank [--root TREE]
    python -X utf8 -I tools/release_fps.py fill MEASURES.tsv [--root TREE]

MEASURES.tsv: a line `driver<TAB>NNN.NN`, then one line for each row of the table:
    preset<TAB>render resolution<TAB>upscaling<TAB>average FPS<TAB>1% low
with the first three written as the table writes them (High<TAB>1440p<TAB>DLSS Quality). Lines beginning with # are notes.

`blank` puts TBD into every figure of the release notes' table, which tools/release_check.ps1 refuses. `fill` puts the
figures and the driver into the release notes, website/content/pages/v2.json and website/v2/index.html and takes the
GOLD7-FPS-TBD mark away. It writes nothing unless every row is measured. It does not change the GPUs named for 60 FPS:
they are estimates made by hand, and it lists how far each row moved from the site's figures so they can be judged."""
import argparse
import json
import pathlib
import re
import sys

NOTES = ".github/release-notes/2.0.0.md"
PAGE = "website/content/pages/v2.json"
HTML = "website/v2/index.html"
MARK = "<!-- GOLD7-FPS-TBD -->\n\n"
ROWS = [("Ray tracing off", "2160p", "Off"), ("Medium", "1080p", "Off"), ("High", "1440p", "Off"),
        ("High", "1440p", "DLSS Quality"), ("High", "1080p", "DLSS Performance"), ("Ultra", "1440p", "DLSS Quality")]


class Refused(Exception):
    pass


def measures(text):
    driver, found = None, {}
    for number, line in enumerate(text.splitlines(), 1):
        if not line.strip() or line.startswith("#"):
            continue
        cells = [c.strip() for c in line.split("\t")]
        if cells[0] == "driver" and len(cells) == 2:
            if not re.fullmatch(r"\d{3}\.\d\d", cells[1]):
                raise Refused("line %d: not a driver version: %s" % (number, cells[1]))
            driver = cells[1]
            continue
        if len(cells) != 5 or tuple(cells[:3]) not in ROWS:
            raise Refused("line %d: not a row of the table: %s" % (number, line))
        if tuple(cells[:3]) in found:
            raise Refused("line %d: measured twice" % number)
        if not all(re.fullmatch(r"\d+(\.\d+)?", c) and float(c) >= 1 for c in cells[3:]):
            raise Refused("line %d: a figure that is no frame rate" % number)
        average, low = (int(float(c) + 0.5) for c in cells[3:])
        if low > average:
            raise Refused("line %d: the 1%% low is above the average" % number)
        found[tuple(cells[:3])] = (str(average), str(low))
    missing = [" / ".join(r) for r in ROWS if r not in found]
    if missing:
        raise Refused("not measured: %s" % "; ".join(missing))
    if not driver:
        raise Refused("no driver line")
    return driver, found


def once(pattern, repl, text, what):
    out, count = re.subn(pattern, repl, text, flags=re.M)
    if count != 1:
        raise Refused("%s: found %d times, not once" % (what, count))
    return out


def notes_rows(text, figures):
    for row in ROWS:
        head = "| %s | %s | %s |" % row
        text = once(r"^%s[^|\n]*\|[^|\n]*\|$" % re.escape(head), "%s %s | %s |" % ((head,) + figures[row]), text,
                    "%s, row %s" % (NOTES, " / ".join(row)))
    return text


def fill(root, source):
    driver, figures = measures(pathlib.Path(source).read_text(encoding="utf-8-sig"))
    read = lambda name: (root / name).read_text(encoding="utf-8")
    notes, page, html = notes_rows(read(NOTES), figures), read(PAGE), read(HTML)
    notes = once(r"NVIDIA driver \d{3}\.\d\d", "NVIDIA driver " + driver, notes, NOTES + ", driver")
    notes = notes.replace(MARK, "")
    moved = []
    for i, row in enumerate(ROWS, 1):
        for column, value in zip((3, 4), figures[row]):
            key = "cell_%d_%d" % (i, column)
            old = re.search(r'"%s": "(\d+)"' % key, page)
            if column == 3 and old:
                moved.append("%s: average %s -> %s" % (" / ".join(row), old.group(1), value))
            page = once(r'("%s": )"[^"]*"' % key, r'\g<1>"%s"' % value, page, "%s, %s" % (PAGE, key))
        cells = r'(<th scope="row">%s</th>\s*<td>%s</td>\s*<td>%s</td>\s*<td>)[^<]*(</td>\s*<td>)[^<]*(</td>)' % tuple(
            map(re.escape, row))
        html = once(cells, r"\g<1>%s\g<2>%s\g<3>" % figures[row], html, "%s, row %s" % (HTML, " / ".join(row)))
    json.loads(page)
    page = once(r"NVIDIA driver \d{3}\.\d\d", "NVIDIA driver " + driver, page, PAGE + ", driver")
    html = once(r"(NVIDIA\s+driver\s+)\d{3}\.\d\d", r"\g<1>" + driver, html, HTML + ", driver")  # the page's lines are wrapped anywhere
    for name, text in ((NOTES, notes), (PAGE, page), (HTML, html)):
        (root / name).write_text(text, encoding="utf-8", newline="\n")
    print("filled from %s, driver %s" % (source, driver))
    print("\n".join(moved))
    print("Check by hand: the GPUs named for 60 FPS, in the sentence under the notes' table and the site's last column.")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("what", choices=("blank", "fill"))
    parser.add_argument("measures", nargs="?")
    parser.add_argument("--root", default=str(pathlib.Path(__file__).resolve().parents[1]))
    args = parser.parse_args(argv)
    root = pathlib.Path(args.root)
    try:
        if args.what == "blank":
            path = root / NOTES
            path.write_text(notes_rows(path.read_text(encoding="utf-8"), {r: ("TBD", "TBD") for r in ROWS}),
                            encoding="utf-8", newline="\n")
        else:
            if not args.measures:
                raise Refused("fill needs the measures file")
            fill(root, args.measures)
    except (Refused, OSError) as error:
        print("release_fps: %s" % error)
        return 1
    return 0


if __name__ == "__main__":
    sys.exit(main())
