"""Whether the settings menu's texts fit their places in all 14 languages, whole.

    python tools/settings_fit.py            the texts that would end in an ellipsis; exits 1 when there are any
    python tools/settings_fit.py --list     every text's place, scale and lines in the language that needs the most

NebulaSettingsMenu.cpp never narrows a text: one too long for its place is drawn a little smaller, then on two lines, and
only past that cut short (fitLine). This does the same with the widths of the font that draws it, the disc's message font
(tools/disc_font_metrics.json: each character's advance, as NebulaUi.cpp's text boxes scale it, and their spacing). Korean
and Chinese are drawn by the font of data that has the language, which no disc measured here has: their characters are
measured as the disc font's kanji are, a full-width cell each.
The host's texts (rows "S.*") are checked in the place they are for: a sentence under the list, the rest as a row's
name and as a setting's value between its arrows. The answers of every question, the page names, the footer's buttons, the
names beside a row's own buttons and the values after a slider are checked where they are drawn. The menu's measures, its
questions and its rows are read from its sources. Python alone: tools/verify/tier0_rules.py runs it.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
sys.path.insert(0, os.path.join(ROOT, "tools"))
import nebula_text  # noqa: E402
import disc_font_metrics  # noqa: E402

SCREEN = 810.0  # 16:9
LEAST = 480.0   # the window's own least width, a 4:3 screen at a large text size
PADS = re.compile(r"const (?:f32|float) (c\w+) = ([\d.]+)f;")
NO_START = set("、。，．・：；？！ー）」』】〕｝〉》…ぁぃぅぇぉっゃゅょァィゥェォッャュョ)]}!?,.:;%")
NO_END = set("（「『【〔｛〈《([{")


def constants():
    out = {}
    for name in ("include/Game/Screen/NebulaSettingsLayout.hpp", "src/Game/Screen/NebulaSettingsMenu.cpp",
                 "include/Game/Screen/NebulaUi.hpp", "include/Game/Screen/NebulaRowButtons.hpp"):
        with open(os.path.join(ROOT, "native", "petari", *name.split("/")), encoding="utf-8") as f:
            for match in PADS.finditer(f.read()):
                out.setdefault(match.group(1), float(match.group(2)))
    return out


class Face(disc_font_metrics.Font):
    def __init__(self):
        super().__init__()
        kanji = sorted(a for code, a in self.advances.items() if 0x4E00 <= code <= 0x9FFF)
        self.cell = (kanji[len(kanji) // 2] if kanji else self.em) / self.em * self.aspect + self.space

    def width(self, text):
        return sum(self.advance(c) if self.has(c) or not (unspaced(c) or 0xAC00 <= ord(c) < 0xD7B0) else self.cell for c in text)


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
    label = inner - k["cRowCardInset"] - k["cArrowWidth"] * 2.0 - k["cRowButtonGap"] * 2.0 - box - 16.0 - 12.0
    # A row without arrows: its value has up to 0.55 of what the name's start and the gap leave.
    shared = (inner - 16.0 - 16.0 - 24.0) * 0.55
    return {"name": (k["cTextSize"], label, row), "value": (k["cTextSize"], box - 6.0, row), "shared": (k["cTextSize"], shared, row),
            "line": (k["cFooterSize"], inner - 4.0, k["cStatusHeight"])}


# Short English texts that are only ever a line under the list or a message's part, never a row's name or value.
LINES = ("RESTART NOW? ", "THE ARCHIVE ", "CONVERT THIS MOD ", "SET IN THE SYSTEM ", "CLOSE WHAT ")


def sentence(english):
    return english.upper().startswith(LINES) or len(english) > 44 or english.rstrip(")").endswith((".", "?", "!")) or ". " in english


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


def source_of(*names):
    """The sources' text, their comments left out."""
    out = []
    for name in names:
        for path in sorted(glob.glob(os.path.join(ROOT, *name.split("/")))):
            if not path.endswith("_tests.cpp"):
                with open(path, encoding="utf-8") as f:
                    out.append(re.sub(r"//.*", "", f.read()))
    return "\n".join(out)


def questions():
    """The words of each question's answers, as cQuestions has them."""
    table = source_of("native/petari/src/Game/Screen/NebulaSettingsMenu.cpp").split("const Question cQuestions[] = {", 1)[1].split("\n    };", 1)[0]
    out = []
    for status, count, words in re.findall(r"\{NEBULA_SETTINGS_STATUS_(\w+),[^{}]*?(\d),\s*\{([^{}]*)\}", table):
        words = re.findall(r'"([^"]+)"', words)
        if len(words) != int(count):
            raise ValueError("cQuestions: %s has %s answers and %d words" % (status, count, len(words)))
        if words:
            out.append((status, words))
    return out


def notice_answers():
    """The words of an update notice's answers."""
    source = source_of("native/petari/src/Game/Screen/NebulaSettingsMenu.cpp")
    return re.findall(r'"([^"]+)"', re.search(r"cLauncherNotice\[\] = \{([^}]*)\}", source).group(1))


