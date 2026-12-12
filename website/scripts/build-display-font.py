"""Builds public/fonts/NebulaDisplay.ttf and .woff2, the site's display face.

NebulaDisplay is a Modified Version of Shantell Sans (SIL Open Font License 1.1, no Reserved Font
Name; https://github.com/arrowtype/shantell-sans). This script takes the variable Shantell Sans
from Google Fonts, fixes it at one heavy, formal, unbounced instance, and reshapes that:

- lowercase and figures shorter and narrower, capitals a touch wider, tighter spacing and word spaces;
- each letter and figure tilted by a small, fixed angle, so a line reads hand-cut rather than set;
- shorter line metrics, so headings and pills keep the height they were laid out for;
- Latin only (ASCII, Latin-1, Latin Extended-A and common punctuation), no hinting, new names.

Get the source once and run it from this folder (needs Python 3 with fonttools and brotli):

    curl -L -o ShantellSans.ttf "https://raw.githubusercontent.com/google/fonts/main/ofl/shantellsans/ShantellSans%5BBNCE%2CINFM%2CSPAC%2Cwght%5D.ttf"
    python scripts/build-display-font.py ShantellSans.ttf

The license that travels with the font is public/fonts/OFL-NebulaDisplay.txt.
"""

import hashlib
import math
import sys
import unicodedata
from pathlib import Path

from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.transformPen import TransformPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont
from fontTools.varLib import instancer

FAMILY = 'NebulaDisplay'
VERSION = '1.000'
COPYRIGHT = (
    'Copyright 2022 The Shantell Sans Project Authors (https://github.com/arrowtype/shantell-sans). '
    'NebulaDisplay modifications copyright 2026 keepvaibin.'
)
LICENSE = (
    'This Font Software is licensed under the SIL Open Font License, Version 1.1. '
    'This license is available with a FAQ at: https://openfontlicense.org'
)
LICENSE_URL = 'https://openfontlicense.org'

INSTANCE = {'wght': 700, 'INFM': 0, 'BNCE': 0, 'SPAC': 0}
# Horizontal and vertical scale by kind of glyph; everything else keeps (1, 1).
CAPITALS = (1.04, 0.985)
LOWERCASE = (0.885, 0.915)
FIGURES = (0.94, 0.97)
TRACKING = -18  # units per glyph, at 1000 units per em
WORD_SPACE = 0.26  # of the em; the source's is wider, which loosens body text
TILT_DEGREES = 1.6  # the largest tilt any glyph gets, either way
# Line metrics, as fractions of the em.
ASCENT, DESCENT, LINE_GAP = 0.905, 0.212, 0.033

UNICODES = (
    list(range(0x20, 0x7F))
    + list(range(0xA0, 0x180))
    + [0x192, 0x2C6, 0x2C7, 0x2D8, 0x2D9, 0x2DA, 0x2DB, 0x2DC, 0x2DD]
    + list(range(0x2010, 0x2028))
    + list(range(0x2030, 0x203B))
    + [0x2044, 0x20AC, 0x2116, 0x2122, 0x2212, 0x2219]
    + list(range(0x2190, 0x219A))
    + [0x25B2, 0x25B6, 0x25BC, 0x25C0]
)


def kind(char):
    category = unicodedata.category(char)
    if category == 'Lu' or category == 'Lt':
        return CAPITALS
    if category == 'Ll':
        return LOWERCASE
    if category == 'Nd':
        return FIGURES
    return None


def tilt(name):
    """A fixed angle from -TILT_DEGREES to TILT_DEGREES, the same on every run."""
    value = int.from_bytes(hashlib.sha256(name.encode()).digest()[:2], 'big') / 65535
    return math.radians((value * 2 - 1) * TILT_DEGREES)


