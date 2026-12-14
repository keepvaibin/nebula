"""Whether the settings menu's texts fit their places in all 14 languages, whole.

    python tools/settings_fit.py            the texts that would end in an ellipsis; exits 1 when there are any
    python tools/settings_fit.py --list     every text's place, scale and lines in the language that needs the most

NebulaSettingsMenu.cpp never narrows a text: one too long for its place is drawn a little smaller, then on two lines, and
only past that cut short (fitLine). This does the same with the widths of Nebula's own fonts, the letters' advances times
WIDE: no wider than the game's font, which OutlineFont.cpp fits them into ("Display mode" measures 0.74 of its em there).
The host's texts (rows "S.*") are checked in the place they are for: a sentence under the list, the rest as a row's
name and as a setting's value between its arrows. The menu's measures are read from its sources.
"""
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import nebula_text  # noqa: E402
from nebula_text_fonts import COLUMNS, FOLDER  # noqa: E402

WIDE = 0.78
SCREEN = 810.0  # 16:9
LEAST = 480.0   # the window's own least width, a 4:3 screen at a large text size
PADS = re.compile(r"const f32 (c\w+) = ([\d.]+)f;")
NO_START = set("、。，．・：；？！ー）」』】〕｝〉》…ぁぃぅぇぉっゃゅょァィゥェォッャュョ)]}!?,.:;%")
NO_END = set("（「『【〔｛〈《([{")


def constants():
    out = {}
    for name in ("include/Game/Screen/NebulaSettingsLayout.hpp", "src/Game/Screen/NebulaSettingsMenu.cpp",
                 "include/Game/Screen/NebulaUi.hpp"):
        with open(os.path.join(ROOT, "native", "petari", *name.split("/")), encoding="utf-8") as f:
            for match in PADS.finditer(f.read()):
                out.setdefault(match.group(1), float(match.group(2)))
    return out


class Face:
    def __init__(self, region):
        from fontTools.ttLib import TTFont
        font = TTFont(str(FOLDER / ("NebulaText-%s.ttf" % region)))
        em = font["head"].unitsPerEm
        metrics = font["hmtx"]
        self.advance = {code: metrics[glyph][0] / em * WIDE for code, glyph in font.getBestCmap().items()}

    def width(self, text):
        return sum(self.advance.get(ord(c), WIDE) for c in text)


def unspaced(c):
    c = ord(c)
    return 0x2E80 <= c < 0xAC00 or 0xF900 <= c < 0xFB00 or 0xFE30 <= c < 0xFE50 or 0xFF00 <= c < 0xFFF0


def lines(face, text, limit):
    """breakLines: how many lines, and the widest."""
    out = []
    for part in text.split("\n"):
        start = last = 0
        for i in range(len(part) + 1):
            end = i == len(part)
            between = (not end and i > start and part[i] != " " and part[i - 1] != " " and
                       (unspaced(part[i]) or unspaced(part[i - 1])) and part[i] not in NO_START and part[i - 1] not in NO_END)
            if not end and part[i] != " " and not between:
                continue
            if face.width(part[start:i]) > limit and last > start:
                out.append(part[start:last])
                start = last + (1 if part[last] == " " else 0)
            last = i
        out.append(part[start:])
    return len(out), max(face.width(line) for line in out)


def fit(face, text, size, room, high, k):
    """fitLine: (scale, lines), or None when it would be cut short."""
    whole = face.width(text) * size
    if whole * k["cOneLine"] <= room and "\n" not in text:
        return (1.0 if whole <= room else room / whole), 1
    two = size * (2.0 + k["cLineSpace"])
    scale = k["cTwoLines"] if two * k["cTwoLines"] <= high else high / two
    if scale < k["cLeastScale"]:
        least = k["cLeastScale"]
        return (room / whole, 1) if whole * least <= room else None
    while True:
        count, widest = lines(face, text, room / (size * scale))
        if count <= 2 and widest * size * scale <= room + 0.25:
            return scale, count
        if scale <= k["cLeastScale"]:
            return None
        scale = max(scale * 0.94, k["cLeastScale"])


