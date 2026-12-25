"""tier0_rules_test.py: the repository's rules (tools/verify/tier0_rules.py) pass on this tree and refuse each planted fault.

    python -X utf8 -I tools/gate/tests/tier0_rules_test.py

Each fault is planted alone in a scratch tree that passes without it: a source file of NVIDIA's denoiser with its license's words and
without them, a compiled part, an archive and a renamed one; a license file without a section, a section without its file, a stated version the vendored file does not say, a fetched source and a downloaded library nobody names, a font
without its license, and a language whose font lacks a character. Exit 0 when every case holds.
"""
import pathlib
import subprocess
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
    "THIRD-PARTY-NOTICES.md": "## stb (MIT)\n`third_party/stb/LICENSE`, `stb_image.h` v2.30\n\n## Widget\n<https://github.com/maker/widget>\n\n"
                              "## Streams\n<https://github.com/Maker/Streams>\n\n## Face\n`assets/fonts/face/` (OFL)\n",
    "third_party/stb/LICENSE": "MIT\n",
    "third_party/stb/stb_image.h": "/* stb_image - v2.30 - public domain image loader */\n",
    "CMakeLists.txt": 'FetchContent_Declare(widget\n  URL https://github.com/maker/widget/archive/v1.zip\n  URL_HASH SHA256=00)\n',
    "runtime/src/vendor_download.cpp": 'part.url = "https://github.com/Maker/Streams/releases/download/v1/a.zip";\n',
    # Our own side of the denoiser names it, and says whose it is.
    "runtime/src/render/rt/rt_nrd_adapter.cpp": "// Calls NVIDIA NRD's plug-in: REBLUR and SIGMA. NRD_NONE and m_Time are two names.\nint nebula_nrd = 1;\n",
    "assets/fonts/face/Face.ttf": "font",
    "assets/fonts/face/OFL.txt": "OFL",
    "docs/modding/reference/validator-rules.md": "# Rules\n\n| Code | Level | Words |\n|---|---|---|\n| L100 | Error | {mod}: {why}. |\n| L101 | Note | {mod}. |\n\n"
                                                 "### Other reasons\n\n| Key | Words |\n|---|---|\n| `A.One` | one |\n",
    "tools/settings_fit.py": "",
    "tools/nebula_text_prose.py": "",
    "localization/NebulaText.tsv": "id\tUsEnglish\nValidator.L100\t{mod}: {why}.\nValidator.L101\t{mod}.\nValidator.A.One\tone\n",
    "crates/luma-validate/src/lib.rs": "pub const CODES: &[u16] = &[100, 101];\npub fn level_of(code: u16) -> Level {\n    match code {\n        101 => Level::Note,\n    }\n}\n",
    "crates/luma-validate/src/saved.rs": "//! luma-saved\t3\npub const FORM: u32 = 3;\n",
}
FAULTS = (
    ("a source file under NVIDIA's license", "tools/nrd_plugin/Timer.h", "// NVIDIA CORPORATION and its licensors retain\n// all intellectual property\n",
     "Timer.h: under NVIDIA's"),
    ("a shader with the license's words taken off", "runtime/shaders/rt/blur.hlsl", "Texture2D<float> gIn_ViewZ;\nfloat2 gRectSize;\nbool gOrthoMode;\n",
     "blur.hlsl: text of NVIDIA's denoiser"),
    ("a C++ file of it, in a document", "docs/notes.md", "m_Desc = {}; m_Time = 0; m_Delta = NRD_NONE;\n", "docs/notes.md: text of"),
    ("its shader by name", "third_party/x/REBLUR_Blur.cs.hlsl", "void main() {}\n", "REBLUR_Blur.cs.hlsl: a file of"),
    ("its settings by name", "runtime/include/NRDSettings.h", "\n", "NRDSettings.h: a file of"),
    ("the plug-in", "platform/libnebula_nrd.so", "\x7fELF", "libnebula_nrd.so: a file of"),
    ("the plug-in's archive", "installer/nebula-nrd-win64.zip", "PK", "nebula-nrd-win64.zip: a file of"),
    ("the table of its compiled shaders", "runtime/src/nebula_nrd_programs.cpp", "\n", "nebula_nrd_programs.cpp: a file of"),
    ("the plug-in under another name", "assets/denoiser.bin", "MZ\0\0nebula_nrd_create\0", "denoiser.bin: the denoiser plug-in"),
    ("a license file without a section", "third_party/xess/LICENSE.txt", "Intel\n", "third_party/xess/LICENSE.txt"),
    ("a section that names a file that is not there", "THIRD-PARTY-NOTICES.md",
     GOOD["THIRD-PARTY-NOTICES.md"] + "`third_party/gone/LICENSE`\n", "third_party/gone/LICENSE"),
    ("a stated version the vendored file does not say", "third_party/stb/stb_image.h",
     "/* stb_image - v2.31 - public domain image loader */\n", "says stb_image 2.30, third_party/stb/stb_image.h says 2.31"),
    ("a vendored file whose version the notices do not state", "THIRD-PARTY-NOTICES.md",
     GOOD["THIRD-PARTY-NOTICES.md"].replace(", `stb_image.h` v2.30", ""), "states no version of stb_image"),
    ("a fetched source nobody names", "CMakeLists.txt",
     GOOD["CMakeLists.txt"] + "  URL https://github.com/maker/gadget/archive/v1.zip\n", "gadget"),
    ("a downloaded library nobody names", "runtime/src/vendor_download.cpp",
     GOOD["runtime/src/vendor_download.cpp"] + 'part.url = "https://github.com/Other/Library/releases/download/v1/a.zip";\n', "Other/Library"),
    ("a source the denoiser's build fetches and nobody names", "tools/nrd_plugin/CMakeLists.txt", "GIT_REPOSITORY https://github.com/maker/noise.git\n", "noise"),
    ("a denoiser's address nobody names", "runtime/include/galaxy/nrd_packages.h", '    "https://github.com/Other/Plugin/releases/download/v1/a.zip",\n', "Other/Plugin"),
    ("downloads this check no longer reads", "runtime/src/vendor_download.cpp", 'part.url = kHost + kPath;\n', "no address of a download"),
    ("a font without its license", "assets/fonts/plain/Plain.ttf", "font", "without its license"),
    ("a kept report described in another form", "crates/luma-validate/src/saved.rs", "//! luma-saved\t2\npub const FORM: u32 = 3;\n", "describes form 2"),
    ("a reason the document has not", "localization/NebulaText.tsv", GOOD["localization/NebulaText.tsv"] + "Validator.Rt.New\tnew words\n", "Rt.New: not in the document"),
    ("a rule in other words", "localization/NebulaText.tsv", GOOD["localization/NebulaText.tsv"].replace("{why}.", "{why}!"), "L100: the document says"),
    ("a rule at another level", "crates/luma-validate/src/lib.rs", GOOD["crates/luma-validate/src/lib.rs"].replace(" 101 =>", " 100 | 101 =>"), "L100: the document says"),
    ("a reason the validator has not", "docs/modding/reference/validator-rules.md",
     GOOD["docs/modding/reference/validator-rules.md"] + "| `B.Gone` | gone |\n", "B.Gone: no rule or reason"),
)

