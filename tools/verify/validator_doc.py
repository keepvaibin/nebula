# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The tables of docs/modding/reference/validator-rules.md against the validator: each rule's code, level and words, each
reason's key and words, as localization/NebulaText.tsv and crates/luma-validate have them.

    python -X utf8 -I tools/verify/validator_doc.py [--write] [TREE]

Prints what differs (exit 1), or with --write makes the document say what the validator does. tools/verify/tier0_rules.py runs
the check before every push.
"""
import pathlib
import re
import sys

DOC = "docs/modding/reference/validator-rules.md"
TEXTS = "localization/NebulaText.tsv"
RULES = "crates/luma-validate/src/lib.rs"
SAVED = "crates/luma-validate/src/saved.rs"
ROW = re.compile(r"^\| (?:`([A-Z]\w*\.[\w.]+)`|(L\d{3})) \|(?: (Error|Note) \|)? (.*) \|$")
# The section a reason of a family no other key of which is in the document goes to.
SECTIONS = {"Rt": "Tables of surfaces, lamps, water and skies"}
LAST_SECTION = "Other reasons"
FORM_ROW = "luma-saved"


def words(tree):
    """Each row the document should have: key -> (level or None, words)."""
    said = {}
    for line in (tree / TEXTS).read_text(encoding="utf-8").splitlines():
        cells = line.split("\t")
        if cells[0].startswith("Validator."):
            said[cells[0][len("Validator."):]] = cells[1].replace("|", "\\|")
    source = (tree / RULES).read_text(encoding="utf-8")
    codes = re.findall(r"\d+", re.search(r"pub const CODES: &\[u16\] = &\[(.*?)\];", source, re.S).group(1))
    notes = set(re.findall(r"\d+", re.search(r"pub fn level_of.*?match code \{\s*(.*?)=> Level::Note", source, re.S).group(1)))
    rows = {"L" + code: ("Note" if code in notes else "Error", said["L" + code]) for code in codes if "L" + code in said}
    rows.update((key, (None, text)) for key, text in said.items() if not re.fullmatch(r"L\d{3}", key))
    return rows


def line_of(key, level, text):
    return "| %s | %s | %s |" % (key, level, text) if level else "| `%s` | %s |" % (key, text)


def differences(tree):
    """(key, what is wrong) of each row the document lacks, has too many of or has in other words."""
    tree = pathlib.Path(tree)
    wanted, found, has = words(tree), [], {}
    for line in (tree / DOC).read_text(encoding="utf-8").splitlines():
        row = ROW.match(line)
        if row:
            has[row.group(1) or row.group(2)] = (row.group(3), row.group(4))
    for key in sorted(set(wanted) | set(has)):
        if key not in wanted:
            found.append((key, "no rule or reason of the validator's"))
        elif key not in has:
            found.append((key, "not in the document"))
        elif has[key] != wanted[key]:
            found.append((key, "the document says %r" % " ".join(filter(None, has[key]))))
    # The kept report's form, as its own description has it.
    source = (tree / SAVED).read_text(encoding="utf-8")
    form = re.search(r"pub const FORM: u32 = (\d+);", source).group(1)
    described = re.search(r"^//! luma-saved\t(\d+)$", source, re.M)
    if described is None or described.group(1) != form:
        found.append((FORM_ROW, "%s describes form %s and writes %s" % (SAVED, described and described.group(1), form)))
    return found


def written(tree):
    """The document with every row as the validator has it, new ones in order under their families' headings."""
    tree = pathlib.Path(tree)
    wanted = words(tree)
    lines, tables, heading = [], [], ""
    for line in (tree / DOC).read_text(encoding="utf-8").splitlines():
        row = ROW.match(line)
        if line.startswith("#"):
            heading = line.lstrip("# ")
        if row:
            key = row.group(1) or row.group(2)
            if not tables or tables[-1][1] != len(lines):
                tables.append([heading, len(lines), []])
            tables[-1][2].append(key)
        else:
            lines.append(line)
    for table in tables:
        table[2] = [key for key in table[2] if key in wanted]
    placed = {key for table in tables for key in table[2]}

    def family(key):
        return key[:2] if re.fullmatch(r"L\d{3}", key) else key.split(".")[0]
    new = {}
    for key in sorted(set(wanted) - placed):
        table = next((t for t in tables if t[2] and key.split(".")[:2] != [key] and any(k.rsplit(".", 1)[0] == key.rsplit(".", 1)[0] for k in t[2])), None)
        table = table or next((t for t in tables if any(family(k) == family(key) for k in t[2])), None)
        if table is None and family(key) in SECTIONS:
            new.setdefault(SECTIONS[family(key)], []).append(key)
        else:
            (table or next(t for t in tables if t[0] == LAST_SECTION))[2].append(key)
    out, at = [], 0
    for heading, place, keys in tables:
        out += lines[at:place]
        at = place
        if heading == LAST_SECTION:
            # New families stand before the section that takes what is left.
            start = len(out) - 1 - out[::-1].index("### " + LAST_SECTION)
            for title, more in new.items():
                block = ["### " + title, "", "| Key | Words |", "|---|---|"] + [line_of(k, *wanted[k]) for k in more] + [""]
                out[start:start] = block
                start += len(block)
        out += [line_of(key, *wanted[key]) for key in sorted(keys)]
    return "\n".join(out + lines[at:]) + "\n"


def main(argv):
    write = "--write" in argv
    places = [a for a in argv[1:] if a != "--write"]
    tree = pathlib.Path(places[0]) if places else pathlib.Path(__file__).resolve().parents[2]
    if write:
        (tree / DOC).write_text(written(tree), encoding="utf-8", newline="\n")
    found = differences(tree)
    for key, what in found:
        print("%s: %s: %s" % (DOC, key, what))
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