def places(k, screen):
    """A row's name beside arrows, a value between them, and the line under the list: (size, room, height)."""
    inner = min(screen, k["cMaxWidth"]) - k["cMargin"] * 0.0 - k["cPadX"] * 2.0
    box = min(max(inner * 0.3, k["cValueMin"]), k["cValueMax"])
    row = k["cRowLeast"] - k["cRowGap"]
    label = inner - 6.0 - k["cArrowWidth"] * 2.0 - k["cRowButtonGap"] * 2.0 - box - 16.0 - 12.0
    return {"name": (k["cTextSize"], label, row), "value": (k["cTextSize"], box - 6.0, row),
            "line": (k["cFooterSize"], inner - 4.0, k["cStatusHeight"])}


def sentence(english):
    return len(english) > 44 or english.rstrip(")").endswith((".", "?", "!")) or ". " in english


# The benchmark's run panel (NebulaBenchmarkScreen): each word of its graph and the room it has, drawn no smaller than
# cLeastScale of its size.
PANEL_LISTS = ("S.PROCESSOR", "S.GRAPHICS_CARD")
PANEL_PARTS = ("S.GAME_THREAD", "S.RENDER_THREAD", "S.AUDIO", "S.SCENE", "S.RAY_TRACING", "S.PICTURE_EFFECTS", "S.SCREEN_OUTPUT")


def check_panel(k, rows, header, faces, region_of):
    size = k["cRunSmallSize"]
    room = (k["cRunWidth"] - k["cRunPad"] * 2.0 - k["cRunListGap"]) * 0.5
    failed = 0
    for name in PANEL_LISTS + PANEL_PARTS:
        for i, column in enumerate(header[1:], 1):
            text = rows[name][i]
            if not text:
                continue
            face = faces[region_of[column]]
            time = face.width(re.sub(r"\{\d\}", "88.8", rows["S.#_MS"][i] or rows["S.#_MS"][1]))
            place = room if name in PANEL_LISTS else room - time * size - k["cRunKeyGap"]
            if face.width(text) * size * k["cLeastScale"] > place:
                print("%s (%s, the benchmark's panel): %s" % (name, column, text))
                failed += 1
    return failed


def check(show=False):
    k = constants()
    k.setdefault("cRowButtonGap", 8.0)
    faces = {region: Face(region) for region in COLUMNS}
    region_of = {column: region for region, columns in COLUMNS.items() for column in columns}
    with open(nebula_text.TABLE, encoding="utf-8") as f:
        header = f.readline().rstrip("\r\n").split("\t")
    rows = {cells[0]: [nebula_text.unescape(cell) for cell in cells] for cells in nebula_text.table_rows()}
    failed = check_panel(k, rows, header, faces, region_of)
    for cells in nebula_text.table_rows():
        if not cells[0].startswith("S."):
            continue
        english = nebula_text.unescape(cells[1])
        for screen, kinds in ((SCREEN - k["cMargin"] * 2.0, ("line",) if sentence(english) else ("name", "value")),
                              (LEAST, ("line",) if sentence(english) else ("name",))):
            where = places(k, screen)
            for kind in kinds:
                worst = None
                for column, cell in zip(header[1:], cells[1:]):
                    if not cell:
                        continue
                    text = re.sub(r"\{\d\}", "100", nebula_text.unescape(cell))
                    size, room, high = where[kind]
                    got = fit(faces[region_of[column]], text, size, room, high, k)
                    if got is None:
                        print("%s (%s, %s of a window %d wide): %s" % (cells[0], column, kind, screen, text))
                        failed += 1
                    elif worst is None or got[0] < worst[0]:
                        worst = (got[0], got[1], column, text)
                if show and worst is not None and worst[1] > 1:
                    print("%-5s %4d  %.2f  %d lines  %s: %s" % (kind, screen, worst[0], worst[1], worst[2], worst[3]))
    return failed


if __name__ == "__main__":
    if hasattr(sys.stdout, "reconfigure"):
        sys.stdout.reconfigure(encoding="utf-8")
    sys.exit(1 if check("--list" in sys.argv) else 0)
