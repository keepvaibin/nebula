"""Checks runtime/src/ui/settings_table.tsv, the readable list of Nebula's settings, against the code.

    python tools/settings_table.py --check    exits 1, listing each difference, when the table and the code disagree

The settings are declared once, in runtime/include/galaxy/ui/settings_keys.inc; the readers, the writers, the count of
changes, Apply and Undo are made from it, and so is the table (galaxy_settings_transaction_tests --table FILE writes it, and
the test itself refuses a table that is not its own). What this compares needs no build:
  - the table has the rows of the list, in its order, with the list's cells;
  - every key render_config.cpp and runtime_settings.cpp read by name is a SETTING_OLD or SETTING_LINE, and each of those
    is read there;
  - the Android app (platform/android/app) writes to config.ini and runtime_settings.ini only keys whose row says y, and
    every row of those files that says y;
  - native_settings.cpp compares no settings field by field: the count of changes is settings_transaction.cpp's;
  - the controls guide (docs/using-nebula/keyboard-and-controller-controls.md) has a row in its tuning table for every
    tune.SCHEME.NAME the controls file accepts (input_bindings.cpp), and no other; and its "### Pages" paragraph names in
    bold every page of the menu (native_settings.cpp kNativeSettingsTabNames), and no other.
"""
import glob
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TABLE = 'runtime/src/ui/settings_table.tsv'
LIST = 'runtime/include/galaxy/ui/settings_keys.inc'
COLUMNS = ['key', 'file', 'field', 'type', 'values', 'default', 'page', 'row', 'scope', 'android', 'game', 'macos', 'capability',
           'label']
MARKS = set('yns-')
# What each macro of the list describes: the file column, and what stands before the key there.
STORES = {'SETTING_CONFIG': ('config', ''), 'SETTING_RUNTIME': ('runtime', ''), 'SETTING_TUNE': ('runtime', 'tune.*.'),
          'SETTING_TOUCH': ('touch', ''), 'SETTING_UPDATE': ('update', '')}
# The parts of SettingsValues a publish hands on whole, with no field of them looked at, and the one value in no file.
WHOLE = {'config.start', 'config.render', 'runtime', 'controls', 'mod_binds', 'touch', 'update', 'mods', 'gpu_timing'}
SCOPES = {'Now': 'now', 'Confirm': 'confirm', 'Rebuild': 'rebuild', 'NextStart': 'next start', 'Restart': 'restart'}


def read(root, path):
    with open(os.path.join(root, path), encoding='utf-8') as f:
        return f.read()


def strip_comments(text):
    text = re.sub(r'/\*.*?\*/', '', text, flags=re.S)
    return re.sub(r'(?m)(^|\s)//[^\n]*', r'\1', text)


def arguments(text):
    """The arguments of one macro line, split at the commas outside brackets and quotes."""
    parts, at, depth, quoted = [], '', 0, False
    for c in text:
        if c == '"':
            quoted = not quoted
        if not quoted:
            depth += (c in '([{') - (c in ')]}')
            if c == ',' and depth == 0:
                parts.append(at.strip())
                at = ''
                continue
        at += c
    return parts + [at.strip()]


def unquoted(cell):
    return cell[1:-1] if cell.startswith('"') and cell.endswith('"') else cell


