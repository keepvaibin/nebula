"""Builds the game's table of Nebula's own text from localization/NebulaText.tsv.

    python tools/nebula_text.py            writes native/petari/src/Game/System/NebulaTextTable.inc
    python tools/nebula_text.py --check    exits 1 when the .inc does not match the table, a text has no row, or a
                                           cell does not read as its column's language (nebula_text_languages.py)
    python tools/nebula_text.py --fonts    exits 1 when a text the game draws has a character the disc's message font lacks
                                           (disc_font_metrics.py --check, from the font's measures kept in the tree)
    python tools/nebula_text.py --fonts <LayoutData/Font.arc, or the folder lumalink extract writes>
                                           exits 1 when a game row of a disc's language has a character the disc's
                                           message font lacks (it would draw as the font's alternate, '?')
    python tools/nebula_text.py --fonts COLUMN[,COLUMN...]=FONT ...
                                           the same for each font with the languages the game draws with it

The table: UTF-8, tab-separated, one row per string id, one column per language folder (the header names them). An
empty cell uses the language's fallback (NebulaText.cpp). In a cell, \\n is a line break and \\\\ a backslash. "L." rows
are Setup's (installer/native/text.cpp, which finds any row by its English cell): the game's
table leaves them out. "C." rows are the crash dialog's, written to runtime/src/crash_text_table.inc for the host.
"Validator." rows are the mod validator's (crates/luma-validate, which reads this file at build and checks their named
places): the game's table leaves them out too, so a game with no mod carries none of them. The font check keeps them,
since the Mods screen draws them.
"""
import glob
import importlib.util
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TABLE = os.path.join(ROOT, 'localization', 'NebulaText.tsv')
OUTPUT = os.path.join(ROOT, 'native', 'petari', 'src', 'Game', 'System', 'NebulaTextTable.inc')
CRASH_OUTPUT = os.path.join(ROOT, 'runtime', 'src', 'crash_text_table.inc')
HOST_TEXT = ['runtime/src/ui/settings_*_page.cpp', 'runtime/src/ui/settings_model.cpp', 'runtime/src/render/host_window_win32.cpp',
             'runtime/src/ui/native_settings.cpp', 'runtime/src/mod_import.cpp', 'runtime/src/mod_fetch.cpp', 'runtime/src/mods.cpp', 'runtime/src/luma.cpp',
             'runtime/src/mod_plugins.cpp', 'runtime/include/galaxy/mod_load_sentence.h', 'runtime/include/galaxy/picked_files.h', 'runtime/src/mii_formats.cpp',
             'runtime/src/mii_import.cpp', 'runtime/src/ui/benchmark_menu.cpp', 'platform/sdl/host_window_sdl.cpp',
             'platform/apple/host_window_apple.mm', 'runtime/src/mod_check.cpp', 'runtime/include/galaxy/ui/*.h',
             'runtime/include/galaxy/ui/*.inc', 'runtime/src/render/post_process_settings.cpp']
# Why anti-aliasing does not run, handed to the GRAPHICS and the SYSTEM page as a word: set_reason and fail in each renderer's post-process.
REASON_TEXT = ['runtime/src/render/post_process*.cpp', 'runtime/src/render/*/post_process*', 'runtime/src/render/renderer_d3d12.cpp',
               'runtime/src/render/*/renderer_*']
