"""Makes the fonts of Nebula's own text, "Nebula Text", from Resource Han Rounded 0.990 (SIL Open Font License 1.1).

    python tools/nebula_text_fonts.py <folder of the archives>   writes assets/fonts/nebula-text/NebulaText-*.ttf
    python tools/nebula_text_fonts.py --check                    exits 1 when a font lacks a character it must hold

The four archives are the ones SOURCES names (https://github.com/CyanoHao/Resource-Han-Rounded/releases/tag/v0.990), each
checked against its SHA-256 and opened with 7-Zip. Each font keeps the glyphs of its region for
  - every character of the languages of localization/NebulaText.tsv it draws, and the languages' own names;
  - the region's common characters, for what mods and players write: JIS level 1, KS X 1001's Hangul, GB 2312 level 1,
    Big5 level 1, with kana and Western letters in all four.
Nothing else is changed but the names: the licence reserves "Source", and a changed font takes a name of its own.

Needs fontTools (MIT), a tool of the release: no part of it is shipped.
"""
import hashlib
import os
import pathlib
import subprocess
import sys
import tempfile

ROOT = pathlib.Path(__file__).resolve().parents[1]
FOLDER = ROOT / "assets" / "fonts" / "nebula-text"
TABLE = ROOT / "localization" / "NebulaText.tsv"
WEIGHT = "Medium"
SOURCES = {
    "JP": "488d35ad77996504434fa5500f9fb84f6d0a6d1ae49e9b944a1ebfc016896d49",
    "KR": "e609a97c76c7529484667d70199c6db74460ebe66fcc9bb3a09e65032d62b8ec",
    "CN": "e7005f7b4a7a0b8352d32c4a1358ff47564eb73be7fdb2db00d9f792755e9dc7",
    "TW": "44cdea2dad5947b45f674a10e25d0a44845dd4d832531fb1b9774a691189bc36",
}
# The columns each font draws. The Western ones look the same in all four; the Japanese font has them.
COLUMNS = {
    "JP": ["UsEnglish", "EuEnglish", "UsFrench", "EuFrench", "UsSpanish", "EuSpanish", "EuGerman", "EuItalian", "EuDutch",
           "UsPortuguese", "JpJapanese"],
    "KR": ["KrKorean"],
    "CN": ["CnSimpChinese"],
    "TW": ["TwTradChinese"],
}
# What the language row shows whatever the language is, and the characters the menu draws beside its texts.
NAMES = "English Français Español Deutsch Italiano Nederlands Português 日本語 한국어 简体中文 繁體中文"
ALWAYS = (NAMES +
          "…–—‘’“”«»‹›•·×÷°±−≤≥≈½¼¾←→↑↓■□▲△▼▽◀▶◆◇○●★☆♪✓✗€£¥©®™\u00a0\u202f")


def double_byte(codec, first, last, cells):
    """The characters of a double-byte set's rows `first` to `last`."""
    out = set()
    for row in range(first, last + 1):
        for cell in cells:
            try:
                out.add(bytes((row, cell)).decode(codec))
            except UnicodeDecodeError:
                pass
    return out


def region_set(region):
    """The region's common characters."""
    cells = range(0xA1, 0xFF)
    if region == "JP":
        return double_byte("euc_jp", 0xB0, 0xCF, cells)
    if region == "KR":
        return double_byte("euc_kr", 0xB0, 0xC8, cells)
    if region == "CN":
        return double_byte("gb2312", 0xB0, 0xD7, cells)
    return double_byte("big5", 0xA4, 0xC6, [*range(0x40, 0x7F), *cells]) - double_byte("big5", 0xC6, 0xC6, range(0x7F, 0xFF))


def shared():
    """What every font holds: Western letters and marks, kana, full-width forms and CJK punctuation."""
    spans = [(0x20, 0x7E), (0xA0, 0x17F), (0x2010, 0x2027), (0x2030, 0x203A), (0x3000, 0x3015), (0x3041, 0x3096),
             (0x3099, 0x30FF), (0xFF01, 0xFF5E)]
    return {chr(code) for first, last in spans for code in range(first, last + 1)} | set(ALWAYS)


def texts(region):
    """The characters of the table's cells this font draws, with English for a cell left empty."""
    rows = [line.rstrip("\r\n").split("\t") for line in TABLE.read_text(encoding="utf-8").splitlines() if line.strip()]
    columns = [rows[0].index(name) for name in COLUMNS[region]] + [1]
    out = set()
    for row in rows[1:]:
        for column in columns:
            if column < len(row):
                out |= set(row[column].replace("\\n", ""))
    return {c for c in out if ord(c) >= 0x20}


def must(region):
    """What --check asks of a font: the table's characters and the languages' names. What the source font has no glyph for
    among the rest is left out and drawn by nothing better."""
    return texts(region) | set(NAMES)


def font_of(region):
    return FOLDER / ("NebulaText-%s.ttf" % region)


def lend(font, characters, sources):
    """Gives `font` the glyphs of the characters of the languages' names it has none for (the Korean name in the Japanese
    font), from the first of the other regions' fonts that has it. All are one design on one em."""
    from fontTools.pens.recordingPen import DecomposingRecordingPen
    from fontTools.pens.ttGlyphPen import TTGlyphPen
    from fontTools.ttLib import TTFont
    for c in sorted(characters):
        for source in sources:
            donor = TTFont(source, lazy=True)
            name = donor.getBestCmap().get(ord(c))
            if name is None:
                continue
            outline = DecomposingRecordingPen(donor.getGlyphSet())
            donor.getGlyphSet()[name].draw(outline)
            pen = TTGlyphPen(None)
            outline.replay(pen)
            new = "uni%04X" % ord(c)
            font.setGlyphOrder(font.getGlyphOrder() + [new])
            font["glyf"].glyphs[new] = pen.glyph()
            font["glyf"].glyphOrder = font.getGlyphOrder()
            font["hmtx"].metrics[new] = donor["hmtx"].metrics[name]
            for table in font["cmap"].tables:
                if table.isUnicode():
                    table.cmap[ord(c)] = new
            break


