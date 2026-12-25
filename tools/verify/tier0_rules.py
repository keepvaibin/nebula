# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Rules of the repository that need only its files: seconds, before every push (the gate's repo/code runs them too).

    python -X utf8 -I tools/verify/tier0_rules.py [TREE]

Each rule prints its findings as `rule: file:line: what`; exit 1 when there is one.

  nvidia-source   No source, shader, compiled part or archive of NVIDIA's denoiser is in the repository: its license keeps it out of a
                  GPL work's source. tools/nrd_plugin fetches it into a folder outside, and players download what that builds. Known
                  by the license's words over its files, by names only its files use, by file names, and in a compiled part by the
                  name of the plug-in's own functions.
  notices         Every license file under third_party/ is named in THIRD-PARTY-NOTICES.md, and every one it names exists. Every
                  source the build downloads (FetchContent_Declare, the pinned download lists) is named there by its address's
                  project. Every font file and font pak in the tree has its own section and its license beside it.
  validator-doc   The document of the validator's rules says each rule and reason as the validator does, and the kept report's
                  form is the one its description names (tools/verify/validator_doc.py; with --write it mends the document).
  text-fonts      Nebula ships no font of its own (no font pak, no --text-fonts, no font folder): the disc's fonts draw every
                  text. Every character of the texts the game draws, in the 11 languages every release's message font
                  draws, is in that font (tools/disc_font_metrics.py --check, from its measures kept in the tree).
  text-fit        Every text of the settings menu fits the place it is drawn in, in all 14 languages, at the usual window and at
                  its narrowest (tools/settings_fit.py).
  text-prose      The English of the text table and the host's own capitals read as plain game text: no narration, filler or
                  placeholder, American spelling in UsEnglish with a British EuEnglish beside it, sentences that end as
                  sentences (tools/nebula_text_prose.py).
"""
import importlib.util
import os
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
NOTICES = "THIRD-PARTY-NOTICES.md"

# ---- nvidia-source ----

# The words over every source file of NVIDIA's denoiser (and of the rest of its RTX SDKs), however a comment breaks them.
NVIDIA_WORDS = re.compile(rb"licensors[\s/*#]+retain[\s/*#]+all[\s/*#]+intellectual[\s/*#]+property")
# Names its files use and no file of ours. Without those words, too, all but three of its 107 files hold three of these or more.
NVIDIA_NAMES = (
    "gIn_ViewZ gIn_Tiles gOrthoMode gRectSize gRectSizeInv gViewVectorWorld g_Poisson8 g_Poisson64 g_Poisson96 m_Delta m_Desc m_Interface "
    "m_SmoothedDelta m_Time m_iCore NRD_CALL NRD_CS_MAIN NRD_EPS NRD_FP16_MAX NRD_HAS_SPEC NRD_MAKE_SHADER_CONSTANT NRD_NONE NRD_OUTPUT "
    "NRD_OUTPUTS_END NRD_SETTINGS_VERSION_MINOR NRD_SURFACE NRD_VERSION_MAJOR NRD_VERSION_MINOR REBLUR_DUMMY REBLUR_SplitScreen "
    "REFERENCE_Copy REFERENCE_TemporalAccumulation RELAX_Copy RELAX_DUMMY SIGMA_POST_BLUR_PERMUTATION_NUM SIGMA_Shadow "
    "SIGMA_ShadowTranslucency SIGMA_SplitScreen").split()
NVIDIA_NAME = re.compile(rb"\b(?:" + "|".join(NVIDIA_NAMES).encode() + rb")\b")
NVIDIA_FILE = re.compile(
    r"(?:^|/)(?:(?:lib)?(?:nebula_)?nrd\.(?:dll|lib|a|so|dylib|pdb|metallib)|nebula-nrd-[\w-]+\.zip|nebula_nrd_programs\.cpp|NRD-LICENSE\.txt|"
    r"NRD(?:Config|Descs|Settings|Wrapper)?\.(?:hlsli|h|hpp)|(?:REBLUR|RELAX|SIGMA|REFERENCE)_\w+(?:\.cs)?\.(?:hlsli?|dxil|dxbc|spirv|spv|metal|h))$", re.I)
TEXT = {".h", ".hpp", ".inc", ".cpp", ".c", ".mm", ".m", ".hlsl", ".hlsli", ".metal", ".tsv", ".py", ".ps1", ".sh", ".cmake", ".txt", ".json",
        ".rs", ".kt", ".java", ".md"}
# The rules and their test hold the names they look for.
OWN_FILES = ("tools/verify/tier0_rules.py", "tools/gate/tests/tier0_rules_test.py")


def tracked(tree, places=()):
    """The files of the tree: git's list when it answers, else a walk (a scratch tree of the tests)."""
    tree = pathlib.Path(tree)
    try:
        r = subprocess.run(["git", "-C", str(tree), "ls-files", "-z", "--cached", "--others", "--exclude-standard", "--", *places],
                           capture_output=True, timeout=60)
        if r.returncode == 0 and r.stdout:
            names = sorted(set(r.stdout.decode("utf-8", "replace").split("\0")) - {""})
            return [n for n in names if (tree / n).is_file()]
    except (OSError, subprocess.TimeoutExpired):
        pass
    out = []
    for place in places or (".",):
        base = tree / place
        for folder, folders, files in os.walk(base):
            folders[:] = [f for f in folders if f not in (".git", "node_modules", "target", "build", "__pycache__")]
            for name in files:
                out.append((pathlib.Path(folder) / name).relative_to(tree).as_posix())
    return sorted(out)