REASON = re.compile(r'(?:\bset_reason\s*\(\s*status_\.\w+\s*,|\bfail(?:_self_test)?\s*\((?:[^";{}]*,)?|\bskip_reason\.size\(\)\s*,)([^;{}]*)\)\s*;')
INSTALLER_TEXT = 'installer/native/*.cpp'
# Capitals the menu does not show as text: pad names, a disc id, the home overlay and the DLSS footer the game replaces.
HOST_NOT_SHOWN = {'SSAO', 'GTAO', 'SB4', 'SB5', '(BLUETOOTH)', '(BT)', '-OPTIONS', 'AIS', 'OL', 'LB/RB', 'RMGE01', 'S ARE', 'SHARE+OPTIONS',
                  'VIEW+MENU OR MINUS+PLUS', 'DLSS READY', 'DLSS WAS NOT INSTALLED', 'DOWNLOAD NVIDIA DLSS (',
                  'INSTALLING NVIDIA DLSS...', 'RESTART NOW? ENTER/Y YES  ESC/B LATER', 'HOME MENU', 'NO', 'YES',
                  'RESET?', 'RETURN TO GAME',
                  # an answer shown unavailable ('-' marks it; the APPLY row is its text)
                  '-APPLY',
                  # pieces joined at run time whose whole texts have rows: "INPUT: AUTO (<device>)", "THE GAME RUNS AT 60. INTERPOLATION ..."
                  'INPUT: AUTO (', '. INTERPOLATION ADDS FRAMES BETWEEN',
                  # heads of joined texts and their words: "NOT RUNNING (INIT FAILED)", "OFF (...)", "SMAA PASS"
                  'NOT RUNNING (', 'OFF (', 'POST-PROCESS: OFF (', 'PASS', 'FAIL',
                  # the mods: unavailable buttons, hex digits, the game's id, the head of "ON (1 OF 2)"
                  '-ABOUT', '-DETAILS', '-PICK', '-REMOVE', '-BLOCK', '0123456789ABCDEF', 'RMG', 'ON (',
                  # HDR CALIBRATION's button while the picture is not HDR (the CALIBRATE row is its text)
                  '-CALIBRATE',
                  # Switch OST overlay path prefix in mods.cpp (not user-facing text)
                  '/OST/'}


def unescape(cell):
    out = []
    i = 0
    while i < len(cell):
        c = cell[i]
        if c == '\\' and i + 1 < len(cell):
            nxt = cell[i + 1]
            if nxt == 'n':
                out.append('\n')
            elif nxt == '\\':
                out.append('\\')
            else:
                raise ValueError('unknown escape \\%s in %r' % (nxt, cell))
            i += 2
            continue
        out.append(c)
        i += 1
    return ''.join(out)


def c_wide(text):
    parts = []
    for ch in text:
        code = ord(ch)
        if ch == '\n':
            parts.append('\\n')
        elif ch in '"\\':
            parts.append('\\' + ch)
        elif 0x20 <= code < 0x7F:
            parts.append(ch)
        elif code <= 0xFFFF:
            parts.append('\\u%04X' % code)
        else:
            raise ValueError('outside the 16-bit range: %r' % ch)
    return 'u"' + ''.join(parts) + '"'


def generate():
    with open(TABLE, encoding='utf-8') as f:
        lines = [line.rstrip('\n').rstrip('\r') for line in f if line.strip()]
    header = lines[0].split('\t')
    if header[0] != 'id':
        raise ValueError('the first column must be "id"')
    languages = header[1:]
    rows = []
    seen = set()
    for number, line in enumerate(lines[1:], start=2):
        cells = line.split('\t')
        if len(cells) > len(header):
            raise ValueError('line %d: %d cells, the header has %d' % (number, len(cells), len(header)))
        cells += [''] * (len(header) - len(cells))
        key = cells[0]
        if not key or key in seen:
            raise ValueError('line %d: missing or repeated id %r' % (number, key))
        # An id is one word (a line break inside a cell starts a line that looks like a row).
        if any(c.isspace() or c in '"\\' for c in key):
            raise ValueError('line %d: id %r has a space, a quote or a backslash' % (number, key))
        seen.add(key)
        rows.append((key, [unescape(c) for c in cells[1:]]))
    out = ['// Generated by tools/nebula_text.py from localization/NebulaText.tsv: edit the table and run the script.',
           '// clang-format off',
           'const s32 cNebulaTextLanguageNum = %d;' % len(languages),
           'struct NebulaTextRow {',
           '    const char* mId;',
           '    const char16_t* mText[cNebulaTextLanguageNum];  // null: the language\'s fallback',
           '};',
           'const char* const cNebulaTextLanguages[cNebulaTextLanguageNum] = {',
           '    ' + ', '.join('"%s"' % name for name in languages) + ',',
           '};',
           '// In byte order of their ids: NebulaText.cpp finds a row by binary search (strcmp).',
           'const NebulaTextRow cNebulaTextRows[] = {']
    for key, texts in sorted(rows, key=lambda row: row[0].encode('utf-8')):
        if key.startswith(NOT_THE_GAMES):
            continue
        out.append('    {"%s",' % key)
        out.append('     {' + ', '.join(c_wide(t) if t else 'nullptr' for t in texts) + '}},')
    out.append('};')
    out.append('// clang-format on')
    return '\n'.join(out) + '\n'


