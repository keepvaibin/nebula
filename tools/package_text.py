"""package_text.py: the packages' own words, from localization/PackageText.tsv, in every language the game
ships (the columns of NebulaText.tsv). These are the texts the system shows for Nebula outside the game: macOS's and
iOS's questions before a mod first reaches the microphone, the camera or the local network, and the names of a .luma
and a .lumas in a file manager. A package cannot change them after release, so they ship in every language now.

  package_text.py apple <Resources folder> [--no-mods] [--touch]
                                             writes <lang>.lproj/InfoPlist.strings for each language (build_macos.sh);
                                             with --no-mods (an app with no mod support) the files have no string: all
                                             four are about mods; with --touch (the iOS app, build_ios.sh) also
                                             <lang>.lproj/Localizable.strings: the on-screen controls' names VoiceOver
                                             reads (platform/ios/ios_touch.mm), from the rows Android's TalkBack reads
                                             (NebulaText.tsv's L.Android.Touch*), so both say the same, and the Home
                                             Screen quick action's title in InfoPlist.strings
  package_text.py linux [--check]            writes (or checks) platform/linux/dev.nebula.galaxy.xml, the shared MIME
                                             types of *.luma and *.lumas with their names in each language
"""
import pathlib
import sys
from xml.sax.saxutils import escape

ROOT = pathlib.Path(__file__).resolve().parent.parent
TSV = ROOT / "localization" / "PackageText.tsv"
GAME_TSV = ROOT / "localization" / "NebulaText.tsv"
MIME = ROOT / "platform" / "linux" / "dev.nebula.galaxy.xml"

# Each column's Apple localization and freedesktop xml:lang ("" is the file's default, English).
LANGS = {
    "UsEnglish": ("en", ""),
    "EuEnglish": ("en-GB", "en_GB"),
    "UsFrench": ("fr-CA", "fr_CA"),
    "EuFrench": ("fr", "fr"),
    "UsSpanish": ("es-419", "es_MX"),
    "EuSpanish": ("es", "es"),
    "EuGerman": ("de", "de"),
    "EuItalian": ("it", "it"),
    "EuDutch": ("nl", "nl"),
    "UsPortuguese": ("pt-BR", "pt_BR"),
    "JpJapanese": ("ja", "ja"),
    "KrKorean": ("ko", "ko"),
    "CnSimpChinese": ("zh-Hans", "zh_CN"),
    "TwTradChinese": ("zh-Hant", "zh_TW"),
}
# Info.plist keys and the row each takes. "Nebula mod" and "Nebula modpack" are the document types' names
# (CFBundleTypeName and UTTypeDescription in Info.macos.plist.in), localized by their English text as the key.
APPLE = [
    ("NSMicrophoneUsageDescription", "Package.MicrophoneUse"),
    ("NSCameraUsageDescription", "Package.CameraUse"),
    ("NSLocalNetworkUsageDescription", "Package.LocalNetworkUse"),
    ("Nebula mod", "Package.ModType"),
    ("Nebula modpack", "Package.PackType"),
]
# The touch controls' names (Localizable.strings keys) and their NebulaText.tsv rows; {0} is a button's letter.
TOUCH = [
    ("TouchButton", "L.Android.TouchButton"),
    ("TouchMinus", "L.Android.TouchMinus"),
    ("TouchPlus", "L.Android.TouchPlus"),
    ("TouchHome", "L.Android.TouchHome"),
    ("TouchShake", "L.Android.TouchShake"),
    ("TouchStick", "L.Android.TouchStick"),
    ("TouchDpad", "L.Android.TouchDpad"),
]
# The iOS app's quick action titles (Info.ios.plist.in UIApplicationShortcutItemTitle, its English text the key).
QUICK = [
    ("Reset to touch controls", "Package.TouchReset"),
]
# The shared MIME types (freedesktop): each type, the row naming it, its file pattern.
MIME_TYPES = [
    ("application/x-nebula-luma", "Package.ModType", "*.luma"),
    ("application/x-nebula-lumas", "Package.PackType", "*.lumas"),
]