def nvidia_source(tree, say=print):
    found = []
    for name in tracked(tree):
        if NVIDIA_FILE.search(name):
            found.append("nvidia-source: %s: a file of NVIDIA's denoiser, or one built from it" % name)
            continue
        if name in OWN_FILES:
            continue
        data = (pathlib.Path(tree) / name).read_bytes()
        if NVIDIA_WORDS.search(data):
            found.append("nvidia-source: %s: under NVIDIA's RTX SDKs license" % name)
        elif b"\0" in data:
            if b"nebula_nrd" in data:
                found.append("nvidia-source: %s: the denoiser plug-in, or an archive of it, under another name" % name)
        elif len(names := sorted({n.decode() for n in NVIDIA_NAME.findall(data)})) > 2:
            found.append("nvidia-source: %s: text of NVIDIA's denoiser (%s)" % (name, ", ".join(names[:4])))
    return found


# ---- notices ----

LICENSE_NAME = re.compile(r"^(?:LICEN[CS]E|COPYING)(?:[._-].*)?$", re.I)
# License files that are another's beside the one named: a library's own copies of its parts' terms, named through it.
INNER = re.compile(r"^third_party/(?:boringssl|dav1d|archive)/.+/.+/")
FONT = re.compile(r"\.(?:ttf|otf|ttc|woff2?)$", re.I)
FETCHED = re.compile(r"(?:URL|GIT_REPOSITORY)\s+\"?(https://[^\s\")]+)")
NAMED_LICENSE = re.compile(r"`(third_party/[^`\s]+)`")


def project(url):
    """What of an address names its project: github.com/<owner>/<project>, a package's name on nuget, else the host."""
    parts = url.split("/")
    if "github.com" in parts[2] and len(parts) > 4:
        return parts[4].removesuffix(".git")
    if "nuget" in parts[2]:
        return next((p for p in parts[3:] if "." in p), parts[2])
    return parts[2]


# A project the notices call by another name than its address does.
OWN_FONTS = ("tests/mods/",)  # drawn for the mod tests (GlTitle: 13 letters, no maker's name in the file)
# A font whose owner still has to settle its licence or take it out; printed, and a finding when it is gone.
OWED_FONTS = ()
CALLED = {"microsoft.direct3d.d3d12": "DirectX 12 Agility SDK", "FidelityFX-SDK": "FidelityFX SDK"}