def c_narrow(text):
    """The text as a C string in plain UTF-8 (the host compiles with /utf-8): quotes, backslashes and controls escaped."""
    out = []
    for ch in text:
        if ch in '"\\':
            out.append('\\' + ch)
        elif ch == '\n':
            out.append('\\n')
        elif ord(ch) < 0x20 or ord(ch) == 0x7F:
            out.append('\\%03o' % ord(ch))
        else:
            out.append(ch)
    return '"' + ''.join(out) + '"'


def generate_crash():
    with open(TABLE, encoding='utf-8') as f:
        lines = [line.rstrip('\r\n').split('\t') for line in f if line.strip()]
    languages = lines[0][1:]
    out = ['// Generated by tools/nebula_text.py from localization/NebulaText.tsv: edit the table and run the script.',
           '// clang-format off',
           'constexpr const char* kLanguages[] = {' + ', '.join('"%s"' % name for name in languages) + '};',
           'constexpr const char* kRows[][%d] = {' % len(languages)]
    for row in lines[1:]:
        if row[0].startswith('C.'):
            cells = [unescape(c) for c in row[1:]] + [''] * (len(languages) - len(row) + 1)
            out.append('    {' + ', '.join(c_narrow(c) for c in cells) + '},')
    out.append('};')
    out.append('// clang-format on')
    return '\n'.join(out) + '\n'


def table_rows():
    with open(TABLE, encoding='utf-8') as f:
        return [line.rstrip('\r\n').split('\t') for line in f if line.strip()][1:]


def host_id(text):
    """NebulaSettingsMenu.cpp lookUp: a host text's id."""
    out = 'S.'
    i = 0
    while i < len(text):
        if text[i] not in '0123456789':
            out += '_' if text[i] == ' ' else text[i]
            i += 1
            continue
        while i < len(text) and (text[i] in '0123456789' or (text[i] == '.' and text[i + 1:i + 2].isdigit())):
            i += 1
        out += '#'
    return out


def host_missing(text, ids):
    """NebulaSettingsMenu.cpp translate: the pieces of a host text with no row."""
    if not text or host_id(text) in ids:
        return []
    at = text.rfind(' (') if text.endswith(')') else -1
    if at >= 0:
        return host_missing(text[:at].rstrip(' '), ids) + host_missing(text[at + 2:-1], ids)
    for separator in ('. ', ': ', ', '):
        at = text.find(separator)
        if at >= 0:
            return host_missing(text[:at].rstrip(' '), ids) + host_missing(text[at + 2:], ids)
    return [text]


# A name handed to an environment call is a variable's name, never a text the menu shows (P-369: LUMA_HARNESS_PLAN).
ENVIRONMENT_CALL = re.compile(r'\b((?:std::)?(?:getenv|_wgetenv|secure_getenv|setenv|unsetenv|_putenv|_wputenv|_dupenv_s|'
                              r'GetEnvironmentVariable[AW]?|SetEnvironmentVariable[AW]?)\s*\()\s*L?"(?:[^"\\\n]|\\.)*"')
# A line written to the log (stderr) is the team's, in English: its words and arguments are no text the menu shows.
LOG_LINE = re.compile(r'\b(?:std::)?fprintf\s*\(\s*stderr\s*,(?:[^;"]|"(?:[^"\\\n]|\\.)*")*;')
# A text a string is searched for or compared with is the data's, never shown (host_window_sdl.cpp: "/SDL(").
COMPARED = re.compile(r'\b((?:std::)?(?:strstr|strcmp|strncmp)\s*\([^;"]*?,\s*)"(?:[^"\\\n]|\\.)*"')