OWED_DOC, rules.OWED_DOC = rules.OWED_DOC, ""
with tempfile.TemporaryDirectory() as tmp:
    for number, (what, name, text, says) in enumerate(((None, None, None, None), *FAULTS)):
        tree = pathlib.Path(tmp) / str(number)
        for good, body in GOOD.items():
            write(tree, good, body)
        if name is None:
            check(not found(tree), "the scratch tree passes: %s" % found(tree))
            continue
        write(tree, name, text)
        lines = found(tree)
        check(lines and any(says in line for line in lines), "%s is refused: %s" % (what, lines))

    # The document written again by the tool holds the rule, and one that is owed and whole is said.
    for name, text in (("localization/NebulaText.tsv", GOOD["localization/NebulaText.tsv"] + "Validator.Rt.New\tnew | words\nValidator.A.Two\ttwo\n"),
                       ("docs/modding/reference/validator-rules.md", GOOD["docs/modding/reference/validator-rules.md"] + "| `B.Gone` | gone |\n")):
        write(tree, name, text)
    (tree / "assets/fonts/plain/Plain.ttf").unlink(missing_ok=True)
    write(tree, "crates/luma-validate/src/lib.rs", GOOD["crates/luma-validate/src/lib.rs"])
    wrote = subprocess.run([sys.executable, "-X", "utf8", "-I", str(TREE / "tools/verify/validator_doc.py"), "--write", str(tree)], capture_output=True, text=True)
    check(wrote.returncode == 0 and not rules.validator_doc(tree, quiet), "the tool mends the document: %s" % wrote.stdout)
    check("### Tables of surfaces, lamps, water and skies" in (tree / "docs/modding/reference/validator-rules.md").read_text(encoding="utf-8"), "a new family has its heading")
    rules.OWED_DOC = "x"
    check(any("empty OWED_DOC" in line for line in rules.validator_doc(tree, quiet)), "an owed document that was mended is said")
