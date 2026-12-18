"""Builds public/fonts/NebulaDisplay.ttf and .woff2, the site's display face.

NebulaDisplay is a Modified Version of Mochiy Pop P One (SIL Open Font License 1.1, no Reserved
Font Name; https://github.com/fontdasu/Mochiypop). This script keeps its Latin letters, figures and
punctuation, and reshapes them:

- the Latin moved up onto the baseline (the source sets it about 75 units low, for Japanese text);
- capitals, lowercase, figures and the rest each narrowed and shortened by their own amount, the
  whole set at a size that suits the site's CSS, with a little more room after capitals;
- a shorter foot on L, so it sits close to the letter after it;
- tall straight stems bowed into a gentle curve, and every glyph a touch wider at the top;
- round dots on i and j in place of the square ones, set over the stem and lifted a little;
- each glyph tilted by a small angle, one way or the other, and some lifted or dropped by a few
  units, so a line reads lively rather than set;
- line metrics that keep headings and pills the height they were;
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
from fontTools.pens.recordingPen import DecomposingRecordingPen
from fontTools.pens.ttGlyphPen import TTGlyphPen
from fontTools.subset import Options, Subsetter
from fontTools.ttLib import TTFont

FAMILY = 'NebulaDisplay'
VERSION = '2.200'
COPYRIGHT = (
    'Copyright 2020 The MochiyPop Project Authors (https://github.com/fontdasu/Mochiypop). '
    'NebulaDisplay modifications copyright 2026 keepvaibin.'
)
LICENSE = (
    'This Font Software is licensed under the SIL Open Font License, Version 1.1. '
    'This license is available with a FAQ at: https://openfontlicense.org'
)
LICENSE_URL = 'https://openfontlicense.org'

BASELINE_SHIFT = 75  # source units the Latin sits below the baseline
EM_SCALE = 0.85  # the whole face; the source's Latin is large for its em
# Horizontal and vertical scale by kind of glyph, before EM_SCALE.
CAPITALS = (0.98, 0.99)
LOWERCASE = (0.94, 0.95)
FIGURES = (0.95, 0.97)
OTHER = (0.95, 0.95)
# Units added to each advance (at 1000 units per em): capitals get a little more room than the rest.
TRACKING_CAPITALS, TRACKING_OTHER = 2, 0
WORD_SPACE = 0.28  # of the em
# L's foot: source points right of L_FOOT_FROM move toward it by L_FOOT_SCALE, and its advance loses
# L_ADVANCE_TRIM source units.
L_FOOT_FROM, L_FOOT_SCALE, L_ADVANCE_TRIM = 260, 0.76, 95

# Stem bow: x moves by BOW * sin(pi * t), t running 0 at the baseline to 1 at the stem's top, so the
# middle of the stem curves and its ends stay put. Units after EM_SCALE.
BOW = {
    **dict.fromkeys('ilj', -24 * EM_SCALE),
    **dict.fromkeys('tILfhpdbk', -12 * EM_SCALE),
    **dict.fromkeys('EFHNPRBT', -8 * EM_SCALE),
}
TALL = set('ltfhdbk')  # lowercase whose stems reach the capitals' height
BOW_HEIGHT_TALL, BOW_HEIGHT_SHORT = 760, 560  # source units above the baseline, before the y scale
# Taper: horizontal scale 1 + TAPER * yn about the glyph's centre, yn = (y - TAPER_MID) / TAPER_SPAN.
TAPER, TAPER_MID, TAPER_SPAN = 0.022, 250 * EM_SCALE, 400 * EM_SCALE
# Round dots on i and j: radii as fractions of the square dot's scaled width and height.
DOT_RX, DOT_RY, DOT_LIFT = 0.54, 0.50, 16  # DOT_LIFT in source units
DOT_FLOOR = 450  # a contour wholly above this, in source units, is the dot

# Tilt in degrees, positive leaning left, 1.0 to 2.8 either way for the letters listed. The rest get
# an angle from their name, up to TILT_OTHER either way.
TILT_MAP = {
    'N': 1.6, 'E': -1.8, 'B': 1.2, 'U': -1.5, 'L': 1.6, 'A': -1.4,
    'G': -1.6, 'P': 1.4, 'S': -1.6, 'D': 1.2, 'M': -1.2, 'R': 1.5,
    'i': -2.8, 'l': -2.4, 'j': -2.2, 't': -1.8, 'f': -1.6,
    'r': 1.8, 'e': -1.5, 'a': 1.2, 'p': -1.4, 'h': 1.4, 'c': -1.6,
    's': 1.5, 'o': -1.2, 'm': 1.0, 'n': -1.2, 'g': 1.5, 'd': -1.3,
}
TILT_OTHER = 1.6
TILT_PIVOT_Y = 260 * EM_SCALE
# Baseline bounce in source units (3 to 6 either way), scaled by EM_SCALE.
HOP_MAP = {
    'N': -5, 'E': 6, 'B': -4, 'U': 5, 'L': -4, 'A': 4,
    'i': 5, 'r': -4, 'e': 5, 'a': -3, 'c': 4, 's': -3, 'o': 4, 'p': -3, 'h': 3, 'n': -3, 'f': 3,
}

# Line metrics: the same line height as before (ascent + descent + gap), split so the line box is
# centred on the capitals.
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


def base_letter(char):
    """The letter an accented letter is built on (é -> e), or the character itself."""
    if not char:
        return ''
    decomposed = unicodedata.normalize('NFD', char)
    return decomposed[0] if decomposed else char


def kind(char):
    category = unicodedata.category(char) if char else ''
    if category in ('Lu', 'Lt'):
        return CAPITALS, TRACKING_CAPITALS
    if category == 'Ll':
        return LOWERCASE, TRACKING_OTHER
    if category == 'Nd':
        return FIGURES, TRACKING_OTHER
    return OTHER, TRACKING_OTHER


def tilt(letter, name):
    """The glyph's angle in radians, the same on every run."""
    if letter in TILT_MAP:
        return math.radians(TILT_MAP[letter])
    value = int.from_bytes(hashlib.sha256(name.encode()).digest()[:2], 'big') / 65535
    return math.radians((value * 2 - 1) * TILT_OTHER)