def host_literals(root=ROOT, patterns=None):
    """The capitals the host hands the menu, as the sources spell them. Pieces joined at run time (a space at an end) and
    %s cannot be checked, and a name inside an environment call, a log line or a comparison is no text."""
    for pattern in HOST_TEXT if patterns is None else patterns:
        for path in glob.glob(os.path.join(root, pattern)):
            if path.endswith('_tests.cpp'):
                continue
            with open(path, encoding='utf-8') as f:
                source = re.sub(r'//.*', '', f.read())
            source = re.sub(r'"\s*\n\s*"', '', source)  # adjacent literals are one text
            source = ENVIRONMENT_CALL.sub(r'\1', source)
            source = LOG_LINE.sub('', source)
            source = COMPARED.sub(r'\1', source)
            for match in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', source):
                text = match.group(1)
                if text.startswith(' (') and text.endswith(')'):
                    text = text[2:-1]
                if '%s' in text or text in HOST_NOT_SHOWN or text != text.strip():
                    continue
                if not re.search('[A-Z]{2}', text) or re.search('[a-z\\\\]', re.sub('%[a-z.0-9]+', '', text)):
                    continue
                yield re.sub('%%', '%', re.sub('%[.0-9]*[a-z]+', '0', text))


# Pieces joined at run time that are no text of the menu: a fallback for a mod's words the table has (Mods.*), the
# log's copy of the Controls rows (native_settings_row_text), what the host asks before the game's own question does.
JOINED_NOT_SHOWN = {'SAME AS ', 'NOT USED: ', ' IS USED', '  ACTIVE', 'RESET ', ' TO DEFAULTS', 'DOWNLOAD ', 'DOWNLOADING ', ' LICENSE',
                    ' WAS NOT INSTALLED', ' MB)? ENTER/Y YES  ESC/B NO', ' READY. RESTART NOW? ENTER/Y YES  ESC/B LATER',
                    # whole texts with rows of their own: "SMAA LOW", "FXAA PASS", "12 TEXTURES, WITH 4 MIP LEVELS", "THE GAME RUNS AT 60. INTER..."
                    'SMAA ', 'POST-PROCESS: SMAA ', ', FXAA ', ', WITH ', ' MIP LEVELS', 'THE GAME RUNS AT ', 'FXAA (SMAA: ',
                    " ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789.,!?-_'"}


def joined_pieces(root=ROOT, patterns=None):
    """The capitals the host joins with a number or a name at run time ("ADDED " + count, count + " NOT VALID", "IN USE: " + name), each
    as the menu looks it up: a number in place of what is joined to it, the separators at its ends taken off."""
    for pattern in HOST_TEXT if patterns is None else patterns:
        for path in glob.glob(os.path.join(root, pattern)):
            if path.endswith('_tests.cpp'):
                continue
            with open(path, encoding='utf-8') as f:
                source = re.sub(r'//.*', '', f.read())
            source = re.sub(r'"\s*\n\s*"', '', source)
            source = COMPARED.sub(r'\1', LOG_LINE.sub('', ENVIRONMENT_CALL.sub(r'\1', source)))
            for match in re.finditer(r'"((?:[^"\\\n]|\\.)*)"', source):
                text = match.group(1)
                if text == text.strip() or text in JOINED_NOT_SHOWN or '%s' in text or (text.startswith(' (') and text.endswith(')')):
                    continue
                if not re.search('[A-Z]{2}', text) or re.search('[a-z\\\\]', re.sub('%[a-z.0-9]+', '', text)):
                    continue
                text = re.sub(r'^(?:, |\. |: |\? | \(|  )', '', text)
                if re.search(r'(?:: |\. |, | \()$', text):
                    text = re.sub(r'(?:: |\. |, | \()$', '', text)
                elif text.endswith(' '):
                    text += '0'
                if text.startswith(' '):
                    text = '0' + text
                if text.count('(') > text.count(')'):
                    text += ')'
                yield re.sub('%%', '%', re.sub('%[.0-9]*[a-z]+', '0', text))