def read(tsv=TSV, only=None):
    """{row id: {column: text}}; every row (or every row of `only`) must have all 14 languages."""
    lines = tsv.read_text(encoding="utf-8").splitlines()
    head = lines[0].split("\t")
    if head[0] != "id" or sorted(head[1:]) != sorted(LANGS):
        sys.exit("%s: the columns are not id and the 14 languages" % tsv)
    rows = {}
    for n, line in enumerate(lines[1:], 2):
        cells = line.split("\t")
        if only is not None and cells[0] not in only:
            continue
        if len(cells) != len(head) or any(not c.strip() for c in cells):
            sys.exit("%s:%d: a row needs every language" % (tsv, n))
        rows[cells[0]] = dict(zip(head[1:], cells[1:]))
    if only is not None and set(only) - set(rows):
        sys.exit("%s: no row %s" % (tsv, ", ".join(sorted(set(only) - set(rows)))))
    return rows


def strings_text(value):
    return '"' + value.replace("\\", "\\\\").replace('"', '\\"') + '"'


def touch_value(text):
    """A NebulaText cell as a format string of Foundation's: {0} is %@, a percent sign is itself."""
    return text.replace("%", "%%").replace("{0}", "%@")


def apple(resources, no_mods=False, touch=False):
    rows = read()
    names = read(GAME_TSV, [row for _, row in TOUCH]) if touch else {}
    for column, (lproj, _) in LANGS.items():
        folder = pathlib.Path(resources) / (lproj + ".lproj")
        folder.mkdir(parents=True, exist_ok=True)
        text = "" if no_mods else "".join("%s = %s;\n" % (strings_text(key), strings_text(rows[row][column])) for key, row in APPLE)
        if touch:
            text += "".join("%s = %s;\n" % (strings_text(key), strings_text(rows[row][column])) for key, row in QUICK)
        (folder / "InfoPlist.strings").write_text(text, encoding="utf-16")  # UTF-16 with its mark, as CFBundle reads
        if touch:
            text = "".join("%s = %s;\n" % (strings_text(key), strings_text(touch_value(names[row][column]))) for key, row in TOUCH)
            (folder / "Localizable.strings").write_text(text, encoding="utf-16")
    print("InfoPlist.strings%s in %d languages" % (" and Localizable.strings" if touch else "", len(LANGS)))


def mime_xml():
    rows = read()
    types = []
    for mime, row, glob in MIME_TYPES:
        names = []
        for column, (_, lang) in LANGS.items():
            value = escape(rows[row][column])
            names.append('    <comment%s>%s</comment>' % (' xml:lang="%s"' % lang if lang else "", value))
        types.append("  <mime-type type=\"%s\">\n" % mime
                     + "\n".join(names) + "\n"
                     "    <sub-class-of type=\"application/zip\"/>\n"
                     "    <glob pattern=\"%s\"/>\n" % glob
                     + "  </mime-type>\n")
    return ("<?xml version=\"1.0\" encoding=\"UTF-8\"?>\n"
            "<!-- Generated by tools/package_text.py from localization/PackageText.tsv: edit those, not this. The\n"
            "     shared MIME types of a .luma and a .lumas; the desktop entry dev.nebula.galaxy.desktop opens them. -->\n"
            "<mime-info xmlns=\"http://www.freedesktop.org/standards/shared-mime-info\">\n"
            + "".join(types)
            + "</mime-info>\n")


def linux(check):
    text = mime_xml()
    if check:
        if not MIME.exists() or MIME.read_text(encoding="utf-8") != text:
            sys.exit("%s is not what PackageText.tsv makes: run tools/package_text.py linux" % MIME)
        print("%s matches" % MIME.name)
        return
    MIME.parent.mkdir(parents=True, exist_ok=True)
    MIME.write_text(text, encoding="utf-8", newline="\n")
    print("wrote %s" % MIME)


if __name__ == "__main__":
    if len(sys.argv) >= 3 and sys.argv[1] == "apple" and set(sys.argv[3:]) <= {"--no-mods", "--touch"} \
            and len(set(sys.argv[3:])) == len(sys.argv[3:]):
        apple(sys.argv[2], "--no-mods" in sys.argv[3:], "--touch" in sys.argv[3:])
    elif len(sys.argv) in (2, 3) and sys.argv[1] == "linux" and sys.argv[2:] in ([], ["--check"]):
        linux(len(sys.argv) == 3)
    else:
        sys.exit(__doc__)