# The versions the notices state, and where the vendored files say theirs (D-35): (what, the notices' words with the version,
# the file, its words with the version, or the names of its major, minor and patch macros). A file the tree does not hold
# is not checked.
VERSIONS = (
    ("dav1d", r"dav1d>, version ([\d.]+)", "cmake/dav1d.cmake", r'DAV1D_VERSION \\"([\d.]+)'),
    ("stb_image", r"`stb_image\.h` v([\d.]+)", "third_party/stb/stb_image.h", r"stb_image - v([\d.]+)"),
    ("stb_image_write", r"`stb_image_write\.h` v([\d.]+)", "third_party/stb/stb_image_write.h", r"stb_image_write - v([\d.]+)"),
    ("libarchive", r"## libarchive ([\d.]+)", "third_party/archive/libarchive/libarchive/archive.h",
     r'ARCHIVE_VERSION_ONLY_STRING "([\d.]+)"'),
    ("xz", r"\bxz ([\d.]+)", "third_party/archive/xz/src/liblzma/api/lzma/version.h",
     ("LZMA_VERSION_MAJOR", "LZMA_VERSION_MINOR", "LZMA_VERSION_PATCH")),
    ("zlib", r"\bzlib ([\d.]+)", "third_party/archive/zlib/zlib.h", r'define ZLIB_VERSION "([\d.]+)"'),
    ("Streamline", r"Streamline ([\d.]+) headers", "third_party/streamline/include/sl_version.h",
     ("SL_VERSION_MAJOR", "SL_VERSION_MINOR", "SL_VERSION_PATCH")),
    ("libwebp", r"## libwebp ([\d.]+)", "third_party/libwebp/src/dec/vp8i_dec.h", ("DEC_MAJ_VERSION", "DEC_MIN_VERSION", "DEC_REV_VERSION")),
    ("BoringSSL", r"## BoringSSL ([\d.]+)", "third_party/boringssl/NEBULA-PIN.txt", r"(?m)^release\s+(\S+)"),
    ("bcdec", r"version macros\s+([\d.]+)", "third_party/bcdec/bcdec.h", ("BCDEC_VERSION_MAJOR", "BCDEC_VERSION_MINOR")),
)


def versions(tree, text):
    """A line for each version the notices state that the vendored file does not say, or do not state at all."""
    found = []
    for what, said, name, words in VERSIONS:
        path = tree / name
        if not path.is_file():
            continue
        source = path.read_text(encoding="utf-8", errors="replace")
        if isinstance(words, tuple):
            parts = [re.search(r"#\s*define\s+%s\s+(\d+)" % macro, source) for macro in words]
            have = ".".join(part.group(1) for part in parts) if all(parts) else None
        else:
            match = re.search(words, source)
            have = match.group(1) if match else None
        stated = re.search(said, text)
        if have is None:
            found.append("notices: %s: no version of %s found in it" % (name, what))
        elif stated is None:
            found.append("notices: %s states no version of %s (%s says %s)" % (NOTICES, what, name, have))
        elif stated.group(1).rstrip(".") != have:
            found.append("notices: %s says %s %s, %s says %s" % (NOTICES, what, stated.group(1).rstrip("."), name, have))
    return found


