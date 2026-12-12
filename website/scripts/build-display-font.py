"""Builds public/fonts/NebulaDisplay.ttf and .woff2, the site's display face.

NebulaDisplay is a Modified Version of Mochiy Pop P One (SIL Open Font License 1.1, no Reserved
Font Name; https://github.com/fontdasu/Mochiypop). This script keeps its Latin letters, figures and
punctuation, and reshapes them:

- the Latin moved up onto the baseline (the source sets it about 75 units low, for Japanese text);
- capitals, lowercase, figures and punctuation each narrowed and shortened by their own amount;
- stems flared a little toward the top and the foot, pinched just above the baseline;
- each glyph tilted by a small, fixed angle, so a line reads hand-cut rather than set;
- the whole face scaled so it sets at the size the site's CSS was laid out for;
- tighter spacing and word spaces, line metrics that keep headings and pills the height they were;
- Latin only (ASCII, Latin-1 and common punctuation), no hinting, new names.

Get the source once and run it from this folder (needs Python 3 with fonttools and brotli):

    curl -L -o MochiyPopPOne.ttf "https://raw.githubusercontent.com/google/fonts/main/ofl/mochiypoppone/MochiyPopPOne-Regular.ttf"
    python scripts/build-display-font.py MochiyPopPOne.ttf

The license that travels with the font is public/fonts/OFL-NebulaDisplay.txt.
"""

import hashlib
import math
import sys
import unicodedata
from pathlib import Path

from fontTools.pens.boundsPen import BoundsPen
from fontTools.pens.filterPen import FilterPen
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont

FAMILY = 'NebulaDisplay'
VERSION = '2.000'
COPYRIGHT = (
    'Copyright 2020 The MochiyPop Project Authors (https://github.com/fontdasu/Mochiypop). '
    'NebulaDisplay modifications copyright 2026 keepvaibin.'
)
LICENSE = (
    'This Font Software is licensed under the SIL Open Font License, Version 1.1. '
    'This license is available with a FAQ at: https://openfontlicense.org'
)
LICENSE_URL = 'https://openfontlicense.org'

BASELINE_SHIFT = 75  # units the source's Latin sits below the baseline
# Horizontal and vertical scale by kind of glyph.
CAPITALS = (0.90, 0.96)
LOWERCASE = (0.84, 0.96)
FIGURES = (0.87, 0.96)
PUNCTUATION = (0.86, 0.96)  # and every other glyph with an outline
# Stem flare: horizontal scale 1 + FLARE * (yn^2 - FLARE_PINCH), yn = (y - FLARE_MID) / FLARE_SPAN.
FLARE, FLARE_PINCH, FLARE_MID, FLARE_SPAN = 0.035, 0.35, 300.0, 350.0
TILT_DEGREES = 1.4  # the largest tilt any glyph gets, either way
TILT_PIVOT_Y = 290
# The source's Latin is large for its em: this sets the reshaped face at the size of the face it
# replaced, so the site's font sizes, wraps and pill heights stay as they were laid out.
EM_SCALE = 0.83
TRACKING = -4  # units per glyph, at 1000 units per em, after EM_SCALE
WORD_SPACE = 0.28  # of the em
# Line metrics: the same line height as before (ascent + descent + gap), split so the line box is
# centred on the capitals, as it was.
LINE_HEIGHT, LINE_GAP = 1.15, 0.033

UNICODES = (
    list(range(0x20, 0x7F))
    + list(range(0xA0, 0x100))
    + [0x152, 0x153, 0x160, 0x161, 0x178, 0x17D, 0x17E, 0x192]
    + [0x2C6, 0x2C7, 0x2D8, 0x2D9, 0x2DA, 0x2DB, 0x2DC, 0x2DD]
    + list(range(0x2010, 0x2028))
    + list(range(0x2030, 0x203B))
    + [0x2044, 0x20AC, 0x2116, 0x2122, 0x2212, 0x2219]
    + list(range(0x2190, 0x219A))
    + [0x25B2, 0x25B6, 0x25BC, 0x25C0]
)


def kind(char):
    category = unicodedata.category(char) if char else ''
    if category in ('Lu', 'Lt'):
        return CAPITALS
    if category == 'Ll':
        return LOWERCASE
    if category == 'Nd':
        return FIGURES
    return PUNCTUATION


def tilt(name):
    """A fixed angle from -TILT_DEGREES to TILT_DEGREES, the same on every run."""
    value = int.from_bytes(hashlib.sha256(name.encode()).digest()[:2], 'big') / 65535
    return math.radians((value * 2 - 1) * TILT_DEGREES)


class MapPen(FilterPen):
    """Passes every point, on or off the curve, through a function of (x, y)."""

    def __init__(self, out, point):
        super().__init__(out)
        self.point = point

    def _map(self, points):
        return [None if p is None else self.point(*p) for p in points]

    def moveTo(self, pt):
        self._outPen.moveTo(self.point(*pt))

    def lineTo(self, pt):
        self._outPen.lineTo(self.point(*pt))

    def curveTo(self, *points):
        self._outPen.curveTo(*self._map(points))

    def qCurveTo(self, *points):
        self._outPen.qCurveTo(*self._map(points))


