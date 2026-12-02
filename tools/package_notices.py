# SPDX-License-Identifier: GPL-3.0-only
"""The license files a package carries, written into one folder.

    python -I tools/package_notices.py <folder>

Writes <folder>/LICENSE (Nebula's own, GPL-3.0) and <folder>/THIRD-PARTY-NOTICES.md: the repository's notices, then the
full text of every license file under third_party/ they name (BoringSSL's, FidelityFX FSR 1's, ...), each under a heading
"### <path>". A package holds none of the repository's other files, so the notices it carries cannot point into them.
platform/apple/build_macos.sh puts both into Nebula.app's Contents/Resources; tools/check_macos_app.py refuses an app
without them.

Exit 1 when a license file the notices name is not in the repository.
"""
import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
NOTICES = "THIRD-PARTY-NOTICES.md"
# A path the notices give in backticks, under third_party/, whose file name is a license's.
NAMED = re.compile(r"`(third_party/[^`\s]*/(?:LICEN[CS]E|COPYING)[^`/\s]*)`")
HEADING = "## License texts"


def named(notices):
    """The license files the notices name, in order, each once."""
    seen = []
    for path in NAMED.findall(notices):
        if path not in seen:
            seen.append(path)
    return seen


def notices_text(root=ROOT):
    """(the notices with the named texts appended, the files missing)."""
    notices = (root / NOTICES).read_text(encoding="utf-8").replace("\r\n", "\n")
    parts = [notices.rstrip("\n"), "", HEADING, "",
             "The license files named above, as they are in the source repository.", ""]
    missing = []
    for path in named(notices):
        file = root / path
        if not file.is_file():
            missing.append(path)
            continue
        text = file.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n").rstrip("\n")
        # A fence longer than any run of backticks in the text, so none closes it.
        fence = "`" * max(3, max((len(run) for run in re.findall("`+", text)), default=0) + 1)
        parts += ["### " + path, "", fence + "text", text, fence, ""]
    return "\n".join(parts), missing


def main(argv):
    if len(argv) != 2:
        print(__doc__)
        return 2
    out = pathlib.Path(argv[1])
    text, missing = notices_text()
    if missing:
        print("package_notices.py: the notices name files the repository does not hold: " + ", ".join(missing))
        return 1
    out.mkdir(parents=True, exist_ok=True)
    (out / "LICENSE").write_bytes((ROOT / "LICENSE").read_bytes())
    (out / NOTICES).write_bytes(text.encode("utf-8"))
    print("package_notices.py: %s and %s in %s" % ("LICENSE", NOTICES, out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