def cut(source, region, output, others):
    from fontTools import subset
    from fontTools.ttLib import TTFont
    font = TTFont(source, recalcTimestamp=False)
    options = subset.Options()
    options.layout_features = ["kern"]
    options.hinting = False
    options.notdef_outline = True
    options.name_IDs = []
    options.drop_tables += ["BASE", "GSUB", "GDEF", "GlyphOrder", "vhea", "vmtx", "VORG"]
    cutter = subset.Subsetter(options)
    cutter.populate(unicodes=[ord(c) for c in shared() | texts(region) | region_set(region)])
    cutter.subset(font)
    lend(font, {c for c in NAMES if ord(c) not in font.getBestCmap()}, others)
    copyright_line = ("Copyright (c) 2018-2019 Cyano Hao. Portions (c) 2014, 2015, 2018 Adobe (http://www.adobe.com/). "
                      "Modifications copyright (c) 2026 keepvaibin.")
    family = "Nebula Text %s" % region
    names = {0: copyright_line, 1: family, 2: "Regular", 3: "%s 0.990-1" % family, 4: family, 5: "Version 0.990",
             6: "NebulaText-%s" % region,
             10: "Reduced from Resource Han Rounded %s %s 0.990 (https://github.com/CyanoHao/Resource-Han-Rounded)." % (region, WEIGHT),
             13: "This Font Software is licensed under the SIL Open Font License, Version 1.1.",
             14: "https://openfontlicense.org"}
    font["name"].names = []
    for number, text in names.items():
        font["name"].setName(text, number, 3, 1, 0x409)
    font.save(output)


def make(folder):
    seven = "C:/Program Files/7-Zip/7z.exe" if os.name == "nt" else "7z"
    FOLDER.mkdir(parents=True, exist_ok=True)
    with tempfile.TemporaryDirectory() as temp:
        sources = {}
        for region, wanted in SOURCES.items():
            archive = pathlib.Path(folder) / ("RHR-%s-0.990.7z" % region)
            found = hashlib.sha256(archive.read_bytes()).hexdigest()
            if found != wanted:
                sys.exit("%s is not the release's: %s" % (archive, found))
            name = "ResourceHanRounded%s-%s.ttf" % (region, WEIGHT)
            subprocess.run([seven, "e", "-y", "-o" + temp, str(archive), name, "-r"], check=True, stdout=subprocess.DEVNULL)
            sources[region] = pathlib.Path(temp) / name
        for region, source in sources.items():
            cut(source, region, font_of(region), [other for name, other in sources.items() if name != region])
            print("%s: %d bytes" % (font_of(region).name, font_of(region).stat().st_size))


def glyphs_of(path):
    """The characters a TrueType font has a glyph for, each with the glyph's number (its 'cmap' tables of format 4 and 12), and
    the function that gives a glyph's advance in ems ('hmtx', 'head'): needs no fontTools."""
    data = path.read_bytes()

    def be(at, size=2):
        return int.from_bytes(data[at:at + size], "big")
    tables = {data[12 + 16 * i:16 + 16 * i]: be(20 + 16 * i, 4) for i in range(be(4))}
    cmap = tables[b"cmap"]
    em, wide, advances = be(tables[b"head"] + 18), be(tables[b"hhea"] + 34), tables[b"hmtx"]
    codes = {}
    for i in range(be(cmap + 2)):
        at = cmap + be(cmap + 8 + 8 * i, 4)
        if be(at) == 12:
            for k in range(be(at + 12, 4)):
                first, last, glyph = (be(at + 16 + 12 * k + 4 * part, 4) for part in range(3))
                codes.update((code, glyph + code - first) for code in range(first, last + 1))
        elif be(at) == 4:
            count = be(at + 6) // 2
            for k in range(count):
                last, first = be(at + 14 + 2 * k), be(at + 16 + 2 * count + 2 * k)
                delta, offset_at = be(at + 16 + 4 * count + 2 * k), at + 16 + 6 * count + 2 * k
                for code in range(first, last + 1):
                    glyph = code + delta if be(offset_at) == 0 else \
                        be(offset_at + be(offset_at) + 2 * (code - first)) and be(offset_at + be(offset_at) + 2 * (code - first)) + delta
                    if glyph & 0xFFFF and code != 0xFFFF:
                        codes.setdefault(code, glyph & 0xFFFF)
    return codes, lambda glyph: be(advances + 4 * min(glyph, wide - 1)) / em


def codes_of(path):
    return set(glyphs_of(path)[0])


def missing():
    """What each font lacks of what it must hold: (region, characters); a font that is not there lacks all."""
    out = []
    for region in SOURCES:
        path = font_of(region)
        codes = codes_of(path) if path.exists() else set()
        lacks = sorted(c for c in must(region) if ord(c) not in codes)
        if lacks:
            out.append((region, "".join(lacks)))
    return out


def check():
    lacks = missing()
    for region, characters in lacks:
        print("NebulaText-%s.ttf has no glyph for %d characters: %s" % (region, len(characters), characters[:80]))
    if not lacks:
        print("nebula_text_fonts.py: every character of the 14 languages is in its font")
    return 1 if lacks else 0


def main():
    if sys.argv[1:] == ["--check"]:
        return check()
    if len(sys.argv) != 2 or sys.argv[1].startswith("-"):
        print(__doc__)
        return 2
    make(sys.argv[1])
    return check()


if __name__ == "__main__":
    sys.exit(main())
