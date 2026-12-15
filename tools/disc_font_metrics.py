"""The disc's message font, as Nebula's own text is drawn with it: which characters it has and how wide each is.

    python tools/disc_font_metrics.py --write FONT [FONT...]   measures the fonts and writes tools/disc_font_metrics.json
    python tools/disc_font_metrics.py --check                  exits 1 when a text the game draws has a character the font
                                                               lacks (it would draw as the font's alternate, '?')

Nebula ships no font of its own: the game's text and Nebula's (settings, benchmark, achievements, messages) are drawn with
the fonts of the player's disc (Game/System/GameSystemFontHolder.cpp). A FONT is a disc's LayoutData/Font.arc, its
messagefont26.brfnt, or the folder `lumalink extract` writes Font.arc to (the store's cooked NFNT). Every release measured
(RMGE01, RMGP01, RMGJ01) has the same message font: the Latin letters, the kana and 874 kanji. --write refuses fonts that
differ. The file keeps numbers only (each character's code and advance), so the checks need no disc.

Korean and Chinese are drawn only with data that has the language, by its release's or a language pack's font
(galaxy::text_language_drawn): their columns are not checked against this font, and --check says so.
"""
import json
import os
import pathlib
import re
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools"))
import nebula_text  # noqa: E402

METRICS = ROOT / "tools" / "disc_font_metrics.json"
UI = ROOT / "native" / "petari" / "include" / "Game" / "Screen" / "NebulaUi.hpp"
MESSAGE_FONT = "messagefont26.brfnt"
# The columns drawn with every release's message font; the others need the language's own data (text_language_drawn).
DRAWN = ["UsEnglish", "EuEnglish", "UsFrench", "EuFrench", "UsSpanish", "EuSpanish", "EuGerman", "EuItalian", "EuDutch",
         "UsPortuguese", "JpJapanese"]
OWN_SCRIPT = ["KrKorean", "CnSimpChinese", "TwTradChinese"]
# The LANGUAGE row shows each language it offers by its own name (runtime_settings.h kTextLanguages).
NAMES = "English (US) English (UK) Deutsch Français (France) Français (Canada) Español (España) " \
        "Español (Latinoamérica) Italiano Nederlands Português 日本語"


def brfnt_widths(font):
    """A BRFNT's (font width, height, ascent, {code: advance})."""
    def be(at, n=4):
        return int.from_bytes(font[at:at + n], "big")
    codes = {}
    widths = {}
    head = None
    at = be(0x0C, 2)
    for _ in range(be(0x0E, 2)):
        kind, size = font[at:at + 4], be(at + 4)
        if kind == b"FINF":
            # type, linefeed, alternate, default widths (3), encoding, three offsets, then height, width, ascent
            head = (font[at + 29], font[at + 28], font[at + 30])  # width, height, ascent
        elif kind == b"CWDH":
            first, last = be(at + 8, 2), be(at + 10, 2)
            for i in range(last - first + 1):
                widths[first + i] = struct.unpack_from(">b", font, at + 16 + 3 * i + 2)[0]
        elif kind == b"CMAP":
            first, last, method, info = be(at + 8, 2), be(at + 10, 2), be(at + 12, 2), at + 20
            if method == 0:
                for c in range(first, last + 1):
                    codes[c] = be(info, 2) + c - first
            elif method == 1:
                for c in range(first, last + 1):
                    if be(info + 2 * (c - first), 2) != 0xFFFF:
                        codes[c] = be(info + 2 * (c - first), 2)
            else:
                for k in range(be(info, 2)):
                    codes[be(info + 2 + 4 * k, 2)] = be(info + 4 + 4 * k, 2)
        if size == 0:
            break
        at += size
    if head is None:
        raise ValueError("no FINF: not a BRFNT")
    return head[0], head[1], head[2], {c: widths[g] for c, g in codes.items() if g in widths}


def nfnt_widths(font):
    """The store's cooked font's (Game/Ui/FontResourceFormat.hpp FontFile, little-endian) width, height, ascent, advances."""
    height, width, ascent = struct.unpack_from("<HHH", font, 0x12)
    glyph_count, range_count, ranges, code_glyphs, glyphs = struct.unpack_from("<IIIII", font, 0x3C)
    out = {}
    for r in range(range_count):
        first, last, entry = struct.unpack_from("<III", font, ranges + 12 * r)
        for c in range(first, last + 1):
            g = struct.unpack_from("<I", font, code_glyphs + 4 * (entry + c - first))[0]
            if g != 0xFFFFFFFF and g < glyph_count:
                out[c] = struct.unpack_from("<h", font, glyphs + 12 * g + 10)[0]
    return width, height, ascent, out


