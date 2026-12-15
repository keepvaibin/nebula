"""Whether the English of localization/NebulaText.tsv reads as plain game text.

    python tools/nebula_text_prose.py           the cells that fail; exits 1 when there are any

Five rules, each on the English a player or a mod author reads:
    wording   no phrase from MANNERED (narration, filler, a placeholder left in);
    us        UsEnglish spells the American way (color, canceled, minimize), never the British one;
    uk        a UsEnglish cell with an American spelling has its EuEnglish cell, written the British way (an empty
              EuEnglish cell falls back to UsEnglish, so a British player would read the American spelling);
    stop      a cell of two sentences or more ends as a sentence does;
    source    the host's own capitals (tools/nebula_text.py HOST_TEXT, the rows' ids) hold no phrase from MANNERED either.
A row in OWED is printed and not counted until its owner mends it; an OWED row with nothing left to mend is itself a fault.
tools/verify/tier0_rules.py runs it.
"""
import importlib.util
import os
import re
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
TABLE = os.path.join(ROOT, 'localization', 'NebulaText.tsv')

# A phrase and why it does not belong in a menu.
MANNERED = [
    (r"\bthe game(?:'s)? own\b", 'narration: say "original" or name the thing'),
    (r'\bthe picture\'s\b', 'narration: say "the screen" or "the image"'),
    (r'\bthe whole scene\b', 'narration: name what it changes'),
    (r'\bfor good\b', 'say "permanently", or say what cannot be undone'),
    (r'\bnote that\b', 'filler: say the fact'),
    (r'\b(?:this option )?allows you to\b', 'filler: start with the verb'),
    (r'\bin order to\b', 'filler: "to"'),
    (r'\b(?:simply|seamless(?:ly)?|effortless(?:ly)?|utili[sz]e[sd]?|leverag(?:e|es|ed|ing))\b', 'filler word'),
    (r"\b(?:don't worry|rest assured|no need to worry)\b", 'reassurance: say the fact'),
    (r'\bwork in progress\b|\bcome back later\b|\bcoming soon\b', 'a placeholder left in'),
    (r'\b(?:TODO|FIXME|XXX|TBD|lorem ipsum)\b', 'a placeholder left in'),
    ('—|–| -- ', 'a dash aside: use a full stop or a comma'),
]

# Rows whose wording waits on a file outside the text table: the validator's texts are quoted word for word by
# docs/modding/reference/validator-rules.md (tier0_rules.py validator-doc), so they change with it.
OWED = {
    'Validator.Cook.Cooked': 'docs/modding/reference/validator-rules.md quotes it',
    'Validator.Rich.Color': 'docs/modding/reference/validator-rules.md quotes it',
}

# British spellings and their American forms (the word as it starts: minimis matches minimise, minimised, minimising).
BRITISH = re.compile(r'\b(colour\w*|minimis\w*|maximis\w*|centre\w*|cancelled|cancelling|favourit\w*|behaviour\w*|grey\w*|'
                     r'analys(?:e|ed|es|ing)|organis\w*|recognis\w*|optimis\w*|customis\w*|initialis\w*|synchronis\w*|'
                     r'normalis\w*|licence)\b', re.IGNORECASE)
AMERICAN = re.compile(r'\b(colors?|colored|minimiz\w*|maximiz\w*|center\w*|canceled|canceling|favorit\w*|behavior\w*|gray\w*|'
                      r'analyz\w*|organiz\w*|recogniz\w*|optimiz\w*|customiz\w*|initializ\w*|synchroniz\w*|normaliz\w*)\b', re.IGNORECASE)

# Two sentences or more ("Done. Restart"), and the endings a sentence has (a closing bracket or a placeholder may end it).
SENTENCES = re.compile(r'[a-z0-9)\]}%"\']\. [A-Z{]')
ENDED = re.compile(r'[.!?…:)\]}]$')


def rows(path=TABLE):
    with open(path, encoding='utf-8') as f:
        header = f.readline().rstrip('\r\n').split('\t')
        us, eu = header.index('UsEnglish'), header.index('EuEnglish')
        for number, line in enumerate(f, 2):
            cells = line.rstrip('\r\n').split('\t')
            if not cells[0]:
                continue
            cells += [''] * (len(header) - len(cells))
            yield number, cells[0], cells[us], cells[eu]


def faults(path=TABLE, owed=None, say=print):
    owed = OWED if owed is None else owed
    found = []
    for number, key, us, eu in rows(path):
        place = 'line %d %s' % (number, key)
        before = len(found)
        for pattern, why in MANNERED:
            for cell, column in ((us, 'UsEnglish'), (eu, 'EuEnglish')):
                match = re.search(pattern, cell, re.IGNORECASE)
                if match:
                    found.append('wording: %s %s "%s": %s' % (place, column, match.group(0), why))
        match = BRITISH.search(us)
        if match:
            found.append('us: %s UsEnglish "%s" is the British spelling' % (place, match.group(0)))
        match = AMERICAN.search(us)
        if match and not eu:
            found.append('uk: %s UsEnglish "%s" has no EuEnglish cell with the British spelling' % (place, match.group(0)))
        if SENTENCES.search(us) and not ENDED.search(us):
            found.append('stop: %s UsEnglish has sentences and ends without a full stop' % place)
        if key in owed:
            if len(found) == before:
                found.append('owed: %s has nothing left to mend: take it out of OWED' % place)
            else:
                for line in found[before:]:
                    say('owed (%s): %s' % (owed[key], line))
                del found[before:]
    return found


def host_faults(root=ROOT):
    """The menu's texts as the host's sources spell them."""
    spec = importlib.util.spec_from_file_location('nebula_text', os.path.join(root, 'tools', 'nebula_text.py'))
    text = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(text)
    found = []
    for literal in sorted(set(text.host_literals(root))):
        for pattern, why in MANNERED:
            match = re.search(pattern, literal, re.IGNORECASE)
            if match:
                found.append('source: "%s" "%s": %s' % (literal, match.group(0), why))
    return found


def main():
    found = faults() + host_faults()
    for line in found:
        print(line.encode('ascii', 'backslashreplace').decode())
    if not found:
        print('nebula_text_prose.py: the English reads plainly (wording, us, uk, stop, source)')
    return 1 if found else 0


if __name__ == '__main__':
    sys.exit(main())