def list_rows(root, errors):
    """The rows the table must have: column -> cell, without the three only the program knows (type, values, default)."""
    rows = []
    for number, line in enumerate(read(root, LIST).splitlines(), 1):
        match = re.match(r'(SETTING_[A-Z]+)\((.*)\)$', line)
        if not match or match[1] == 'SETTING_EXEMPT':
            continue
        macro, cells = match[1], arguments(match[2])
        wanted = {'SETTING_OLD': 5, 'SETTING_LINE': 8}.get(macro, 10)
        if len(cells) != wanted or (macro not in STORES and macro not in ('SETTING_OLD', 'SETTING_LINE')):
            errors.append('%s:%d: %s with %d parts, not %d' % (LIST, number, macro, len(cells), wanted))
            continue
        if macro == 'SETTING_OLD':
            store, key, now, values, why = cells
            seen, label = '---', '-'
            row = {'key': unquoted(key), 'file': store.lower(), 'field': unquoted(now), 'page': '-', 'row': '-',
                   'scope': '-', 'type': 'old', 'values': unquoted(values), 'default': '-', 'capability': unquoted(why)}
        elif macro == 'SETTING_LINE':
            store, key, kind, values, page, seen, label, why = cells
            row = {'key': unquoted(key), 'file': store.lower(), 'field': '-', 'page': page.replace('None', '-'), 'row': '-',
                   'scope': '-', 'type': unquoted(kind), 'values': unquoted(values), 'default': '-', 'capability': unquoted(why)}
        else:
            _, member, key, _, page, name, scope, seen, label, offered = cells
            file, before = STORES[macro]
            if scope not in SCOPES:
                errors.append('%s:%d: no scope %s' % (LIST, number, scope))
                continue
            row = {'key': before + unquoted(key), 'file': file, 'field': member, 'page': page.replace('None', '-'),
                   'row': name.replace('None', '-'), 'scope': SCOPES[scope], 'capability': unquoted(offered)}
        seen, label = unquoted(seen), unquoted(label)
        if len(seen) != 3 or not set(seen) <= MARKS:
            errors.append('%s:%d: %s is not three of y n s -' % (LIST, number, seen))
            continue
        if row['page'] != '-' and 'y' in seen and label in ('', '-'):
            errors.append('%s:%d: %s is offered without a label' % (LIST, number, row['key']))
        row.update(android=seen[0], game=seen[1], macos=seen[2], label=label)
        row['capability'] = row['capability'] or '-'
        row['macro'] = macro
        rows.append(row)
    keys = [(row['file'], row['key']) for row in rows]
    for key in sorted({key for key in keys if keys.count(key) > 1}):
        errors.append('%s: %s is listed twice' % (LIST, key[1]))
    if len(rows) < 50:
        errors.append('%s: only %d settings were read' % (LIST, len(rows)))
    return rows


def table_rows(root, errors):
    lines = [line for line in read(root, TABLE).splitlines() if line.strip() and not line.startswith('#')]
    if not lines or lines[0].split('\t') != COLUMNS:
        errors.append('settings_table.tsv: the header is not ' + ' '.join(COLUMNS))
        return []
    rows = []
    for number, line in enumerate(lines[1:], 2):
        cells = line.split('\t')
        if len(cells) != len(COLUMNS) or '' in cells:
            errors.append('settings_table.tsv row %d: %d cells, not %d filled ones' % (number, len(cells), len(COLUMNS)))
            continue
        rows.append(dict(zip(COLUMNS, cells)))
    return rows


def named_keys(root):
    """The keys the two readers name themselves, beside the ones they take from the list."""
    render = strip_comments(read(root, 'runtime/src/render/render_config.cpp'))
    take = render[render.index('bool take('):render.index('static RtPreset nearest_preset(')]
    keys = {('config', key) for key in re.findall(r'\bkey == "([a-z0-9_]+)"', take)}
    levels = re.search(r'kOldLevelKeys\[\w*\]\s*=\s*\{([^}]*)\}', render)
    keys |= {('config', key) for key in re.findall(r'"([a-z0-9_]+)"', levels[1] if levels else '')}
    runtime = strip_comments(read(root, 'runtime/src/runtime_settings.cpp'))
    keys |= {('runtime', key) for key in re.findall(r'\bkey(?:_text)? == "([a-z0-9_]+)"', runtime)}
    return keys


def android_keys(root):
    keys = set()
    for path in glob.glob(os.path.join(root, 'platform', 'android', 'app', 'src', 'main', '**', '*.kt'), recursive=True):
        with open(path, encoding='utf-8') as f:
            keys |= set(re.findall(r'values\["([a-z0-9_]+)"\]\s*=', strip_comments(f.read())))
    return keys


def field_comparisons(root):
    """Places in native_settings.cpp that hold one member of two objects against each other."""
    text = strip_comments(read(root, 'runtime/src/ui/native_settings.cpp'))
    found = []
    of = r'(\w*(?:draft|base|applied|before|after|settings|config|render|runtime|next|now|old|new|saved|live)\w*(?:\(\))?)'
    for match in re.finditer(r'(?<![\w.])' + of + r'\.([a-z_][\w.]*)\s*[!=]=\s*' + of + r'\.\2\b(?!\()', text):
        if match[1] != match[3] and match[2] not in WHOLE:
            found.append(match[0])
    return found