def notices(tree, say=print):
    tree = pathlib.Path(tree)
    path = tree / NOTICES
    if not path.is_file():
        return ["notices: %s is missing" % NOTICES]
    text = path.read_text(encoding="utf-8")
    plain = text.lower()
    found = []
    files = tracked(tree, ("third_party",))
    for name in files:
        if LICENSE_NAME.match(name.rsplit("/", 1)[-1]) and not INNER.match(name) and name not in text:
            found.append("notices: %s: no section of %s names this license file" % (name, NOTICES))
    present = set(files)
    for name in sorted(set(NAMED_LICENSE.findall(text))):
        if LICENSE_NAME.match(name.rsplit("/", 1)[-1]) and name not in present:
            found.append("notices: %s names %s, which is not in the tree" % (NOTICES, name))
    for name in ["CMakeLists.txt", *[n for n in tracked(tree, ("cmake", "native/CMakeLists.txt", "tools/nrd_plugin")) if n.endswith((".cmake", ".txt"))]]:
        if not (tree / name).is_file():
            continue
        for number, line in enumerate((tree / name).read_text(encoding="utf-8", errors="replace").splitlines(), 1):
            for url in FETCHED.findall(line.split("#", 1)[0]):
                what = project(url)
                if CALLED.get(what, what).lower() not in plain:
                    found.append("notices: %s:%d: the build fetches %s, which %s does not name" % (name, number, what, NOTICES))
    vendor = tree / "runtime/src/vendor_download.cpp"
    if vendor.is_file():
        # The denoiser's addresses stand in the table beside it (tools/nrd_plugin/pack.py writes it).
        table = tree / "runtime/include/galaxy/nrd_packages.h"
        addresses = "".join(path.read_text(encoding="utf-8") for path in (vendor, table) if path.is_file())
        downloads = sorted(set(re.findall(r'"https://github\.com/([\w.-]+)/([\w.-]+)/releases/download/', addresses)))
        if not downloads:
            found.append("notices: runtime/src/vendor_download.cpp: no address of a download found in it (this check reads them)")
        for owner, what in downloads:
            if ("github.com/%s/%s" % (owner, what)).lower() not in plain:
                found.append("notices: runtime/src/vendor_download.cpp: downloads %s/%s, which %s does not name" % (owner, what, NOTICES))
    found += versions(tree, text)
    owed = set()
    for name in tracked(tree):
        if not (FONT.search(name) or name.endswith("fonts.pak")) or name.startswith(OWN_FONTS):
            continue
        place = next((p for p, _ in OWED_FONTS if name.startswith(p)), None)
        if place is not None:
            owed.add(place)
            continue
        folder = name.rsplit("/", 1)[0] if "/" in name else ""
        beside = [n for n in os.listdir(tree / folder) if re.match(r"^(?:OFL|LICEN[CS]E|COPYING)", n, re.I)]
        if not beside:
            found.append("notices: %s: a font without its license file beside it" % name)
        if folder not in text and name not in text:
            found.append("notices: %s: a font %s does not name" % (name, NOTICES))
    for place, why in OWED_FONTS:
        if place in owed:
            say("owed: %s*: a font %s does not name (%s)" % (place, NOTICES, why))
        elif (tree / "website").is_dir():
            found.append("notices: %s*: no such font any more; take its line out of OWED_FONTS (tools/verify/tier0_rules.py)" % place)
    return found


# ---- validator-doc ----

# Why the document may differ for now; empty once it has been mended.
OWED_DOC = ""


def validator_doc(tree, say=print):
    tree = pathlib.Path(tree)
    spec = importlib.util.spec_from_file_location("validator_doc", pathlib.Path(__file__).resolve().parent / "validator_doc.py")
    doc = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(doc)
    if not all((tree / name).is_file() for name in (doc.DOC, doc.TEXTS, doc.RULES, doc.SAVED)):
        return ["validator-doc: %s: not there to check" % name for name in (doc.DOC, doc.TEXTS, doc.RULES, doc.SAVED) if not (tree / name).is_file()]
    wrong = doc.differences(tree)
    rows = [line for line in wrong if line[0] != doc.FORM_ROW]
    found = ["validator-doc: %s" % what for key, what in wrong if key == doc.FORM_ROW]
    if OWED_DOC and rows:
        say("owed: %s: %d row(s) differ from the validator's (%s)" % (doc.DOC, len(rows), OWED_DOC))
    elif OWED_DOC:
        found.append("validator-doc: %s: says what the validator says; empty OWED_DOC (tools/verify/tier0_rules.py)" % doc.DOC)
    else:
        found += ["validator-doc: %s: %s: %s" % (doc.DOC, key, what) for key, what in rows]
    return found


# ---- text-fonts ----

TEXT_METRICS = "tools/disc_font_metrics.json"
TEXT_FONTS_TOOL = "tools/disc_font_metrics.py"
# Nebula ships no font of its own: the disc's fonts draw the game's text and Nebula's. These name the pak of fonts it once
# made, the argument that handed it over, their source folder and the host's service that read it.
SHIPPED_FONT = re.compile(r"nebula-fonts\.pak|--text-fonts|assets/fonts/nebula-text|\btext_font\b|NEBULA_TEXT_FONT_")
SHIPPED_PLACES = ("runtime", "native", "localization", "tools", "crates", "platform", "installer", "cmake", "assets")