rules.OWED_DOC = OWED_DOC

# The disc's fonts draw every text: the tree's own check of the texts against the disc font's measures is run and what it
# names is said; one without the other is refused; a font of Nebula's own, planted where a package or the program would
# take it, is refused wherever it is.
with tempfile.TemporaryDirectory() as tmp:
    tree = pathlib.Path(tmp)
    said = []
    check(not rules.text_fonts(tree, said.append) and any("owed" in line for line in said), "a tree without the measures says they are owed: %s" % said)
    write(tree, rules.TEXT_FONTS_TOOL, "import sys\nprint('S.PERMISSIONS JpJapanese: U+6A29')\nsys.exit(1)\n")
    check(any("not there" in line for line in rules.text_fonts(tree, quiet)), "a check without the measures is refused")
    write(tree, rules.TEXT_METRICS, "{}")
    check(any("U+6A29" in line for line in rules.text_fonts(tree, quiet)), "a text with a character the disc's font lacks is refused, and named")
    write(tree, rules.TEXT_FONTS_TOOL, "raise SystemExit('--check' not in __import__('sys').argv)\n")
    check(not rules.text_fonts(tree, quiet), "texts the disc's font draws pass: %s" % rules.text_fonts(tree, quiet))
    for name, text in (("installer/package-linux.sh", 'cp fonts.bin "$files/fonts/nebula-fonts.pak"\n'),
                       ("native/host/host_main.cpp", '} else if (key == "--text-fonts") {\n'),
                       ("native/include/nebula_game_api.h", "    const void* (*text_font)(void* user, uint32_t part, uint64_t* size);\n"),
                       ("assets/fonts/nebula-text/NebulaText-JP.ttf", "font"),
                       ("platform/android/assets/fonts.pak", "pak")):
        write(tree, name, text)
        check(any(name in line for line in rules.text_fonts(tree, quiet)), "a font of Nebula's own is refused: %s" % name)
        (tree / name).unlink()
    check(not rules.text_fonts(tree, quiet), "and the tree passes again once it is gone")
    (tree / rules.TEXT_FONTS_TOOL).unlink()
    check(any("not there" in line for line in rules.text_fonts(tree, quiet)), "measures without their check are refused")

# The menu's texts in their places: the same.
with tempfile.TemporaryDirectory() as tmp:
    tree = pathlib.Path(tmp)
    said = []
    check(not rules.text_fit(tree, said.append) and any("owed" in line for line in said), "a tree without the texts says they are owed: %s" % said)
    write(tree, rules.TEXT_FIT_TOOL, "import sys\nprint('S.OPEN (EuGerman): too wide')\nsys.exit(1)\n")
    check(any("not there" in line for line in rules.text_fit(tree, quiet)), "a fit check without the texts is refused")
    write(tree, rules.TEXT_TABLE, "id\n")
    check(any("S.OPEN (EuGerman)" in line for line in rules.text_fit(tree, quiet)), "a text that does not fit is refused, and named")
    write(tree, rules.TEXT_FIT_TOOL, "")
    check(not rules.text_fit(tree, quiet), "texts that fit pass")
    (tree / rules.TEXT_FIT_TOOL).unlink()
    check(any("not there" in line for line in rules.text_fit(tree, quiet)), "texts without their fit check are refused")

# The English of the menu's texts reads plainly: the same.
with tempfile.TemporaryDirectory() as tmp:
    tree = pathlib.Path(tmp)
    said = []
    check(not rules.text_prose(tree, said.append) and any("owed" in line for line in said), "a tree without the texts says their prose is owed: %s" % said)
    write(tree, rules.TEXT_TABLE, "id\n")
    check(any("not there" in line for line in rules.text_prose(tree, quiet)), "texts without their prose check are refused")
    write(tree, rules.TEXT_PROSE_TOOL, "import sys\nprint('S.OPEN: two sentences in one')\nsys.exit(1)\n")
    check(any("S.OPEN" in line for line in rules.text_prose(tree, quiet)), "a text that does not read plainly is refused, and named")
    write(tree, rules.TEXT_PROSE_TOOL, "")
    check(not rules.text_prose(tree, quiet), "texts that read plainly pass")

real = found(TREE)
check(not real, "this tree holds every rule: %s" % real[:5])

if failures:
    print("tier0_rules_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("tier0_rules_test.py: pass (%d planted faults refused)" % len(FAULTS))
