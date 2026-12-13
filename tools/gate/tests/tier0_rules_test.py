"""tier0_rules_test.py: the repository's rules (tools/verify/tier0_rules.py) pass on this tree and refuse each planted fault.

    python -X utf8 -I tools/gate/tests/tier0_rules_test.py

Each fault is planted alone in a scratch tree that passes without it: the removed denoiser's name in a shader, a setting and a text
row; a license file without a section, a section without its file, a fetched source and a downloaded library nobody names, a font
without its license. Exit 0 when every case holds.
"""
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(TREE / "tools" / "verify"))
import tier0_rules as rules  # noqa: E402

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def quiet(*_):
    pass


def found(tree):
    return [line for rule in rules.RULES.values() for line in rule(tree, quiet)]


def write(tree, name, text):
    path = tree / name
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")


GOOD = {
    "THIRD-PARTY-NOTICES.md": "## stb (MIT)\n`third_party/stb/LICENSE`\n\n## Widget\n<https://github.com/maker/widget>\n\n"
                              "## Streams\n<https://github.com/Maker/Streams>\n\n## Face\n`assets/fonts/face/` (OFL)\n",
    "third_party/stb/LICENSE": "MIT\n",
    "CMakeLists.txt": 'FetchContent_Declare(widget\n  URL https://github.com/maker/widget/archive/v1.zip\n  URL_HASH SHA256=00)\n',
    "runtime/src/vendor_download.cpp": 'part.path = L"/Maker/Streams/releases/download/v1/a.zip";\n',
    "runtime/src/render/rt/rt_denoiser.cpp": "// the denoisers\nint standard = 1;\n",
    "assets/fonts/face/Face.ttf": "font",
    "assets/fonts/face/OFL.txt": "OFL",
}
FAULTS = (
    ("a shader that packs for the removed denoiser", "runtime/shaders/rt/rt_nrd_pack.hlsl", "// NRD front end\n", "removed-names"),
    ("a setting that names it", "runtime/src/render/rt/rt_denoiser.cpp", "const int kRtDenoiserNrd = 3;\n", "removed-names"),
    ("a text row that names it", "localization/NebulaText.tsv", "S.NRD\tNRD\n", "removed-names"),
    ("a Python tool that names it", "tools/x.py", "nrd = 1\n", "removed-names"),
    ("a license file without a section", "third_party/xess/LICENSE.txt", "Intel\n", "third_party/xess/LICENSE.txt"),
    ("a section that names a file that is not there", "THIRD-PARTY-NOTICES.md",
     GOOD["THIRD-PARTY-NOTICES.md"] + "`third_party/gone/LICENSE`\n", "third_party/gone/LICENSE"),
    ("a fetched source nobody names", "CMakeLists.txt",
     GOOD["CMakeLists.txt"] + "  URL https://github.com/maker/gadget/archive/v1.zip\n", "gadget"),
    ("a downloaded library nobody names", "runtime/src/vendor_download.cpp",
     'part.path = L"/Other/Library/releases/download/v1/a.zip";\n', "Other/Library"),
    ("a font without its license", "assets/fonts/plain/Plain.ttf", "font", "without its license"),
)

with tempfile.TemporaryDirectory() as tmp:
    for number, (what, name, text, says) in enumerate(((None, None, None, None), *FAULTS)):
        tree = pathlib.Path(tmp) / str(number)
        for good, body in GOOD.items():
            write(tree, good, body)
        # The places that still owe their edit, so that their lines in OWED are not stale.
        for place, _ in rules.OWED:
            write(tree, place + "owed.py" if place.endswith("/") else place, "// NRD\n")
        if name is None:
            check(not found(tree), "the scratch tree passes: %s" % found(tree))
            (tree / rules.OWED[0][0]).write_text("// clean\n", encoding="utf-8")
            check(any("take its line out of OWED" in line for line in found(tree)), "an owed place that was mended is said: %s" % found(tree))
            continue
        write(tree, name, text)
        lines = found(tree)
        check(lines and any(says in line for line in lines), "%s is refused: %s" % (what, lines))

real = found(TREE)
check(not real, "this tree holds every rule: %s" % real[:5])

if failures:
    print("tier0_rules_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("tier0_rules_test.py: pass (%d planted faults refused)" % len(FAULTS))
