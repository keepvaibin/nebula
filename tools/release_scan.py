#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The byte scanner of tools/release_check.ps1: what may not be in a release, in files and in the entries of their archives.

    release_scan.py JOB.json FINDINGS.txt

JOB.json (written by release_check.ps1): "items" [{"path", "label", "skipAt", "skipLength"}], "prefixes" (test switch names),
"allow" (literal texts let through), "termsFile" (the personal terms, one a line; read here, so that they are written nowhere else),
"lineMarkers" (tracked files: "release-check: allow" on a finding's line or the line above), "packageRules" (shipped files: the names
no release holds, and the tracer in the programs). FINDINGS.txt gets a line "<item>\\t<finding>" each, and last "scanned <items>":
without that line nothing was checked. Exit 0 when the scan ran to its end, whatever it found.

A file is read in windows of 8 MiB that overlap by 2 KiB, as bytes (ASCII and UTF-8 text) and as UTF-16 text at both byte
alignments. A zip-format file (.zip, .apk, .jar, .nupkg, .aar, .luma) and a tar file (.tar, .tar.gz, .tgz) are read as their
entries' names and unpacked contents, a PNG (by its signature) as its text chunks, since compressed bytes are arbitrary. The
windows are scanned by one process for each processor; what they find is put together in the order of the files.
Each pattern is looked for where its fixed part stands (bytes.find, a literal prefix), and matched only there.
"""
import collections
import concurrent.futures
import gzip
import hashlib
import io
import json
import mmap
import os
import pathlib
import re
import sys
import zipfile
import zlib
from array import array

CHUNK = 8 * 1024 * 1024
OVERLAP = 2048
MOST_PER_KIND = 8

TOKEN = re.compile(rb"(?:GALAXY|NEBULA)_[A-Z0-9_]+")
WIN_USER = re.compile(
    rb"(?<![A-Za-z0-9])[A-Za-z]:[\\/]{1,2}Users[\\/]{1,2}(?!(?:Public|Default|All Users|Default User)[\\/])(?![%<{$\[])"
    rb"(?!(?:user|username|name|yourname|you)[\\/])[^\\/:*?\"<>|\x00-\x1f]{1,64}[\\/]", re.I)
WIN_AT = re.compile(rb":(?=[\\/]{1,2}[Uu][Ss][Ee][Rr][Ss])")
UNIX_USER = re.compile(rb"(?<![A-Za-z0-9._~-])/(?:Users|home)/(?!(?:user|username|name|yourname|you)/)[A-Za-z0-9._-]{1,32}/")
EMAIL = re.compile(rb"(?<![A-Za-z0-9._%+-])([A-Za-z0-9._%+-]{1,64})@((?:[A-Za-z0-9-]{1,63}\.){1,4}[A-Za-z]{2,24})(?![A-Za-z0-9-])")
EMAIL_AT = re.compile(rb"@(?<=[A-Za-z0-9._%+-]@)(?=[A-Za-z0-9-]{1,63}\.[A-Za-z0-9-])")
LOCAL = frozenset(b"ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789._%+-")
MAC_SEPARATED = re.compile(rb"(?<![0-9A-Fa-f:-])[0-9A-Fa-f]{2}([:-])[0-9A-Fa-f]{2}(?:\1[0-9A-Fa-f]{2}){4}(?![0-9A-Fa-f:-])")
SEPARATED_AT = re.compile(rb":(?=[0-9A-Fa-f]{2}:[0-9A-Fa-f]{2}:)")  # on the view with every "-" turned into ":"
DASHES = bytes.maketrans(b"-", b":")
MAC_DOTTED = re.compile(rb"(?<![0-9A-Fa-f.])[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4}(?![0-9A-Fa-f.])")
DOTTED_AT = re.compile(rb"\.(?=[0-9A-Fa-f]{4}\.[0-9A-Fa-f]{4})")
MAC_BARE = re.compile(r"(?:bd_?addr|mac(?:[ _-]?addr(?:ess)?)?|bluetooth(?: address)?)\W{1,4}([0-9a-f]{12})(?![0-9a-f])", re.I)
BARE_WORDS = (b"mac", b"bdaddr", b"bd_addr", b"bluetooth")
# Latin-1 letters in lower case, as an ordinal comparison that ignores case folds them.
LOWER = bytes(c + 32 if 65 <= c <= 90 or (192 <= c <= 222 and c != 215) else c for c in range(256))
NOT_LATIN = bytes(0 if c == 0 else 255 for c in range(256))
MARKER = b"release-check: allow"

TEST_PART = re.compile(r"^(?:(?:lib)?nebula_test_extension\.[a-z]+|luma-test\.(?:dll|so|dylib)|(?:lib)?galaxy_[a-z0-9_]+_tests(?:\.exe)?)$", re.I)
GAME_FILE = re.compile(
    r"^(?:boot\.bin|bi2\.bin|fst\.bin|apploader\.img|[^/]+\.(?:arc|ast|aw|baa|bmg|bnr|brres|brstm|ciso|dol|gcz|iso|nds|pak|rarc|rel|rso|rvz|sel|szs|thp|wad|wbfs|wia))$",
    re.I)
VENDOR_PART = re.compile(r"^(?:nvngx_[a-z0-9_]+\.(?:dll|so)|sl\.[a-z0-9_.]+\.dll|libxess[a-z0-9_]*\.dll|(?:lib)?nebula_nrd\.(?:dll|so|dylib))$", re.I)
DENOISER_ARCHIVE = re.compile(r"^nebula-nrd-[a-z0-9]+\.zip!(?:lib)?nebula_nrd\.[a-z]+$")
# A program that must hold the ray tracer: the Windows programs that draw with Direct3D 12 or Vulkan, in Setup's app folder
# (start\Nebula.exe is only the starter) or as files of a folder, and the Linux program, in the archive (files/nebula) or in the AppImage.
TRACER_PROGRAM = re.compile(r"(?:> app/|^(?!start\\)(?:[^!>]*\\)?)Nebula(?:Vk)?(?:-x86-64-v2)?\.exe$|(?:!(?:[^!]*/)?files/|AppImage > )nebula$")
# Only a program built with the tracer's shaders holds it (runtime/src/render/rt/rt_shaders.cpp).
TRACER_TEXT = b"[dev-shaders] dev/rt_shaders.bin refused"
BROKEN_ZIP = (zipfile.BadZipFile, zlib.error, EOFError, NotImplementedError, RuntimeError, ValueError)


class BadTar(Exception):
    pass


class Options:
    def __init__(self, job):
        self.prefixes = tuple(p.encode() for p in job.get("prefixes") or [])
        self.allow = [a.lower() for a in job.get("allow") or []]
        self.line_markers = bool(job.get("lineMarkers"))
        self.package_rules = bool(job.get("packageRules"))
        self.terms = read_terms(job["termsFile"]) if job.get("termsFile") else []  # [(number, text)]


def read_terms(path):
    """[(the line's number among the terms, the term)]. A file that is not ASCII and could be read two ways gives both."""
    data = pathlib.Path(path).read_bytes()
    if data[:2] in (b"\xff\xfe", b"\xfe\xff"):
        texts = [data.decode("utf-16")]
    else:
        try:
            texts = [data.decode("utf-8-sig")]
            if not data.isascii():
                texts.append(data.decode("cp1252", "replace"))
        except UnicodeDecodeError:
            texts = [data.decode("cp1252", "replace")]
    out = []
    for text in texts:
        for number, term in enumerate((t.strip() for t in text.splitlines() if t.strip()), 1):
            if (number, term) not in out:
                out.append((number, term))
    return out


def units(data):
    """UTF-16 data as one character for each two bytes, as .NET holds it."""
    return "".join(map(chr, array("H", data)))


def latin_view(data, align):
    """The units of UTF-16 text at this alignment as one byte each: those past Latin-1 as 0xFF."""
    part = data[align:align + ((len(data) - align) & ~1)]
    low, high = part[0::2], part[1::2]
    if high.count(0) == len(high):
        return low
    mask = high.translate(NOT_LATIN)
    return (int.from_bytes(low, "little") | int.from_bytes(mask, "little")).to_bytes(len(low), "little")


def found(view, needle):
    at = view.find(needle)
    while at >= 0:
        yield at
        at = view.find(needle, at + 1)


def matches(pattern, view, starts):
    """pattern's matches at these places, one after the other as a search of the whole view gives them."""
    end = 0
    for start in starts:
        if start >= end:
            m = pattern.match(view, start)
            if m:
                end = m.end()
                yield m


def mail_starts(view):
    for m in EMAIL_AT.finditer(view):
        at = m.start()
        start = at
        while start > 0 and at - start < 65 and view[start - 1] in LOCAL:
            start -= 1
        yield start


def marked(view, index):
    """A tracked file marks a test's made-up text where it is written: the marker on the finding's line or the line above."""
    start = view.rfind(b"\n", 0, index + 1) + 1
    above = view.rfind(b"\n", 0, start - 1) + 1 if start >= 2 else 0
    end = view.find(b"\n", index)
    return view.find(MARKER, above, end if end >= 0 else len(view)) >= 0


def license_text(label):
    """A license text names its authors: the shipped copy of what docs/licenses/ and third_party/ hold in the repository."""
    name = label[label.rfind("!") + 1:].replace("\\", "/").lower()
    inside = name.rfind("> ")
    if inside >= 0:
        name = name[inside + 2:]
    if "/licenses/" in name or name.startswith("licenses/"):
        return True
    return name[name.rfind("/") + 1:].startswith(("license", "licence", "notice", "copying", "third-party-notices"))


def same(value):
    digits = re.sub(rb"[^0-9A-Fa-f]", b"", value).lower()
    return all(digits[i:i + 2] == digits[:2] for i in range(2, len(digits), 2))


def binary_email(m, view):
    """A one-letter name glued to a control byte is binary data; a name right after another "@" is part of a decorated C++ name."""
    at = m.start()
    if at > 0 and view[at - 1:at] == b"@":
        return True
    if len(m.group(1)) != 1 or at == 0:
        return False
    before = view[at - 1]
    if before in (9, 10, 13):
        # A line's start, or a byte of code of that value: no text holds the other control bytes just before it.
        return any(0 < c < 32 and c not in (9, 10, 13) for c in view[max(0, at - 9):at - 1])
    if before < 32:
        return True
    # After a byte that is not ASCII, with no readable text before it, it is compressed or hashed data.
    return before > 126 and sum(32 <= c <= 126 for c in view[max(0, at - 9):at - 1]) < 7


def email_allowed(local, domain):
    local, domain = local.lower(), domain.lower()
    if domain == b"users.noreply.github.com" or (domain == b"github.com" and local in (b"noreply", b"git")):
        return True
    if domain in (b"example.com", b"example.org", b"example.net") or re.match(rb"[0-9]+x\.", domain):
        return True
    # NASM's name for a macro's own label ("..@900.end"): the Mac program's symbol table keeps them.
    return local == b".." and re.match(rb"[0-9]+\.[a-z]+$", domain) is not None


def scan_view(view, raw, text, wide, label_is_license, markers, o, limit, out):
    """One reading of a window: `view` one byte a character, `raw(a, b)` the characters themselves, `text()` all of them,
    `wide` whether they are UTF-16 (a term is looked for as it is, else as its UTF-8 bytes). Matches that start at or after
    `limit` (in characters) are the next window's."""
    def add(kind, shown, at, value):
        out.append((kind, shown, at, value))

    def kept(m):
        return m.start() < limit and not (markers and marked(view, m.start()))

    for m in matches(TOKEN, view, sorted([*found(view, b"GALAXY_"), *found(view, b"NEBULA_")])):
        if m.start() < limit and m.group().startswith(o.prefixes or (b"\0",)):
            add("test switch", m.group().decode(), m.start(), m.group().decode())
    for m in matches(WIN_USER, view, (a.start() - 1 for a in WIN_AT.finditer(view) if a.start() > 0)):
        if kept(m):
            value = raw(m.start(), m.end())
            at = value.lower().find("users") + 5
            while at < len(value) and value[at] in "\\/":
                at += 1
            add("user path", value[:at] + "***", m.start(), value)
    for m in matches(UNIX_USER, view, sorted([*found(view, b"/Users/"), *found(view, b"/home/")])):
        if kept(m):
            value = m.group().decode()
            add("user path", value[:value.index("/", 1) + 1] + "***", m.start(), value)
    for m in matches(EMAIL, view, mail_starts(view)):
        if kept(m) and not (email_allowed(m.group(1), m.group(2)) or binary_email(m, view) or label_is_license):
            add("e-mail address", "***@" + m.group(2).decode(), m.start(), m.group().decode())
    for m in matches(MAC_SEPARATED, view, (a.start() - 2 for a in SEPARATED_AT.finditer(view.translate(DASHES)) if a.start() >= 2)):
        if kept(m) and not same(m.group()):
            add("MAC address", "*** (%d chars)" % len(m.group()), m.start(), m.group().decode())
    for m in matches(MAC_DOTTED, view, (a.start() - 4 for a in DOTTED_AT.finditer(view) if a.start() >= 4)):
        if kept(m) and not same(m.group()) and re.search(rb"[A-Fa-f]", m.group()):
            add("MAC address", "*** (%d chars)" % len(m.group()), m.start(), m.group().decode())
    low = view.lower()
    end = 0
    for start in sorted(p for word in BARE_WORDS for p in found(low, word)):
        if start < end or start >= limit:
            continue
        piece = raw(start, min(len(view), start + 64))
        m = MAC_BARE.match(piece)
        if m:
            end = start + m.end()
            if not same(m.group(1).encode()) and not (markers and marked(view, start)):
                add("MAC address", "*** (%d chars)" % m.end(), start, m.group())
    if not o.terms:
        return
    folded = view.translate(LOWER)
    for number, term in o.terms:
        shown = "term %d of private-terms.txt" % number
        if wide and max(term) > "\xff":
            needle, haystack = term.lower(), text().lower()
        else:
            needle = (term.encode("latin-1") if wide else term.encode("utf-8")).translate(LOWER)
            haystack = folded
        at = haystack.find(needle)
        while at >= 0:
            # A unit past Latin-1 stands as 0xFF in the view: ask the characters themselves.
            if at < limit and (not wide or raw(at, at + len(term)).lower() == term.lower()):
                add("personal term", shown, at, term)
            at = haystack.find(needle, at + len(needle))


def scan_window(data, base, limit, label_is_license, tracer, markers, o):
    """([(kind, shown, offset, value)], whether the tracer's text is here) of one window of a file."""
    out = []
    one = []
    scan_view(data, lambda a, b: data[a:b].decode("latin-1"), lambda: data.decode("latin-1"), False, label_is_license, markers, o, limit, one)
    out += [(kind, shown, base + at, value) for kind, shown, at, value in one]
    for align in (0, 1):
        if len(data) - align < 2:
            continue
        view = latin_view(data, align)
        one = []
        scan_view(view, lambda a, b: units(data[align + 2 * a:align + 2 * min(b, len(view))]),
                  lambda: units(data[align:align + 2 * len(view)]), True, label_is_license, markers, o, (limit - align + 1) // 2, one)
        out += [(kind, shown, base + align + 2 * at, value) for kind, shown, at, value in one]
    return out, bool(tracer) and TRACER_TEXT in data


def scan_name(name, o):
    """An entry's name (or a link's target), which is text already."""
    view = name.encode("latin-1", "replace") if all(c <= "\xff" for c in name) else bytes(ord(c) if c <= "\xff" else 255 for c in name)
    out = []
    scan_view(view, lambda a, b: name[a:b], lambda: name, True, False, False, o, len(name), out)
    return out


def scan_batch(batch, o):
    """[scan_window's answer] of each spec: (data or (path, start, length, skipAt, skipLength), base, limit, license, tracer, markers)."""
    out = []
    for source, base, limit, is_license, tracer, markers in batch:
        if isinstance(source, tuple):
            path, start, length, skip_at, skip_length = source
            with open(path, "rb") as f, mmap.mmap(f.fileno(), 0, access=mmap.ACCESS_READ) as m:
                source = m[start:start + length]
            a, b = max(skip_at, start) - start, min(skip_at + skip_length, start + length) - start
            if b > a:
                source = source[:a] + bytes(b - a) + source[b:]
        out.append(scan_window(source, base, limit, is_license, tracer, markers, o))
    return out


# ---- the files and the archives: a stream of what is said and what is scanned, in order ------------------------------------
# ("say", text), ("window", scope, spec), ("found", scope, [findings]), ("end", scope); a scope is [label, tracer wanted, counts, more].

def scope(label, tracer=False, more=True):
    return [label, tracer, {}, more]


def name_fault(name, label, o):
    """A file that may not be in a release by its name alone; `name` is a path or an archive entry's name."""
    file = name.replace("\\", "/").rstrip("/")
    file = file[file.rfind("/") + 1:]
    if TEST_PART.search(file):
        kind = "a test part: tests attach it, a release never holds it"
    elif GAME_FILE.search(file):
        kind = "a Nintendo game file by its name: no release holds the game's data"
    elif VENDOR_PART.search(file) and not DENOISER_ARCHIVE.search(label):
        kind = "a library of NVIDIA's or Intel's: players download it, a package never holds it"
    else:
        return None
    if any(a in name.lower() for a in o.allow):
        return None
    return label + ": " + kind


def is_zip(name):
    return name.lower().endswith((".zip", ".apk", ".jar", ".nupkg", ".aar", ".luma"))


def is_tar(name):
    return name.lower().endswith((".tar.gz", ".tgz", ".tar"))


def read_exactly(stream, size):
    parts, got = [], 0
    while got < size:
        piece = stream.read(size - got)
        if not piece:
            break
        parts.append(piece)
        got += len(piece)
    return b"".join(parts)


def windows(stream, label, o):
    """The windows of a stream's bytes."""
    s = scope(label, o.package_rules and TRACER_PROGRAM.search(label) is not None)
    is_license, markers = license_text(label), o.line_markers
    carry, base = b"", 0
    while True:
        data = carry + read_exactly(stream, CHUNK + OVERLAP - len(carry))
        if not data:
            break
        last = len(data) < CHUNK + OVERLAP
        yield "window", s, (data, base, len(data) if last else len(data) - OVERLAP, is_license, s[1], markers)
        if last:
            break
        carry = data[-OVERLAP:]
        base += len(data) - OVERLAP
    yield "end", s


def scan_stream(stream, seekable, label, o, depth):
    if depth < 2 and seekable and is_zip(label):
        if (yield from scan_zip(stream, label, o, depth)):
            return
    if depth < 2 and is_tar(label):
        if (yield from scan_tar(stream, seekable, label, o, depth)):
            return
    if not seekable:
        stream = io.BufferedReader(Plain(stream), 1 << 16)
    head = stream.peek(8)[:8] if hasattr(stream, "peek") else peek(stream)
    if label.lower().endswith(".png") or (seekable and head == b"\x89PNG\r\n\x1a\n"):
        data = stream.read()
        if data[:4] == b"\x89PNG":
            yield from scan_png(data, label, o)
            return
        stream = io.BytesIO(data)
    elif head[:4] in (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf"):
        data = bytearray(stream.read())
        page_sums_as_zeros(data)
        stream = io.BytesIO(data)
    yield from windows(stream, label, o)


def peek(stream):
    at = stream.tell()
    head = read_exactly(stream, 8)
    stream.seek(at)
    return head


class Plain(io.RawIOBase):
    """A stream that only reads, so that its head can be looked at."""

    def __init__(self, inner):
        self.inner = inner

    def readable(self):
        return True

    def readinto(self, into):
        data = self.inner.read(len(into))
        into[:len(data)] = data
        return len(data)


def names(name, label, o, own):
    """An entry's name as a text, and whether it may be in a release at all."""
    yield "found", own, scan_name(name, o)
    fault = name_fault(name, label, o) if o.package_rules else None
    if fault:
        yield "say", fault


def scan_zip(stream, label, o, depth):
    """Each entry's name, then its unpacked contents; False when the file does not open as a zip archive."""
    stream.seek(0)
    try:
        with zipfile.ZipFile(stream) as archive:
            for entry in archive.infolist():
                name = entry.orig_filename
                if not entry.flag_bits & 0x800:  # read as UTF-8, as a name without the mark is
                    name = name.encode("cp437").decode("utf-8", "replace")
                own = scope(label + "!" + name + " (its name)", more=False)
                yield from names(name, label + "!" + name, o, own)
                if entry.file_size == 0:
                    continue
                with archive.open(entry) as inner:
                    if is_zip(name):
                        yield from scan_stream(io.BytesIO(inner.read()), True, label + "!" + name, o, depth + 1)
                    else:
                        yield from scan_stream(inner, False, label + "!" + name, o, depth + 1)
        return True
    except BROKEN_ZIP:
        yield "say", label + ": an archive that could not be opened, its bytes were read as they are"
        stream.seek(0)
        return False


def field(block, at, length):
    return block[at:at + length].split(b"\0")[0].decode("utf-8", "replace")


def number(block, at, length):
    """A header's number: octal digits, or GNU's base-256 form (the top bit of its first byte set) for a large size."""
    if block[at] & 0x80:
        return int.from_bytes(bytes([block[at] & 0x7F]) + block[at + 1:at + length], "big")
    text = field(block, at, length).strip(" \0")
    if not all(c in "01234567" for c in text):
        raise BadTar("a header's number is not octal")
    return int(text, 8) if text else 0


class Entry:
    """A tar entry's bytes, at most its size, read from the archive's stream."""

    def __init__(self, inner, size):
        self.inner, self.left = inner, size

    def read(self, size=-1):
        if self.left <= 0:
            return b""
        piece = self.inner.read(self.left if size is None or size < 0 else min(size, self.left))
        if not piece:
            raise BadTar("the archive ends inside an entry")
        self.left -= len(piece)
        return piece


def skip(stream, count):
    while count > 0:
        piece = stream.read(min(1 << 20, count))
        if not piece:
            raise BadTar("the archive ends inside an entry")
        count -= len(piece)


def scan_tar(stream, seekable, label, o, depth):
    """Each entry's name (and a link's target), then its contents; False when the file does not read as a tar archive, plain or
    gzip-compressed. GNU long names (L) and POSIX extended headers' paths (x) name the entry after them."""
    start = stream.tell() if seekable else -1
    try:
        tar = gzip.GzipFile(fileobj=stream, mode="rb") if label.lower().endswith((".gz", ".tgz")) else stream
        next_name, entries = None, 0
        while True:
            block = read_exactly(tar, 512)
            if not block:
                break
            if len(block) != 512:
                raise BadTar("the archive ends inside a header")
            if not any(block):
                break
            if number(block, 148, 8) != sum(block[:148]) + 8 * 32 + sum(block[156:]):
                raise BadTar("a header's checksum does not match")
            entries += 1
            name = field(block, 0, 100)
            if field(block, 257, 5) == "ustar" and field(block, 345, 155):
                name = field(block, 345, 155) + "/" + name
            if next_name is not None:
                name, next_name = next_name, None
            size = number(block, 124, 12)
            kind = chr(block[156])
            padding = (512 - size % 512) % 512
            if kind in "LxgK":
                if size > 1 << 20:
                    raise BadTar("a long name or extended header of %d bytes" % size)
                data = read_exactly(tar, size)
                if len(data) != size:
                    raise BadTar("the archive ends inside a header's data")
                skip(tar, padding)
                if kind == "L":
                    next_name = field(data, 0, len(data))
                if kind == "x":
                    for record in data.decode("utf-8", "replace").split("\n"):
                        said = record.partition(" ")[2]
                        if said.startswith("path="):
                            next_name = said[5:]
                continue
            own = scope(label + "!" + name + " (its name)", more=False)
            yield from names(name, label + "!" + name, o, own)
            if kind in "12":
                yield "found", scope(label + "!" + name + " (its link)", more=False), scan_name(field(block, 157, 100), o)
            if kind in "0\x007" and size > 0:
                if size <= 64 * 1024 * 1024:
                    data = read_exactly(tar, size)
                    if len(data) != size:
                        raise BadTar("the archive ends inside an entry")
                    # Small enough to hold: a zip or a PNG inside is read as one, which needs a seekable stream.
                    yield from scan_stream(io.BytesIO(data), True, label + "!" + name, o, depth + 1)
                else:
                    entry = Entry(tar, size)
                    yield from scan_stream(entry, False, label + "!" + name, o, depth + 1)
                    skip(entry, entry.left)
            else:
                skip(tar, size)
            skip(tar, padding)
        if entries == 0:
            raise BadTar("no entry")
        return True
    except (BadTar, gzip.BadGzipFile, zlib.error, EOFError) as wrong:
        yield "say", "%s: a tar archive that could not be read (%s), its bytes were read as they are" % (label, wrong)
        if start >= 0:
            stream.seek(start)
        return False


# ---- A PNG's text chunks (tEXt, and zTXt and iTXt unpacked), where a name or path would be --------------------------------
def scan_png(data, label, o):
    at = 8
    own = {}
    while at + 12 <= len(data):
        length = int.from_bytes(data[at:at + 4], "big")
        if at + 12 + length > len(data):
            break
        kind = data[at + 4:at + 8]
        start = at + 8
        text = data[start:start + length] if kind == b"tEXt" else chunk_text(kind, data[start:start + length]) if kind in (b"zTXt", b"iTXt") else None
        if text is not None:
            s = [label + " (" + kind.decode() + ")", False, own, False]
            yield "window", s, (text, start, len(text), license_text(s[0]), False, o.line_markers)
        if kind == b"IEND":
            break
        at = start + length + 4


def chunk_text(kind, chunk):
    """A zTXt or iTXt chunk's keyword and text, the text unpacked when the chunk holds it compressed."""
    nul = chunk.find(b"\0")
    if nul < 0:
        return chunk
    if kind == b"zTXt":
        compressed, at = True, nul + 2
    else:
        compressed, at = nul + 1 < len(chunk) and chunk[nul + 1] != 0, nul + 3
        for _ in range(2):  # the language tag and translated keyword, each ending in 0
            zero = chunk.find(b"\0", at) if at < len(chunk) else -1
            at = len(chunk) if zero < 0 else zero + 1
    body = chunk[min(at, len(chunk)):]
    if compressed and len(body) >= 2:
        try:
            body = zlib.decompressobj(-15).decompress(body[2:])
        except zlib.error:
            pass  # as it is, so nothing goes unread
    return chunk[:nul] + b" " + body


# ---- A Mac program's code signature holds the sum of each of the program's pages: bytes like any others, among which chance
# puts what reads as an address. An entry that is its page's sum is read as zeros, as nobody can write a text into one.
def big(b, at):
    return int.from_bytes(b[at:at + 4], "big")


def little(b, at):
    return int.from_bytes(b[at:at + 4], "little")


def page_sums_as_zeros(b):
    length = len(b)
    magic = big(b, 0)
    if magic not in (0xCAFEBABE, 0xCAFEBABF):
        program_sums(b, 0, length)
        return
    wide = magic == 0xCAFEBABF
    step = 32 if wide else 20
    if length < 8:
        return
    at = 8
    for i in range(min(big(b, 4), 16)):
        if at + step > length:
            break
        if not (wide and (big(b, at + 8) or big(b, at + 16))):
            program_sums(b, big(b, at + (12 if wide else 8)), big(b, at + (20 if wide else 12)))
        at += step


def program_sums(b, start, size):
    """One processor's program: its load commands name where the signature lies."""
    if size < 32 or start > len(b) - size:
        return
    magic = big(b, start)
    if magic not in (0xCFFAEDFE, 0xCEFAEDFE):
        return
    end = start + size
    at = start + (32 if magic == 0xCFFAEDFE else 28)
    for _ in range(little(b, start + 16)):
        if at + 16 > end:
            break
        count = little(b, at + 4)
        if count < 8:
            return
        if little(b, at) == 0x1D:
            signature_sums(b, start, end, start + little(b, at + 8), little(b, at + 12))
        at += count


def signature_sums(b, start, end, at, size):
    stop = at + size
    if size < 12 or stop > end or big(b, at) != 0xFADE0CC0:
        return
    for i in range(big(b, at + 8)):
        if at + 20 + 8 * i > stop:
            break
        d = at + big(b, at + 16 + 8 * i)  # a code directory: the pages' sums by one algorithm
        if d + 64 > stop or big(b, d) != 0xFADE0C02:
            continue
        sums, limit, pages = d + big(b, d + 16), big(b, d + 32), big(b, d + 28)
        width, kind, shift = b[d + 36], b[d + 37], b[d + 39]
        if big(b, d + 8) >= 0x20300 and big(b, d + 56) != 0:
            continue  # a program past 4 GB
        if limit > at - start or shift > 24 or (kind, width) not in ((1, 20), (2, 32), (3, 20), (4, 48)):
            continue
        page = limit if shift == 0 else 1 << shift
        algorithm = hashlib.sha1 if kind == 1 else hashlib.sha384 if kind == 4 else hashlib.sha256
        n = 0
        while n < pages and n * page < limit and sums + (n + 1) * width <= stop:
            own = algorithm(b[start + n * page:start + n * page + min(page, limit - n * page)]).digest()[:width]
            entry = sums + n * width
            if len(own) == width and own == bytes(b[entry:entry + width]):
                b[entry:entry + width] = bytes(width)
            n += 1


def scan_item(item, o):
    path, label = item["path"], item["label"]
    skip_at, skip_length = item.get("skipAt") or 0, item.get("skipLength") or 0
    if o.package_rules:
        fault = name_fault(os.path.basename(path), label, o)
        if fault:
            yield "say", fault
    size = os.path.getsize(path)
    with open(path, "rb") as f:
        head = f.read(8)
        macho = head[:4] in (b"\xcf\xfa\xed\xfe", b"\xce\xfa\xed\xfe", b"\xca\xfe\xba\xbe", b"\xca\xfe\xba\xbf")
        archive = is_zip(label) or is_tar(label) or label.lower().endswith(".png") or head == b"\x89PNG\r\n\x1a\n"
        if archive or macho:
            f.seek(0)
            if skip_length:
                data = bytearray(f.read())
                data[skip_at:skip_at + skip_length] = bytes(skip_length)
                yield from scan_stream(io.BytesIO(data), True, label, o, 0)
            else:
                yield from scan_stream(f, True, label, o, 0)
            return
    # A file as its bytes: each process reads its own windows of it.
    s = scope(label, o.package_rules and TRACER_PROGRAM.search(label) is not None)
    start = 0
    while start < size:
        length = min(CHUNK + OVERLAP, size - start)
        last = length < CHUNK + OVERLAP
        yield "window", s, ((path, start, length, skip_at, skip_length), start, length if last else length - OVERLAP,
                            license_text(label), s[1], o.line_markers)
        if last:
            break
        start += CHUNK
    yield "end", s


class Findings:
    """What was found, in order; at most MOST_PER_KIND of a kind for each file are written out."""

    def __init__(self, o):
        self.o, self.lines = o, []

    def add(self, item, s, found_here):
        label, _, counts, _ = s
        for kind, shown, offset, value in found_here:
            if any(a in value.lower() for a in self.o.allow):
                continue
            count = counts.get(kind, 0)
            counts[kind] = count + 1
            if count < MOST_PER_KIND:
                self.lines.append((item, "%s: %s at 0x%x (%s)" % (label, kind, offset, shown)))

    def end(self, item, s):
        label, tracer, counts, more = s
        if tracer:
            self.lines.append((item, label + ": holds no ray tracer: it was built without the tracer's shaders"))
        if more:
            self.lines += [(item, "%s: %s: %d more" % (label, kind, n - MOST_PER_KIND)) for kind, n in counts.items() if n > MOST_PER_KIND]


def scan(job, processes=None):
    """[(item, finding)] of a job."""
    o = Options(job)
    out = Findings(o)
    processes = processes or min(os.cpu_count() or 1, 16)
    sent = collections.deque()  # (a batch's answers, or None; its events in the files' order; the bytes it holds)
    events, batch, batch_bytes, waiting = [], [], 0, 0

    def drain(most):
        nonlocal waiting
        while sent and waiting > most:
            future, happened, held = sent.popleft()
            answers = iter(future.result() if future else ())
            for event in happened:
                if event[0] == "say":
                    out.lines.append((event[1], event[2]))
                elif event[0] == "found":
                    out.add(event[1], event[2], event[3])
                elif event[0] == "end":
                    out.end(event[1], event[2])
                else:
                    found_here, tracer = next(answers)
                    if tracer:
                        event[2][1] = False
                    out.add(event[1], event[2], found_here)
            waiting -= held

    with concurrent.futures.ProcessPoolExecutor(processes) as pool:
        def send():
            nonlocal events, batch, batch_bytes, waiting
            # A batch without a window counts as a byte, so that drain takes it too.
            held = batch_bytes + 1
            sent.append((pool.submit(scan_batch, batch, o) if batch else None, events, held))
            waiting += held
            events, batch, batch_bytes = [], [], 0
            drain(256 << 20)

        for item, entry in enumerate(job["items"]):
            for event in scan_item(entry, o):
                events.append((event[0], item, *event[1:]))
                if event[0] == "window":
                    source = event[2][0]
                    batch.append(event[2])
                    batch_bytes += source[2] if isinstance(source, tuple) else len(source)
                if batch_bytes >= 4 << 20 or len(batch) >= 64 or len(events) >= 4096:
                    send()
        send()
        drain(0)
    return out.lines


def main(argv):
    if len(argv) != 2:
        sys.exit(__doc__)
    job = json.loads(pathlib.Path(argv[0]).read_text(encoding="utf-8-sig"))
    lines = scan(job)
    with open(argv[1], "w", encoding="utf-8", newline="\n") as f:
        for item, line in lines:
            f.write("%d\t%s\n" % (item, line.replace("\r", " ").replace("\n", " ")))
        f.write("scanned %d\n" % len(job["items"]))
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