def contours(recording):
    """A recorded outline split into its contours, each a list of (operator, points)."""
    out, current = [], []
    for op, args in recording.value:
        current.append((op, args))
        if op in ('closePath', 'endPath'):
            out.append(current)
            current = []
    return out


def points_of(contour):
    return [p for _, args in contour for p in args if p is not None]


def replay(contour, pen, point):
    for op, args in contour:
        if op in ('closePath', 'endPath'):
            getattr(pen, op)()
        else:
            getattr(pen, op)(*[None if p is None else point(*p) for p in args])


def round_dot(pen, cx, cy, rx, ry):
    """An oval as eight off-curve points, clockwise: TrueType puts its on-curve points between them."""
    t = math.tan(math.pi / 8)
    pen.qCurveTo(
        (cx + rx * t, cy + ry),
        (cx + rx, cy + ry * t),
        (cx + rx, cy - ry * t),
        (cx + rx * t, cy - ry),
        (cx - rx * t, cy - ry),
        (cx - rx, cy - ry * t),
        (cx - rx, cy + ry * t),
        (cx - rx * t, cy + ry),
        None,
    )
    pen.closePath()


def reshaper(char, name, advance):
    """The point function for one glyph, from source units to the font's, and its new advance."""
    letter = base_letter(char)
    (sx, sy), tracking = kind(char)
    sx, sy = sx * EM_SCALE, sy * EM_SCALE
    short_foot = char == 'L'
    if short_foot:
        advance -= L_ADVANCE_TRIM
    new_advance = max(round(advance * sx) + tracking, 0) if advance else 0
    centre = new_advance / 2
    angle = tilt(letter, name)
    cos, sin = math.cos(angle), math.sin(angle)
    hop = HOP_MAP.get(letter, 0) * EM_SCALE
    bow = BOW.get(letter, 0.0)
    bow_height = (BOW_HEIGHT_TALL if letter.isupper() or letter in TALL else BOW_HEIGHT_SHORT) * sy

    def point(x, y, bowed=True):
        if short_foot and x > L_FOOT_FROM:
            x = L_FOOT_FROM + (x - L_FOOT_FROM) * L_FOOT_SCALE
        y = (y + BASELINE_SHIFT) * sy
        x = (x - advance / 2) * sx + centre
        if bow and bowed:
            x += bow * math.sin(math.pi * min(max(y / bow_height, 0.0), 1.0))
        x = centre + (x - centre) * (1.0 + TAPER * (y - TAPER_MID) / TAPER_SPAN)
        dx, dy = x - centre, y - TILT_PIVOT_Y
        return (
            round(centre + dx * cos - dy * sin, 2),
            round(TILT_PIVOT_Y + dx * sin + dy * cos + hop, 2),
        )

    return point, new_advance, (sx, sy)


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
        char = reverse.get(name)
        point, new_advance, (sx, sy) = reshaper(char, name, advance)
        pen = TTGlyphPen(None)
        parts = contours(outlines[name])
        if char in ('i', 'j'):
            dots = [c for c in parts if min(p[1] for p in points_of(c)) > DOT_FLOOR]
            stems = [c for c in parts if c not in dots]
            # Centre the dot over the top of the stem, so the tilt carries both along one line.
            stem = points_of(stems[0])
            top = max(p[1] for p in stem)
            band = [p[0] for p in stem if p[1] >= top - 40]
            stem_x = (min(band) + max(band)) / 2
            for contour in stems:
                replay(contour, pen, point)
            for contour in dots:
                xs = [p[0] for p in points_of(contour)]
                ys = [p[1] for p in points_of(contour)]
                cx, cy = point(stem_x, (min(ys) + max(ys)) / 2 + DOT_LIFT, bowed=False)
                round_dot(pen, cx, cy, (max(xs) - min(xs)) * sx * DOT_RX, (max(ys) - min(ys)) * sy * DOT_RY)
        else:
            for contour in parts:
                replay(contour, pen, point)
        glyph = pen.glyph()
        glyph.recalcBounds(glyf)
        glyf[name] = glyph
        hmtx[name] = (new_advance, glyph.xMin if glyph.numberOfContours else 0)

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