def reshape(font):
    glyf = font['glyf']
    hmtx = font['hmtx']
    glyph_set = font.getGlyphSet()
    reverse = {}
    for code, name in font.getBestCmap().items():
        reverse.setdefault(name, chr(code))

    # Draw every glyph flat first, so accented letters scale with their base and accent together.
    outlines = {}
    for name in font.getGlyphOrder():
        pen = DecomposingRecordingPen(glyph_set)
        glyph_set[name].draw(pen)
        outlines[name] = pen

    for name in font.getGlyphOrder():
        advance, _ = hmtx[name]
        char = reverse.get(name)
        scale = kind(char) if char else None
        sx, sy = scale or (1, 1)
        new_advance = round(advance * sx) + (TRACKING if advance else 0)
        new_advance = max(new_advance, 0)
        # Scale about the glyph's centre line, then tilt about the middle of its x-height.
        centre = advance / 2
        matrix = (sx, 0, 0, sy, new_advance / 2 - centre * sx, 0)
        if scale:
            angle = tilt(name)
            cos, sin = math.cos(angle), math.sin(angle)
            px, py = new_advance / 2, 260
            a, b, c, d, e, f = matrix
            # rotation about (px, py) applied after the scale
            ra, rb, rc, rd = cos, sin, -sin, cos
            re = px - ra * px - rc * py
            rf = py - rb * px - rd * py
            matrix = (
                ra * a + rc * b,
                rb * a + rd * b,
                ra * c + rc * d,
                rb * c + rd * d,
                ra * e + rc * f + re,
                rb * e + rd * f + rf,
            )
        pen = TTGlyphPen(None)
        outlines[name].replay(TransformPen(pen, matrix))
        glyph = pen.glyph()
        glyph.recalcBounds(glyf)
        glyf[name] = glyph
        lsb = glyph.xMin if glyph.numberOfContours else 0
        hmtx[name] = (new_advance, lsb)

    for name in ('space', 'uni00A0', 'nbspace'):
        if name in hmtx.metrics:
            hmtx[name] = (round(WORD_SPACE * font['head'].unitsPerEm), 0)

    # Kerning was made for the wider shapes: narrow it to match.
    squeeze = (CAPITALS[0] + LOWERCASE[0]) / 2
    for lookup in font['GPOS'].table.LookupList.Lookup:
        for subtable in lookup.SubTable:
            sub = subtable.ExtSubTable if lookup.LookupType == 9 else subtable
            if getattr(sub, 'LookupType', lookup.LookupType) != 2:
                continue
            records = []
            if sub.Format == 1:
                for pair_set in sub.PairSet:
                    records += [r.Value1 for r in pair_set.PairValueRecord]
            else:
                for class1 in sub.Class1Record:
                    records += [r.Value1 for r in class1.Class2Record]
            for value in records:
                if value is not None and getattr(value, 'XAdvance', None):
                    value.XAdvance = round(value.XAdvance * squeeze)


def rename(font):
    name = font['name']
    name.names = []
    upm = font['head'].unitsPerEm
    records = {
        0: COPYRIGHT,
        1: FAMILY,
        2: 'Regular',
        3: f'{VERSION};{FAMILY}-Regular',
        4: FAMILY,
        5: f'Version {VERSION}',
        6: f'{FAMILY}-Regular',
        9: 'keepvaibin, from Shantell Sans by Stephen Nixon, Anya Danilova and Shantell Martin',
        11: 'https://nebula.keepvaibin.com/',
        13: LICENSE,
        14: LICENSE_URL,
    }
    for name_id, text in records.items():
        name.setName(text, name_id, 3, 1, 0x409)
    os2 = font['OS/2']
    os2.achVendID = 'NONE'
    os2.usWeightClass = 400
    os2.fsSelection = (os2.fsSelection & ~0b1100001) | 0b1000000  # Regular, not bold/italic
    font['head'].macStyle = 0
    font['head'].fontRevision = float(VERSION)
    ascent, descent, gap = round(ASCENT * upm), round(DESCENT * upm), round(LINE_GAP * upm)
    font['hhea'].ascent, font['hhea'].descent, font['hhea'].lineGap = ascent, -descent, gap
    os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap = ascent, -descent, gap
    os2.usWinAscent, os2.usWinDescent = ascent + gap, descent
    os2.fsSelection |= 1 << 7  # use the typo metrics above
    post = font['post']
    post.formatType = 2.0


def main(source):
    font = instancer.instantiateVariableFont(TTFont(source), INSTANCE)
    for table in ('STAT', 'MVAR', 'HVAR', 'VVAR', 'vhea', 'vmtx', 'fvar', 'avar', 'gvar'):
        if table in font:
            del font[table]
    options = Options()
    options.layout_features = ['kern', 'liga', 'case', 'locl', 'ccmp']
    options.hinting = False
    options.name_IDs = ['*']
    options.notdef_outline = True
    options.glyph_names = True
    subsetter = Subsetter(options)
    subsetter.populate(unicodes=UNICODES)
    subsetter.subset(font)
    reshape(font)
    rename(font)
    for table in ('prep', 'fpgm', 'cvt ', 'gasp', 'DSIG', 'hdmx', 'LTSH', 'VDMX'):
        if table in font:
            del font[table]
    out = Path(__file__).resolve().parent.parent / 'public' / 'fonts'
    font.flavor = None
    font.save(out / f'{FAMILY}.ttf')
    font.flavor = 'woff2'
    font.save(out / f'{FAMILY}.woff2')
    print(f'Wrote {out / FAMILY}.ttf and .woff2 ({len(font.getGlyphOrder())} glyphs)')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('Usage: python scripts/build-display-font.py ShantellSans.ttf')
    main(sys.argv[1])