def button_rows():
    """The rows with buttons of their own that have a name: (name, the buttons' words)."""
    out = set()
    for name, words in re.findall(r'button_row\("([^"]+)",\s*\{([^{}]*)\}', source_of("runtime/src/ui/*.cpp")):
        # {held ? "A" : "B", "C"}: each button as the longest of its words (widest() below).
        out.add((name, tuple(tuple(w.lstrip("-") for w in re.findall(r'"([^"]+)"', part)) for part in words.split(","))))
    return sorted(out)


def page_names():
    table = re.search(r"kNativeSettingsTabNames\[\] = \{([^}]*)\}", source_of("runtime/src/ui/native_settings.cpp")).group(1)
    return re.findall(r'"([^"]+)"', table)


def check_buttons(k, rows, header, faces, region_of):
    """Everything drawn as a button: a word narrowed past cLeastScale, or a row that is wider than its window."""
    failed = 0
    size = k["cButtonSize"]
    key = size * 1.3 + k["cKeyGap"]  # a key's icon (fillKeyCap) and its gap

    def width(id, column, at):
        return faces[region_of[column]].width(re.sub(r"\{\d\}", "100", rows[id][at] or rows[id][1])) * size

    def say(what, screen, column, texts):
        print("%s (%s, a window %d wide): %s" % (what, column, screen, " / ".join(texts)))
        return 1

    def host(text):
        return nebula_text.host_id(text)
    for screen in (SCREEN - k["cMargin"] * 2.0, LEAST):
        window = min(screen, k["cMaxWidth"])
        inner = window - k["cPadX"] * 2.0
        for at, column in enumerate(header[1:], 1):
            # The answers along a question's foot (share, placeButton).
            for status, words in questions():
                room = k["cQuestionMargin"] * 2.0 + k["cButtonGap"] * (len(words) - 1)
                wide = [width(word, column, at) for word in words]
                needs = [k["cButtonHeight"] + key + word + 2.0 for word in wide]
                panel = window - k["cLicenseInset"] * 2.0
                if sum(needs) + room > panel:
                    narrow = (panel - room) / sum(needs)
                    if any((need * narrow - k["cButtonHeight"] - key) / word < k["cLeastScale"] for need, word in zip(needs, wide)):
                        failed += say("the answers of %s" % status, screen, column, [rows[word][at] or rows[word][1] for word in words])
            # An update notice's answers (cLauncherNotice), whole at the size of the others: its window is made for them.
            words = notice_answers()
            room = min(window, k["cNoticeWidth"]) - k["cQuestionMargin"] * 2.0 - k["cButtonGap"] * (len(words) - 1)
            if sum(k["cButtonHeight"] + width(word, column, at) + 2.0 for word in words) > room:
                failed += say("the answers of an update notice", screen, column, [rows[word][at] or rows[word][1] for word in words])
            # The page names: each beside an arrow at both ends.
            for name in page_names():
                if width(host(name), column, at) / size * k["cTabSize"] + k["cTabEnds"] + k["cTabArrow"] * 2.0 > inner:
                    failed += say("the page name %s" % name, screen, column, [rows[host(name)][at] or rows[host(name)][1]])
            # Apply and Back in the footer.
            if sum(max(110.0, key + width(word, column, at) + 44.0) for word in ("SettingsApply", "SettingsBack")) + k["cButtonGap"] > inner:
                failed += say("the footer's buttons", screen, column, [rows[word][at] for word in ("SettingsApply", "SettingsBack")])
            # A row's name before its own buttons (NebulaRowButtons).
            face = faces[region_of[column]]
            for name, buttons in button_rows():
                span = 0.0
                for words in buttons:
                    word = max(width(host(w), column, at) for w in words) / size * k["cRowButtonSize"]
                    span += (k["cGap"] if span > 0.0 else 0.0) + max(word + k["cPads"], k["cLeast"])
                room = inner - k["cRowCardInset"] - span - k["cLabelGap"] - 16.0
                text = rows[host(name)][at] or rows[host(name)][1]
                if room <= 0.0 or fit(face, text, k["cTextSize"], room, k["cRowLeast"] - k["cRowGap"], k) is None:
                    failed += say("the name of the row %s before its buttons" % name, screen, column, [text])
            # What a slider's end shows: a percentage, or off.
            for text in ("1000 %", rows["S.OFF"][at] or rows["S.OFF"][1]):
                if fit(face, text, k["cTextSize"], k["cSliderValue"], k["cRowLeast"] - k["cRowGap"], k) is None:
                    failed += say("a slider's value", screen, column, [text])
    return failed


def check(show=False):
    k = constants()
    k.setdefault("cRowButtonGap", 8.0)
    with open(nebula_text.TABLE, encoding="utf-8") as f:
        header = f.readline().rstrip("\r\n").split("\t")
    faces = {"disc": Face()}
    region_of = {column: "disc" for column in header[1:]}
    rows = {cells[0]: [nebula_text.unescape(cell) for cell in cells] for cells in nebula_text.table_rows()}
    failed = check_panel(k, rows, header, faces, region_of) + check_buttons(k, rows, header, faces, region_of)
    for cells in nebula_text.table_rows():
        if not cells[0].startswith("S."):
            continue
        english = nebula_text.unescape(cells[1])
        for screen, kinds in ((SCREEN - k["cMargin"] * 2.0, ("line",) if sentence(english) else ("name", "value")),
                              (LEAST, ("line",) if sentence(english) else ("name", "shared"))):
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