GUIDE = 'docs/using-nebula/keyboard-and-controller-controls.md'
CONTROLS = 'runtime/src/input_bindings.cpp'
MENU = 'runtime/src/ui/native_settings.cpp'


def guide_section(text, heading):
    """The lines under a heading of the guide, to the next heading of any level."""
    lines = text.splitlines()
    try:
        start = lines.index(heading) + 1
    except ValueError:
        return None
    end = next((i for i in range(start, len(lines)) if lines[i].startswith('#')), len(lines))
    return lines[start:end]


def guide_differences(root):
    """How the controls guide's tuning table and page list differ from the code."""
    errors = []
    guide = read(root, GUIDE).replace('\r\n', '\n')
    accepted = set(re.findall(r'\bname == "([a-z_]+)"', strip_comments(read(root, CONTROLS))))
    rows = guide_section(guide, '### Tuning values')
    if rows is None:
        errors.append('%s: no "### Tuning values" table' % GUIDE)
    else:
        named = {m.group(1) for m in (re.match(r'\| `([a-z_]+)` \|', line) for line in rows) if m}
        for name in sorted(accepted - named):
            errors.append('the controls file accepts tune.SCHEME.%s: the guide\'s tuning table has no row for it' % name)
        for name in sorted(named - accepted):
            errors.append('the guide\'s tuning table has %s: the controls file accepts no such tune name' % name)
    menu = re.search(r'kNativeSettingsTabNames\[\]\s*=\s*\{([^}]*)\}', strip_comments(read(root, MENU)))
    pages = guide_section(guide, '### Pages')
    if menu is None:
        errors.append('%s: no kNativeSettingsTabNames' % MENU)
    elif pages is None:
        errors.append('%s: no "### Pages" paragraph' % GUIDE)
    else:
        tabs = set(re.findall(r'"([A-Z]+)"', menu.group(1)))
        said = set(re.findall(r'\*\*([A-Z]+)\*\*', '\n'.join(pages)))
        for tab in sorted(tabs - said):
            errors.append('the menu has the page %s: the guide\'s "### Pages" does not name it' % tab)
        for tab in sorted(said - tabs):
            errors.append('the guide\'s "### Pages" names %s: the menu has no such page' % tab)
    return errors


def check(root=ROOT):
    errors = []
    listed, table = list_rows(root, errors), table_rows(root, errors)
    by_key = {(row['file'], row['key']): row for row in table}
    for row in listed:
        other = by_key.pop((row['file'], row['key']), None)
        if other is None:
            errors.append('%s (%s): no row in settings_table.tsv' % (row['key'], row['file']))
            continue
        for column in COLUMNS:
            if column in row and row[column] != other[column]:
                errors.append('row %s: %s is %r, the list says %r' % (row['key'], column, other[column], row[column]))
    for file, key in by_key:
        errors.append('row %s (%s): the list has no such setting' % (key, file))
    if not errors and [row['key'] for row in table] != [row['key'] for row in listed]:
        errors.append("settings_table.tsv: not in the list's order")

    named = named_keys(root)
    described = {(row['file'], row['key']) for row in listed if row['macro'] in ('SETTING_OLD', 'SETTING_LINE') and '*' not in row['key']}
    for file, key in sorted(named - described):
        errors.append('the reader of %s names %s: no SETTING_OLD or SETTING_LINE' % (file, key))
    for file, key in sorted(described - named):
        errors.append('%s (%s): its reader names no such key' % (key, file))

    written = android_keys(root)
    offered = {row['key'] for row in listed if row['android'] == 'y' and row['file'] in ('config', 'runtime')}
    for key in sorted(written - offered):
        errors.append('the Android app writes %s: its line does not say y' % key)
    for key in sorted(offered - written):
        errors.append('%s says Android y: the Android app does not write it' % key)

    for found in field_comparisons(root):
        errors.append('native_settings.cpp compares settings itself: %s (changed_settings counts them)' % found)
    errors.extend(guide_differences(root))
    return errors


def main():
    if sys.argv[1:] != ['--check']:
        print(__doc__)
        return 2
    errors = check()
    for error in errors:
        print(error)
    if errors:
        print('settings_table.py: %d differences' % len(errors))
        return 1
    print('settings_table.py: the table matches the code')
    return 0


if __name__ == '__main__':
    sys.exit(main())
