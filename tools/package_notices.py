# SPDX-License-Identifier: GPL-3.0-only
"""The license files a package carries, written into one folder, and the check that a package holds them.

    python -I tools/package_notices.py <folder>
    python -I tools/package_notices.py --check <folder>

The first form writes <folder>/LICENSE (Nebula's own, GPL-3.0), <folder>/THIRD-PARTY-NOTICES.md and the license lists
the notices link to. THIRD-PARTY-NOTICES.md is the repository's notices, then the full text of every license file under
third_party/ they name in backticks (BoringSSL's, FidelityFX FSR 1's, libwebp's PATENTS and AUTHORS, ...), each under a
heading "### <path>". A file under docs/licenses/ that the notices link to (the Rust crates' license lists) is copied to
the same path under <folder>, so the link opens in the package as it does in the repository. A package holds none of
the repository's other files, so the license texts its notices point at have to be in it this way.

Every package uses this one step: the Windows Setup (installer/build-native-setup.ps1), the Linux packages
(installer/package-linux.sh), the Mac and iOS apps (platform/apple/build_macos.sh, platform/ios/build_ios.sh) and the
Android app's NOTICES.md (platform/android/build_apk.ps1).

--check reads <folder>/THIRD-PARTY-NOTICES.md as a package holds it and lists every license file it names that the
package does not hold: a third_party/ text with no "### <path>" section, or a docs/licenses/ link with no file under
<folder>. Exit 1 when a license file the notices name is not in the repository (first form) or not in the package
(--check).
"""
import pathlib
import re
import shutil
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
NOTICES = "THIRD-PARTY-NOTICES.md"
# A path the notices give in backticks, under third_party/, whose file name is a license's or one a license points to.
NAMED = re.compile(r"`(third_party/[^`\s]*/(?:LICEN[CS]E|COPYING|PATENTS|AUTHORS|NOTICE)[^`/\s]*)`")
# A Markdown link to a file under docs/licenses/.
LINKED = re.compile(r"\]\((docs/licenses/[^)\s#]+)\)")
HEADING = "## License texts"


def once(paths):
    seen = []
    for path in paths:
        if path not in seen:
            seen.append(path)
    return seen


def named(notices):
    """The license files under third_party/ the notices name, in order, each once."""
    return once(NAMED.findall(notices))


def linked(notices):
    """The files under docs/licenses/ the notices link to, in order, each once."""
    return once(LINKED.findall(notices))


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
    missing += [path for path in linked(notices) if not (root / path).is_file()]
    return "\n".join(parts), missing


def write(out, root=ROOT):
    """Writes the package's license files into out; returns the files the repository does not hold."""
    text, missing = notices_text(root)
    if missing:
        return missing
    out.mkdir(parents=True, exist_ok=True)
    (out / "LICENSE").write_bytes((root / "LICENSE").read_bytes())
    (out / NOTICES).write_bytes(text.encode("utf-8"))
    for path in linked(text):
        (out / path).parent.mkdir(parents=True, exist_ok=True)
        shutil.copyfile(root / path, out / path)
    return []


def check(folder):
    """The license files the package's notices name that the package in folder does not hold."""
    notices_file = folder / NOTICES
    if not notices_file.is_file():
        return [NOTICES]
    notices = notices_file.read_text(encoding="utf-8", errors="replace").replace("\r\n", "\n")
    missing = [] if (folder / "LICENSE").is_file() else ["LICENSE"]
    sections = set(re.findall(r"^### (\S+)$", notices, re.M))
    missing += [path for path in named(notices) if path not in sections]
    missing += [path for path in linked(notices) if not (folder / path).is_file()]
    return missing


def main(argv):
    if len(argv) == 3 and argv[1] == "--check":
        folder = pathlib.Path(argv[2])
        missing = check(folder)
        if missing:
            print("package_notices.py: %s does not hold the license files its notices name: %s" % (folder, ", ".join(missing)))
            return 1
        print("package_notices.py: %s holds every license file its notices name" % folder)
        return 0
    if len(argv) != 2 or argv[1].startswith("-"):
        print(__doc__)
        return 2
    out = pathlib.Path(argv[1])
    missing = write(out)
    if missing:
        print("package_notices.py: the notices name files the repository does not hold: " + ", ".join(missing))
        return 1
    print("package_notices.py: %s, %s and the license lists it links to in %s" % ("LICENSE", NOTICES, out))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