def text_fonts(tree, say=print):
    tree = pathlib.Path(tree)
    found = []
    for name in tracked(tree, SHIPPED_PLACES):
        if name in OWN_FILES or name.startswith("third_party/"):
            continue
        if name.startswith("assets/fonts/nebula-text/") or name.endswith("fonts.pak"):
            found.append("text-fonts: %s: a font of Nebula's own; the disc's fonts draw every text" % name)
            continue
        if pathlib.PurePosixPath(name).suffix not in TEXT:
            continue
        text = (tree / name).read_text(encoding="utf-8", errors="replace")
        for number, line in enumerate(text.splitlines(), 1):
            if SHIPPED_FONT.search(line):
                found.append("text-fonts: %s:%d: a font of Nebula's own; the disc's fonts draw every text: %s" % (name, number, line.strip()[:80]))
    metrics, tool = (tree / TEXT_METRICS).is_file(), (tree / TEXT_FONTS_TOOL).is_file()
    if not metrics and not tool:
        say("owed: %s and %s: the disc font's measures are not in this tree yet" % (TEXT_METRICS, TEXT_FONTS_TOOL))
        return found
    if not (metrics and tool):
        return found + ["text-fonts: %s: not there, though %s is" % ((TEXT_METRICS, TEXT_FONTS_TOOL) if tool else (TEXT_FONTS_TOOL, TEXT_METRICS))]
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(tree / TEXT_FONTS_TOOL), "--check"], capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=120)
    if r.returncode == 0:
        return found
    lines = [line for line in (r.stdout + r.stderr).splitlines() if line.strip()]
    return found + ["text-fonts: %s: %s" % (TEXT_METRICS, line) for line in lines[-8:] or ["the check ended with %d" % r.returncode]]
# ---- text-fit ----

TEXT_TABLE = "localization/NebulaText.tsv"
TEXT_FIT_TOOL = "tools/settings_fit.py"


def text_fit(tree, say=print):
    tree = pathlib.Path(tree)
    table, tool = (tree / TEXT_TABLE).is_file(), (tree / TEXT_FIT_TOOL).is_file()
    if not table and not tool:
        say("owed: %s and %s: the menu's texts are not in this tree yet" % (TEXT_TABLE, TEXT_FIT_TOOL))
        return []
    if not (table and tool):
        return ["text-fit: %s: not there, though %s is" % ((TEXT_TABLE, TEXT_FIT_TOOL) if tool else (TEXT_FIT_TOOL, TEXT_TABLE))]
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(tree / TEXT_FIT_TOOL)], capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=120)
    if r.returncode == 0:
        return []
    lines = [line for line in (r.stdout + r.stderr).splitlines() if line.strip()]
    return ["text-fit: %s" % line for line in lines[-8:] or ["the check ended with %d" % r.returncode]]


# ---- text-prose ----

TEXT_PROSE_TOOL = "tools/nebula_text_prose.py"


def text_prose(tree, say=print):
    tree = pathlib.Path(tree)
    table, tool = (tree / TEXT_TABLE).is_file(), (tree / TEXT_PROSE_TOOL).is_file()
    if not table and not tool:
        say("owed: %s and %s: the menu's texts are not in this tree yet" % (TEXT_TABLE, TEXT_PROSE_TOOL))
        return []
    if not (table and tool):
        return ["text-prose: %s: not there, though %s is" % ((TEXT_TABLE, TEXT_PROSE_TOOL) if tool else (TEXT_PROSE_TOOL, TEXT_TABLE))]
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(tree / TEXT_PROSE_TOOL)], capture_output=True, text=True,
                       encoding="utf-8", errors="replace", timeout=120)
    if r.returncode == 0:
        return []
    lines = [line for line in (r.stdout + r.stderr).splitlines() if line.strip()]
    return ["text-prose: %s" % line for line in lines[-8:] or ["the check ended with %d" % r.returncode]]


RULES = {"nvidia-source": nvidia_source, "notices": notices, "validator-doc": validator_doc, "text-fonts": text_fonts,
         "text-fit": text_fit, "text-prose": text_prose}


def main(argv):
    tree = pathlib.Path(argv[1]) if len(argv) > 1 else ROOT
    found = []
    for rule in RULES.values():
        found += rule(tree)
    for line in found:
        print(line)
    print("tier0_rules: %s" % ("%d finding(s)" % len(found) if found else "every rule holds (%s)" % ", ".join(RULES)))
    return 1 if found else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv))