def unsplit_joins(root=ROOT, patterns=('runtime/src/ui/native_settings.cpp', 'runtime/src/ui/settings_*_page.cpp', 'runtime/src/mii_import.cpp',
                                       'runtime/src/mod_import.cpp', 'runtime/include/galaxy/picked_files.h')):
    """The lines that join two texts with "; ": the menu splits at ". ", ": ", ", " and " (", so both halves stayed English."""
    for pattern in patterns:
        for path in sorted(glob.glob(os.path.join(root, pattern))):
            with open(path, encoding='utf-8') as f:
                for number, line in enumerate(f, 1):
                    if '"; "' in re.sub(r'//.*', '', line):
                        yield '%s:%d' % (os.path.relpath(path, root).replace(os.sep, '/'), number)


def reasons(root=ROOT, patterns=None):
    """The words a renderer gives for anti-aliasing that does not run."""
    for pattern in REASON_TEXT if patterns is None else patterns:
        for path in glob.glob(os.path.join(root, pattern)):
            if path.endswith('_tests.cpp'):
                continue
            with open(path, encoding='utf-8') as f:
                source = re.sub(r'//.*', '', f.read())
            for match in REASON.finditer(source):
                for text in re.findall(r'"([^"\\\n]*)"', match.group(1)):
                    if re.search('[A-Z]{2}', text):
                        yield text


# Rows the game's own table leaves out: the launcher's and Setup's, the crash dialog's, the mod validator's.
NOT_THE_GAMES = ('L.', 'C.', 'Validator.')


# The code that asks the crash table for its words, by their English (galaxy::crash::translated): a "C." row whose
# English none of it holds is shown in no language, the code's own English instead (the editorial pass of 12-18 changed
# four rows' English and not the code's, so the stall dialog stayed English everywhere).
CRASH_ASKERS = ('native/host/*.cpp', 'platform/apple/*.mm', 'platform/ios/*.mm', 'platform/sdl/host_window_sdl.cpp',
                'runtime/src/luma_net.cpp', 'runtime/src/render/host_window_win32.cpp', 'runtime/src/crash_report.cpp')


def c_strings(source):
    """Every string a C or C++ source holds, adjacent literals joined as the compiler joins them, escapes read."""
    found = []
    literal = re.compile(r'(?<![\w\'])(?:u8)?"((?:[^"\\\n]|\\.)*)"')
    simple = {'n': b'\n', 't': b'\t', 'r': b'\r', '"': b'"', "'": b"'", '\\': b'\\', '0': b'\0', '?': b'?'}

    def read(body):
        out, i = bytearray(), 0
        while i < len(body):
            if body[i] != '\\':
                out += body[i].encode('utf-8')
                i += 1
                continue
            kind = body[i + 1]
            if kind == 'x':
                digits = re.match(r'[0-9A-Fa-f]{1,2}', body[i + 2:]).group(0)
                out.append(int(digits, 16))
                i += 2 + len(digits)
            elif kind in 'uU':
                width = 4 if kind == 'u' else 8
                out += chr(int(body[i + 2:i + 2 + width], 16)).encode('utf-8')
                i += 2 + width
            else:
                out += simple.get(kind, kind.encode('utf-8'))
                i += 2
        return out.decode('utf-8', 'replace')

    last_end, current = None, None
    for match in literal.finditer(source):
        text = read(match.group(1))
        if current is not None and source[last_end:match.start()].strip() == '':
            current += text
        else:
            if current is not None:
                found.append(current)
            current = text
        last_end = match.end()
    if current is not None:
        found.append(current)
    return found


def crash_unasked():
    """The crash table's rows whose English no code asks for."""
    asked = set()
    for pattern in CRASH_ASKERS:
        for path in glob.glob(os.path.join(ROOT, pattern)):
            if path.endswith('_tests.cpp'):
                continue
            with open(path, encoding='utf-8') as f:
                asked.update(c_strings(f.read()))
    return ['crash text no code asks for (the code still holds other English): %s: %s' % (cells[0], cells[1])
            for cells in table_rows() if cells[0].startswith('C.') and unescape(cells[1]) not in asked]