def reshaper(advance, scale, angle, new_advance):
    """The point function for one glyph, in units before EM_SCALE."""
    sx, sy = scale
    centre = new_advance / 2
    cos, sin = math.cos(angle), math.sin(angle)

    def point(x, y):
        x = (x - advance / 2) * sx + centre
        y = (y + BASELINE_SHIFT) * sy
        yn = (y - FLARE_MID) / FLARE_SPAN
        x = centre + (x - centre) * (1.0 + FLARE * (yn * yn - FLARE_PINCH))
        dx, dy = x - centre, y - TILT_PIVOT_Y
        x, y = centre + dx * cos - dy * sin, TILT_PIVOT_Y + dx * sin + dy * cos
        return (round(x * EM_SCALE, 2), round(y * EM_SCALE, 2))

    return point


def reshape(font):
    glyf = font['glyf']
    hmtx = font['hmtx']
    glyph_set = font.getGlyphSet()
    reverse = {}
    for code, name in font.getBestCmap().items():
        reverse.setdefault(name, chr(code))

    # Draw every glyph flat first, so accented letters change with their base and accent together.
    outlines = {}
    for name in font.getGlyphOrder():
        pen = DecomposingRecordingPen(glyph_set)
        glyph_set[name].draw(pen)
        outlines[name] = pen

    for name in font.getGlyphOrder():
        advance, _ = hmtx[name]
        scale = kind(reverse.get(name))
        new_advance = max(advance * scale[0] + (TRACKING / EM_SCALE if advance else 0), 0)
        pen = TTGlyphPen(None)
        outlines[name].replay(MapPen(pen, reshaper(advance, scale, tilt(name), new_advance)))
        glyph = pen.glyph()
        glyph.recalcBounds(glyf)
        glyf[name] = glyph
        hmtx[name] = (round(new_advance * EM_SCALE), glyph.xMin if glyph.numberOfContours else 0)

    upm = font['head'].unitsPerEm
    for code in (0x20, 0xA0):
        name = font.getBestCmap().get(code)
        if name:
            hmtx[name] = (round(WORD_SPACE * upm), 0)


def bounds(font, char):
    glyph_set = font.getGlyphSet()
    pen = BoundsPen(glyph_set)
    glyph_set[font.getBestCmap()[ord(char)]].draw(pen)
    return pen.bounds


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
        9: 'keepvaibin, from Mochiy Pop P One by FONTDASU',
        11: 'https://nebula.keepvaibin.com/',
        13: LICENSE,
        14: LICENSE_URL,
    }
    for name_id, text in records.items():
        name.setName(text, name_id, 3, 1, 0x409)

    os2 = font['OS/2']
    os2.achVendID = 'NONE'
    os2.usWeightClass = 400
    os2.fsType = 0
    os2.fsSelection = (os2.fsSelection & ~0b1100001) | 0b1000000  # Regular, not bold/italic
    font['head'].macStyle = 0
    font['head'].fontRevision = float(VERSION)

    cap_bottom, cap_top = bounds(font, 'H')[1::2]
    os2.sCapHeight = round(cap_top)
    os2.sxHeight = round(bounds(font, 'x')[3])
    gap = round(LINE_GAP * upm)
    box = round(LINE_HEIGHT * upm) - gap
    ascent = round(box / 2 + (cap_bottom + cap_top) / 2)
    descent = box - ascent
    font['hhea'].ascent, font['hhea'].descent, font['hhea'].lineGap = ascent, -descent, gap
    os2.sTypoAscender, os2.sTypoDescender, os2.sTypoLineGap = ascent, -descent, gap
    os2.fsSelection |= 1 << 7  # use the typo metrics above
    # The Windows metrics clip drawing in some programs: cover every glyph.
    glyf = font['glyf']
    drawn = [glyf[n] for n in font.getGlyphOrder() if glyf[n].numberOfContours]
    os2.usWinAscent = max(ascent + gap, math.ceil(max(g.yMax for g in drawn)))
    os2.usWinDescent = max(descent, math.ceil(-min(g.yMin for g in drawn)))
    os2.recalcAvgCharWidth(font)
    os2.recalcUnicodeRanges(font)
    codes = sorted(font.getBestCmap())
    os2.usFirstCharIndex, os2.usLastCharIndex = codes[0], min(codes[-1], 0xFFFF)
    font['post'].formatType = 2.0


def main(source):
    font = TTFont(source)
    options = Options()
    options.layout_features = ['kern', 'liga', 'case', 'locl', 'ccmp']
    options.hinting = False
    options.name_IDs = ['*']
    options.notdef_outline = True
    options.glyph_names = True
    subsetter = Subsetter(options)
    subsetter.populate(unicodes=UNICODES)
    subsetter.subset(font)
    for table in ('vhea', 'vmtx', 'VORG', 'prep', 'fpgm', 'cvt ', 'gasp', 'DSIG', 'hdmx', 'LTSH', 'VDMX'):
        if table in font:
            del font[table]
    reshape(font)
    rename(font)
    out = Path(__file__).resolve().parent.parent / 'public' / 'fonts'
    font.flavor = None
    font.save(out / f'{FAMILY}.ttf')
    font.flavor = 'woff2'
    font.save(out / f'{FAMILY}.woff2')
    print(f'Wrote {out / FAMILY}.ttf and .woff2 ({len(font.getGlyphOrder())} glyphs)')


if __name__ == '__main__':
    if len(sys.argv) != 2:
        sys.exit('Usage: python scripts/build-display-font.py MochiyPopPOne.ttf')
    main(sys.argv[1])