def measure(path):
    path = pathlib.Path(path)
    if path.is_dir():
        data = (path / MESSAGE_FONT).read_bytes()
    else:
        data = path.read_bytes()
        if data[:4] in (b"Yaz0", b"RARC"):
            data = nebula_text.archive_files(nebula_text.yaz0(data))[MESSAGE_FONT]
    if data[:4] == b"RFNT":
        return brfnt_widths(data)
    if data[:4] == b"NFNT":
        return nfnt_widths(data)
    raise ValueError("%s: no message font (RFNT or NFNT)" % path)


def write(paths):
    measured = [(p, measure(p)) for p in paths]
    first = measured[0][1]
    for path, other in measured[1:]:
        if other != first:
            print("%s: another message font than %s's; the file holds one font" % (path, measured[0][0]))
            return 1
    width, height, ascent, advances = first
    runs = []
    for code in sorted(advances):
        if runs and runs[-1][1] == code - 1 and runs[-1][2] == advances[code]:
            runs[-1][1] = code
        else:
            runs.append([code, code, advances[code]])
    out = {"font": MESSAGE_FONT, "width": width, "height": height, "ascent": ascent,
           "advances": runs}
    text = json.dumps(out, separators=(",", ":"))
    # One run to a line, so a change reads as one.
    text = text.replace("[[", "[\n[").replace("],[", "],\n[").replace("]]}", "]\n]}") + "\n"
    METRICS.write_bytes(text.encode("utf-8"))
    print("disc_font_metrics.py: %d characters in %d runs, from %s" % (len(advances), len(runs), ", ".join(map(str, paths))))
    return 0


def ui_constants():
    text = UI.read_text(encoding="utf-8")
    aspect = re.search(r"cFontAspect = ([\d.]+)f / ([\d.]+)f;", text)
    space = re.search(r"cCharSpace = ([\d.]+)f;", text)
    return float(aspect.group(1)) / float(aspect.group(2)), float(space.group(1))


class Font:
    """The message font as Nebula's text boxes draw it (NebulaUi.cpp setTextSize): a character's advance in the text's size."""

    def __init__(self):
        data = json.loads(METRICS.read_text(encoding="utf-8"))
        self.em = data["width"]  # the font's width: a text box's size across is this many of its pixels
        self.advances = {code: advance for first, last, advance in data["advances"] for code in range(first, last + 1)}
        for code in nebula_text.AS_SPACE:  # drawn as the space (ResFontBase.cpp GetGlyphIndex)
            self.advances.setdefault(code, self.advances.get(0x20, 0))
        self.aspect, self.space = ui_constants()
        self.alternate = self.advances.get(ord("?"), self.em)

    def has(self, ch):
        return ord(ch) in self.advances

    def advance(self, ch):
        return self.advances.get(ord(ch), self.alternate) / self.em * self.aspect + self.space

    def text_width(self, text):
        return sum(self.advance(c) for c in text)


def gaps(font):
    """Each drawn cell's characters the font lacks: 'ID COLUMN: U+XXXX ...'."""
    with open(nebula_text.TABLE, encoding="utf-8") as table:
        header = table.readline().rstrip("\r\n").split("\t")
    out = []
    for cells in nebula_text.table_rows():
        if cells[0].startswith(("L.", "C.")):  # Setup's and the crash dialog's: the system's fonts draw them
            continue
        for name, cell in zip(header[1:], cells[1:]):
            if name not in DRAWN:
                continue
            text = re.sub(r"\{[^}]*\}", "", nebula_text.unescape(cell))
            lacking = sorted({ch for ch in text if ord(ch) >= 0x20 and not font.has(ch)})
            if lacking:
                out.append("%s %s: %s" % (cells[0], name, " ".join("U+%04X %s" % (ord(ch), ch) for ch in lacking)))
    lacking = sorted({ch for ch in NAMES if not font.has(ch)})
    if lacking:
        out.append("the LANGUAGE row's names: %s" % " ".join("U+%04X" % ord(ch) for ch in lacking))
    return out


def check():
    if not METRICS.is_file():
        print("disc_font_metrics.py: %s is not there: --write it from a disc's Font.arc" % METRICS.relative_to(ROOT))
        return 1
    found = gaps(Font())
    for line in found:
        print(line)
    if found:
        print("disc_font_metrics.py: %d cells have a character the disc's message font lacks" % len(found))
        return 1
    print("disc_font_metrics.py: every character of the %d columns the disc's font draws is in it (%s are drawn by the "
          "language's own data)" % (len(DRAWN), ", ".join(OWN_SCRIPT)))
    return 0


def main(argv):
    if len(argv) > 2 and argv[1] == "--write":
        return write(argv[2:])
    if argv[1:] == ["--check"]:
        return check()
    print(__doc__)
    return 2


if __name__ == "__main__":
    sys.exit(main(sys.argv))