def coverage():
    """What the table lacks: the host's texts, the installer's NebulaText.Of words, a cell that drops a {0}."""
    rows = table_rows()
    ids = {cells[0] for cells in rows}
    english = {unescape(cells[1]) for cells in rows if len(cells) > 1}
    missing = set()
    for text in host_literals():
        missing.update('host: ' + piece for piece in host_missing(text, ids))
    for text in joined_pieces():
        missing.update('host, joined at run time: ' + piece for piece in host_missing(text, ids))
    for text in reasons():
        missing.update('host, why anti-aliasing does not run: ' + piece for piece in host_missing(text, ids))
    missing.update('host, joined with "; ", where the menu does not split: ' + place for place in unsplit_joins())
    missing.update(crash_unasked())
    for path in glob.glob(os.path.join(ROOT, INSTALLER_TEXT), recursive=True):
        with open(path, encoding='utf-8-sig') as f:
            for match in re.finditer(r'\bOf\(L"((?:[^"\\]|\\.)*)"', f.read()):
                if match.group(1) not in english:
                    missing.add('installer: ' + match.group(1))
    for cells in rows:
        wanted = sorted(set(re.findall(r'\{\d\}', cells[1]))) if cells[0].startswith('L.') else None
        for cell in cells[2:]:
            if wanted is not None and cell and sorted(set(re.findall(r'\{\d\}', cell))) != wanted:
                missing.add('placeholders: %s: %s' % (cells[0], cell))
    # Each cell against its column's language: writing system, arguments, a cell left in English
    # (tools/nebula_text_languages.py).
    spec = importlib.util.spec_from_file_location('nebula_text_languages', os.path.join(ROOT, 'tools', 'nebula_text_languages.py'))
    languages = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(languages)
    missing.update(languages.failing(languages.findings(TABLE)))
    return sorted(missing)


# The columns a disc carries, and the font every game text box can draw in (the others hold fewer characters).
DISC_COLUMNS = {'UsEnglish', 'EuEnglish', 'UsFrench', 'EuFrench', 'UsSpanish', 'EuSpanish', 'EuGerman', 'EuItalian',
                'EuDutch', 'JpJapanese'}
MESSAGE_FONT = 'messagefont26.brfnt'
# Drawn as the font's space where it has none (Game/Ui/ResFontBase.cpp GetGlyphIndex).
AS_SPACE = {0xA0, 0x202F}


def yaz0(data):
    if data[:4] != b'Yaz0':
        return data
    size = int.from_bytes(data[4:8], 'big')
    out = bytearray()
    i = 16
    while len(out) < size:
        code = data[i]
        i += 1
        for bit in range(8):
            if len(out) >= size:
                break
            if code & (0x80 >> bit):
                out.append(data[i])
                i += 1
                continue
            back = ((data[i] & 0xF) << 8 | data[i + 1]) + 1
            count = data[i] >> 4
            i += 2
            if count == 0:
                count = data[i] + 0x12
                i += 1
            else:
                count += 2
            for _ in range(count):
                out.append(out[-back])
    return bytes(out)


def archive_files(data):
    """An RARC archive's files: name -> bytes."""
    def be(at, n=4):
        return int.from_bytes(data[at:at + n], 'big')
    data_at = be(12) + 0x20
    nodes_at, entries_at, names_at = be(0x24) + 0x20, be(0x2C) + 0x20, be(0x34) + 0x20
    files = {}
    for k in range(be(0x20)):
        count, first = be(nodes_at + k * 16 + 10, 2), be(nodes_at + k * 16 + 12)
        for e in range(first, first + count):
            at = entries_at + e * 20
            if be(at + 4, 2) & 0x0200:
                continue
            name_at = names_at + be(at + 6, 2)
            name = data[name_at:data.index(b'\x00', name_at)].decode('ascii', 'replace')
            files[name] = data[data_at + be(at + 8):data_at + be(at + 8) + be(at + 12)]
    return files


def font_codes(font):
    """The codes a BRFNT font has a glyph for (its CMAP blocks)."""
    def be(at, n=4):
        return int.from_bytes(font[at:at + n], 'big')
    codes = set()
    at = be(0x0C, 2)
    for _ in range(be(0x0E, 2)):
        kind, size = font[at:at + 4], be(at + 4)
        if kind == b'CMAP':
            first, last, method, info = be(at + 8, 2), be(at + 10, 2), be(at + 12, 2), at + 20
            if method == 0:
                codes.update(range(first, last + 1))
            elif method == 1:
                codes.update(c for c in range(first, last + 1) if be(info + 2 * (c - first), 2) != 0xFFFF)
            else:
                codes.update(be(info + 2 + 4 * k, 2) for k in range(be(info, 2)))
        at += size
    return codes


def message_font_codes(font_arc):
    if os.path.isdir(font_arc):
        with open(os.path.join(font_arc, MESSAGE_FONT), 'rb') as f:
            return font_codes(f.read()) | AS_SPACE
    with open(font_arc, 'rb') as f:
        return font_codes(archive_files(yaz0(f.read()))[MESSAGE_FONT]) | AS_SPACE


def font_gaps(font_arc, columns=None):
    """Each game row's characters, in `columns` (default: every column a disc carries), that the message font lacks.
    `font_arc`: the archive, or the folder `lumalink extract` writes it to."""
    codes = message_font_codes(font_arc)
    with open(TABLE, encoding='utf-8') as f:
        header = f.readline().rstrip('\r\n').split('\t')
    gaps = []
    for cells in table_rows():
        if cells[0].startswith(('L.', 'C.')):
            continue
        for name, cell in zip(header[1:], cells[1:]):
            if name not in (columns or DISC_COLUMNS):
                continue
            text = re.sub(r'\{[^}]*\}', '', unescape(cell))
            lacking = sorted({ch for ch in text if ord(ch) >= 0x20 and ord(ch) not in codes})
            if lacking:
                gaps.append('%s %s: %s' % (cells[0], name, ' '.join('U+%04X' % ord(ch) for ch in lacking)))
    return gaps


def main():
    if '--fonts' in sys.argv:
        given = sys.argv[sys.argv.index('--fonts') + 1:]
        if not given:
            place = os.path.join(ROOT, 'tools', 'disc_font_metrics.py')
            spec = importlib.util.spec_from_file_location('disc_font_metrics', place)
            fonts = importlib.util.module_from_spec(spec)
            spec.loader.exec_module(fonts)
            return fonts.check()
        if '=' not in given[0]:
            gaps = font_gaps(given[0])
        else:
            # COLUMN[,COLUMN...]=FONT, one for each font the game draws those languages with.
            gaps = []
            with open(TABLE, encoding='utf-8') as f:
                header = set(f.readline().rstrip('\r\n').split('\t')[1:])
            for pair in given:
                names, font_arc = pair.split('=', 1)
                columns = set(names.split(','))
                if columns - header:
                    print('no such column: %s' % ', '.join(sorted(columns - header)))
                    return 2
                found = font_gaps(font_arc, columns)
                print('%s: %d cells with a character the font lacks (%s)' % (', '.join(sorted(columns)), len(found), font_arc))
                gaps += found
        for line in gaps:
            print(line)
        return 1 if gaps else 0
    text = generate()
    if '--check' in sys.argv:
        with open(OUTPUT, encoding='utf-8') as f:
            current = f.read().replace('\r\n', '\n')
        failed = current != text
        with open(CRASH_OUTPUT, encoding='utf-8') as f:
            failed = f.read().replace('\r\n', '\n') != generate_crash() or failed
        if failed:
            print('NebulaTextTable.inc or crash_text_table.inc is out of date: run python tools/nebula_text.py')
        for line in coverage():
            print(line.encode('ascii', 'backslashreplace').decode())
            failed = True
        return 1 if failed else 0
    with open(OUTPUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write(text)
    with open(CRASH_OUTPUT, 'w', encoding='utf-8', newline='\n') as f:
        f.write(generate_crash())
    return 0


if __name__ == '__main__':
    sys.exit(main())
