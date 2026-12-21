#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""verdict.py: whether a candidate passed, read from what its runs left and from nothing a runner claims about itself as a whole.

    verdict.py freeze --manifest CASES.json --require REQUIRE.json --out FROZEN.json     the cases, sealed before the first run
    verdict.py judge  --frozen FROZEN.json --seal SEAL --require REQUIRE.json --results FOLDER --out VERDICT.json
    verdict.py harness|ctest|gate FILE                                                   one old result, judged alone

`freeze` prints the seal, the hash of the frozen file. A run gets it as NEBULA_MANIFEST_SEAL and writes it into its result, so a result
of another candidate or another day cannot answer for this one. REQUIRE.json is the release's own list, kept apart from the cases:
{"schema": "nebula-require/1", "ids": [ids that must be there], "cells": [{"target": .., "renderer": .., any mode or fact}]}. A cell asks
for at least one required case of that kind, so a suite item, a renderer or a pack taken out of the cases is found.

Green needs, for every case, exactly `runs` attempts (1 when not given), each of which passed, whole, from this candidate, on the machine
and in the mode the case names, with its evidence beside it. Everything else is red with a reason. There is no third answer, no word
that sets a failure aside, and no count that is compared with itself. An attempt that never started the game (`env`, `not-run`) is listed
and set aside: a later one may answer, and nothing it saw is lost.

A runner is one of luma_test, mod_tests, ctest (the case's `tests` names every test its ctest.xml must hold) and command. A case of a game
names its programs, its files and its adapter. What is judged must be listed in `artifacts`, so that its hash and its age are looked at.

A case's `expect` says what its evidence must show (every part may be left out):
    facts      {name: value}: what `observed` must hold beside the case's mode, renderer and target
    pictures   {"names": [..], "size": [w, h], "border": true when a picture may end in one flat colour}
    frames     {"count", "max_gap_ms", "rate", "camera_moves"}: read from frames.tsv, one row a picture shown:
               present, step, t_ms, picture (hash of the pixels), camera (hash of the matrix), generated (0 or 1)

Exit codes: 0 green, 1 red, 2 nothing could be judged.
"""
import argparse
import hashlib
import io
import json
import math
import os
import pathlib
import re
import sys
import xml.etree.ElementTree as ET
import zlib

MANIFEST, RESULT, REQUIRE, VERDICT = "nebula-manifest/1", "nebula-result/1", "nebula-require/1", "nebula-verdict/1"
NEVER_STARTED = ("env", "not-run")
HARNESS = ("luma_test", "mod_tests")
RUNNERS = (*HARNESS, "ctest", "command")        # `command`: a program whose exit code and files are all there is
HEX40, HEX64 = re.compile(r"[0-9a-f]{40}"), re.compile(r"[0-9a-f]{64}")
SPANS = ("request", "grant", "launch", "frame_zero", "first_fact", "end", "released", "verdict")
FRAMES = ("present", "step", "t_ms", "picture", "camera", "generated")
EDGE = 2        # rows or columns of one flat colour at an edge that make a picture a clipped one


class Bad(Exception):
    """What cannot be read is red, with these words."""


def load(path):
    """A JSON file, strictly: no number that is not finite and no key given twice."""
    def no(word):
        raise Bad("%s holds %s, which is no number" % (pathlib.Path(path).name, word))

    def number(text):
        value = float(text)
        return value if math.isfinite(value) else no(text)

    def once(pairs):
        out = dict(pairs)
        if len(out) != len(pairs):
            raise Bad("%s gives a key twice" % pathlib.Path(path).name)
        return out
    try:
        value = json.loads(pathlib.Path(path).read_text(encoding="utf-8"), parse_constant=no, parse_float=number, object_pairs_hook=once)
    except (OSError, ValueError) as e:
        raise Bad("%s cannot be read: %s" % (pathlib.Path(path).name, e)) from None
    if not isinstance(value, dict):
        raise Bad("%s is not an object" % pathlib.Path(path).name)
    return value


def sha(path):
    with open(path, "rb") as f:
        return hashlib.file_digest(f, "sha256").hexdigest()


# The cases ---------------------------------------------------------------------------------------------------------------------------


def cell_of(case):
    return {"target": case.get("target"), "renderer": case.get("renderer"), **case.get("mode", {}), **case.get("expect", {}).get("facts", {})}


def judged_files(case):
    """The files this tool reads for a case."""
    expect = case.get("expect", {})
    out = set(expect.get("pictures", {}).get("names") or ())
    out |= {"frames.tsv"} if "frames" in expect else set()
    out |= {"result.json", "run.log", "test.json"} if case.get("runner") in HARNESS else set()
    return out | ({"ctest.xml"} if case.get("runner") == "ctest" else set())


def manifest_faults(m, require):
    """What is wrong with the cases before any run."""
    out = []
    if m.get("schema") != MANIFEST or require.get("schema") != REQUIRE:
        return ["the cases or the release's list are of another form"]
    candidate = m.get("candidate") or {}
    if not HEX40.fullmatch(str(candidate.get("commit"))):
        out.append("the candidate is not named by its whole commit")
    if candidate.get("dirty") is not False:
        out.append("the candidate is not a clean commit")
    cases = m.get("cases") or []
    if not cases:
        out.append("there is no case")
    if not require.get("ids") and not require.get("cells"):
        out.append("the release's list asks for nothing")
    ids = [c.get("id") for c in cases]
    out += ["%s: there is more than one case of this name" % i for i in sorted({str(i) for i in ids if ids.count(i) > 1})]
    for c in cases:
        for field in ("id", "target", "runner"):
            if not isinstance(c.get(field), str) or not c[field]:
                out.append("%s: no %s" % (c.get("id"), field))
        if c.get("target") != "host" and not c.get("renderer"):
            out.append("%s: no renderer" % c.get("id"))
        if c.get("runner") not in RUNNERS:
            out.append("%s: this tool reads no runner %s" % (c.get("id"), c.get("runner")))
        unlisted = sorted(judged_files(c) - set(c.get("artifacts") or []))
        if unlisted or not c.get("artifacts"):
            out.append("%s: artifacts does not list %s" % (c.get("id"), ", ".join(unlisted) or "anything"))
        if c.get("runner") == "ctest" and not c.get("tests"):
            out.append("%s: it names no test" % c.get("id"))
        if c.get("runner") in HARNESS:
            if not c.get("builds"):
                out.append("%s: it names no program" % c.get("id"))
            if not c.get("expect", {}).get("facts", {}).get("adapter"):
                out.append("%s: it names no adapter" % c.get("id"))
        if not isinstance(c.get("runs", 1), int) or c.get("runs", 1) < 1:
            out.append("%s: runs is not a count" % c.get("id"))
        out += ["%s: needs %s, which is no case" % (c.get("id"), n) for n in c.get("needs", []) if n not in ids]
        for name, value in (c.get("builds") or {}).items():
            if not HEX64.fullmatch(str(value)):
                out.append("%s: %s is not named by its whole SHA-256" % (c.get("id"), name))
    needed = {c.get("id") for c in cases if c.get("required") is True}
    out += ["%s: the release asks for it and it is not a required case" % i for i in require.get("ids", []) if i not in needed]
    if any(not cell for cell in require.get("cells", [])):
        out.append("a cell of the release's list asks for nothing")
    for cell in require.get("cells", []):
        if not any(all(cell_of(c).get(k) == v for k, v in cell.items()) for c in cases if c.get("required") is True):
            out.append("no required case of the kind %s" % json.dumps(cell, sort_keys=True))
    return out


# Evidence ----------------------------------------------------------------------------------------------------------------------------


def png_lines(data):
    """(width, height, channels, filtered rows) of an 8-bit PNG: every part whole by its check, and as many rows as it names."""
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise Bad("is not a PNG")
    at, body, head, ended = 8, [], None, False
    while at < len(data):
        size, kind = int.from_bytes(data[at:at + 4], "big"), data[at + 4:at + 8]
        part, check = data[at + 8:at + 8 + size], data[at + 8 + size:at + 12 + size]
        if len(part) != size or zlib.crc32(kind + part) != int.from_bytes(check, "big") or len(check) != 4:
            raise Bad("is cut short or damaged")
        if kind == b"IHDR":
            head = part
        elif kind == b"IDAT":
            body.append(part)
        ended = kind == b"IEND"
        at += 12 + size
        if ended:
            break
    if not ended or head is None:
        raise Bad("has no end")
    width, height, depth, colour, _, _, interlace = (int.from_bytes(head[:4], "big"), int.from_bytes(head[4:8], "big"), *head[8:13])
    channels = {0: 1, 2: 3, 4: 2, 6: 4}.get(colour)
    if depth != 8 or channels is None or interlace:
        raise Bad("is of a form this tool does not read")
    try:
        raw = zlib.decompress(b"".join(body))
    except zlib.error:
        raise Bad("holds damaged pixels") from None
    stride = width * channels
    if len(raw) != height * (stride + 1):
        raise Bad("holds %d bytes of pixels for a size that needs %d" % (len(raw), height * (stride + 1)))
    return width, height, channels, raw


def png(data):
    """(width, height, channels, pixels as a numpy array) of an 8-bit PNG, read here and not with the tool that wrote it."""
    import numpy as np
    width, height, channels, raw = png_lines(data)
    stride = width * channels
    lines = np.frombuffer(raw, np.uint8).reshape(height, stride + 1)
    out = np.zeros((height, stride), np.uint8)
    above = np.zeros(stride, np.uint8)
    for y in range(height):
        how, line = lines[y, 0], lines[y, 1:]
        if how == 0:
            row = line
        elif how == 1:
            row = np.add.accumulate(line.reshape(width, channels), axis=0, dtype=np.uint8).reshape(stride)
        elif how == 2:
            row = line + above
        elif how in (3, 4):
            row = _slow_row(how, line.tobytes(), above.tobytes(), channels)
        else:
            raise Bad("has a row of an unknown kind")
        out[y] = above = np.array(row, np.uint8) if how < 3 else row
    return width, height, channels, out.reshape(height, width, channels)


def _slow_row(how, line, above, channels):
    import numpy as np
    row = bytearray(line)
    for i in range(len(row)):
        left = row[i - channels] if i >= channels else 0
        if how == 3:
            row[i] = (row[i] + ((left + above[i]) >> 1)) & 255
        else:
            corner = above[i - channels] if i >= channels else 0
            p = left + above[i] - corner
            a, b, c = abs(p - left), abs(p - above[i]), abs(p - corner)
            row[i] = (row[i] + (left if a <= b and a <= c else above[i] if b <= c else corner)) & 255
    return np.frombuffer(bytes(row), np.uint8)


def picture(path):
    """The pixels of a file. Pillow reads them fast and takes a cut file for a whole one, so the file is checked here first."""
    import numpy as np
    data = pathlib.Path(path).read_bytes()
    try:
        from PIL import Image
    except ImportError:
        return png(data)[3]
    width, height, channels, _ = png_lines(data)
    try:
        with Image.open(io.BytesIO(data)) as image:
            image.load()
            return np.asarray(image).reshape(height, width, channels)
    except (OSError, SyntaxError, ValueError) as e:
        raise Bad("cannot be read: %s" % e) from None


def decoder_fault():
    """Whether the pictures are read right today: a small picture with every kind of row, known pixel by pixel."""
    import tempfile

    import numpy as np
    want = np.array([[[(x * 37 + y * 91 + c * 53) % 256 for c in range(3)] for x in range(7)] for y in range(5)], np.uint8)
    body, above = b"", bytes(21)
    for y in range(5):
        row = want[y].tobytes()
        line = bytearray(row)
        for i in range(21):
            left, up, corner = row[i - 3] if i > 2 else 0, above[i], above[i - 3] if i > 2 else 0
            p = left + up - corner
            near = min((abs(p - left), 0, left), (abs(p - up), 1, up), (abs(p - corner), 2, corner))[2]
            line[i] = (row[i] - (0, left, up, (left + up) >> 1, near)[y]) & 255
        body, above = body + bytes([y]) + bytes(line), row

    def part(kind, data):
        return len(data).to_bytes(4, "big") + kind + data + zlib.crc32(kind + data).to_bytes(4, "big")
    file = (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", (7).to_bytes(4, "big") + (5).to_bytes(4, "big") + bytes([8, 2, 0, 0, 0]))
            + part(b"IDAT", zlib.compress(body)) + part(b"IEND", b""))
    with tempfile.TemporaryDirectory(prefix="verdict-") as folder:
        path = pathlib.Path(folder) / "known.png"
        path.write_bytes(file)
        for got in (picture(path), png(file)[3]):
            if got.shape != want.shape or not (got == want).all():
                return "this machine reads a known picture wrong"
        path.write_bytes(file[:-20])
        try:
            picture(path)
        except Bad:
            return ""
        return "this machine reads a cut picture as a whole one"


def picture_faults(folder, want):
    import numpy as np
    out = []
    if not want.get("names"):
        return ["the case asks for pictures and names none"]
    for name in want["names"]:
        try:
            pixels = picture(folder / name)
        except (Bad, OSError) as e:
            out.append("picture %s %s" % (name, e if isinstance(e, Bad) else "is not there"))
            continue
        if [pixels.shape[1], pixels.shape[0]] != want.get("size"):
            out.append("picture %s is %d x %d, not %s" % (name, pixels.shape[1], pixels.shape[0], want.get("size")))
            continue
        if not want.get("border"):
            for side, band in (("top", pixels[:EDGE]), ("bottom", pixels[-EDGE:]), ("left", pixels[:, :EDGE]), ("right", pixels[:, -EDGE:])):
                flat = band.reshape(-1, band.shape[-1])
                if (flat == flat[0]).all():
                    out.append("picture %s has one flat colour along its %s edge: clipped or empty" % (name, side))
                    break
        if np.ptp(pixels.reshape(-1, pixels.shape[-1]), axis=0).max() == 0:
            out.append("picture %s is one flat colour" % name)
    return out


def frame_faults(folder, want, mode):
    path = folder / "frames.tsv"
    try:
        lines = path.read_text(encoding="utf-8").splitlines()
        if tuple(lines[0].split("\t")) != FRAMES:
            return ["frames.tsv has other columns than %s" % ", ".join(FRAMES)]
        rows = [dict(zip(FRAMES, line.split("\t"), strict=True)) for line in lines[1:]]
        for r in rows:
            r["present"], r["step"], r["t_ms"], r["generated"] = int(r["present"]), int(r["step"]), float(r["t_ms"]), int(r["generated"])
    except (OSError, ValueError, IndexError) as e:
        return ["frames.tsv cannot be read: %s" % e]
    out = []
    if len(rows) < 2 or len(rows) != want.get("count"):
        out.append("%d pictures were shown, %s asked" % (len(rows), want.get("count")))
        if len(rows) < 2:
            return out
    if [r["present"] for r in rows] != list(range(len(rows))):
        out.append("a shown picture is missing from frames.tsv or counted twice")
    times = [r["t_ms"] for r in rows]
    if not all(math.isfinite(t) for t in times):
        return out + ["a time in frames.tsv is no number"]
    gaps = [b - a for a, b in zip(times, times[1:])]
    if min(gaps) <= 0:
        out.append("time stands still or runs back in frames.tsv")
    if "max_gap_ms" in want and max(gaps) > want["max_gap_ms"]:
        out.append("%.3f ms without a picture, at most %g allowed" % (max(gaps), want["max_gap_ms"]))
    made = sum(r["generated"] != 0 for r in rows)
    if made and mode.get("frame_generation") in (None, False, 0, "off"):
        out.append("%d shown pictures are generated ones and the case has none" % made)
    # A step shown twice is a picture shown twice, whatever its row says.
    real = len({(r["step"], r["picture"]) for r in rows if not r["generated"]})
    steps = len({r["step"] for r in rows if not r["generated"]})
    span = (times[-1] - times[0]) / 1000.0
    if "rate" in want and span > 0:
        shown = min(real, len({r["picture"] for r in rows if not r["generated"]}), steps) - 1
        if shown / span < want["rate"]:
            out.append("%.1f different pictures a second, %g asked (%.1f were shown)" % (shown / span, want["rate"], (len(rows) - 1) / span))
    if want.get("camera_moves"):
        still = sum(a["camera"] == b["camera"] for a, b in zip(rows, rows[1:]) if a["step"] != b["step"])
        if still:
            out.append("the camera stands still over %d steps of a moving shot" % still)
    return out


# What the game's own log says -------------------------------------------------------------------------------------------------------

LOG_FACTS = (       # (name in `observed`, line, how to read it). What the log does not state was not observed, whatever the result says.
    ("adapter", re.compile(r'^\[gpu\] adapter="([^"]*)"', re.M), str),
    ("internal", re.compile(r"^\[Renderer\] internal resolution \S+ -> (\d+x\d+)", re.M), lambda s: [int(n) for n in s.split("x")]),
    ("aa", re.compile(r"^\[post-process\] aa=(\d+)", re.M), int),
    ("upscaler", re.compile(r"^\[post-process\] .*\bupscaler=(\d+)", re.M), int),
    ("quality", re.compile(r"^\[rt\] parts: preset (\S+)", re.M), str),
    ("software", re.compile(r"^\[gpu\] adapter=.* software=(\d)", re.M), int),
    ("renderer", re.compile(r"^\[(?:gpu|rt)\] (?:adapter=.* api=|caps )(d3d12|d3d11|vulkan|metal)\b", re.M), str),
)
MUST_STATE = ("adapter", "internal", "aa", "upscaler", "quality")
LOST = re.compile(r"DEVICE REMOVED|DEVICE LOST|VK_ERROR_DEVICE_LOST|device was removed", re.I)


def log_facts(text):
    """{name: value} of what run.log states. A value that changed in the run is the list of them all, which equals no asked one."""
    out = {}
    for name, line, read in LOG_FACTS:
        seen = []
        for value in line.findall(text):
            if read(value) not in seen:
                seen.append(read(value))
        if seen:
            out[name] = seen[0] if len(seen) == 1 else {"changed": seen}
    return out


def test_says(folder):
    """What the test itself asks of its end, from the test.json the runner leaves beside the result: (a crash, a lost device, an end that may
    come before the first picture)."""
    try:
        t = load(folder / "test.json")
        t = t.get("test", t)        # the runner writes {"runner": .., "test": {..}}
    except Bad:
        return False, False, False
    steps = [s for s in t.get("steps") or [] if isinstance(s, dict)]
    ends = [s for s in steps if s.get("end")]
    return (t.get("ends") in ("crash", "crash-at-stop"), any(s.get("lose_device") for s in steps),
            bool(ends) and all(not s.get("at") for s in ends))


def harness_faults(folder, case=None):
    """tools/lumacore/luma_test.py's result.json, read part by part: its own verdict word is the least of it."""
    r = load(folder / "result.json")
    crashes, loses, early = test_says(folder)
    out = []
    if r.get("verdict") != "pass" or r.get("kind") != "pass":
        out.append("the harness says %s (%s): %s" % (r.get("verdict"), r.get("kind"), str(r.get("reason"))[:200]))
    if r.get("warm"):
        out.append("started with another run's pipeline library: what only a cold start shows was not seen")
    checks = r.get("checks") or []
    if not checks:
        out.append("the harness made no check")
    out += ["check failed: %s" % c.get("check") for c in checks if c.get("result") != "pass"]
    if type(r.get("exit")) is not int or (r["exit"] != 0) != crashes:
        out.append("the game ended with %s" % r.get("exit"))
    if r.get("retried"):
        out.append("it was played again after a failure")
    if not r.get("frames") and not early:
        out.append("the game drew no frame")
    if not r.get("binaries"):
        out.append("the harness names no program")
    try:
        log = (folder / "run.log").read_text(encoding="utf-8", errors="replace")
    except OSError:
        return out + ["run.log is not there"]
    tablet = str(r.get("platform")).startswith("android") or (case or {}).get("target") == "tablet"      # its log may end before the line
    if "host: the game ended" not in log and not crashes and not tablet:
        out.append("run.log stops before the game's own last line")
    if LOST.search(log) and not loses:
        out.append("the graphics device was lost")
    if case is None:
        return out
    for name, value in (r.get("binaries") or {}).items():
        if case.get("builds", {}).get(name, value) != value:
            out.append("the harness ran another %s than the candidate's" % name)
    if r.get("test") != case["selector"].split("/")[-1]:
        out.append("it is the test %s" % r.get("test"))
    if r.get("renderer") != case["renderer"]:
        out.append("it ran on %s" % r.get("renderer"))
    return out


def ctest_faults(path, expected=None):
    """ctest --output-junit: {test: why} of every one that did not run and pass, and the tests asked for that are not there."""
    try:
        root = ET.parse(path).getroot()
    except (OSError, ET.ParseError) as e:
        raise Bad("the CTest report cannot be read: %s" % e) from None
    names, out = [], {}
    for t in root.iter("testcase"):
        names.append(t.get("name"))
        if t.get("status") != "run" or t.find("failure") is not None or t.find("error") is not None or t.find("skipped") is not None:
            failed = t.find("failure")
            out[t.get("name")] = (failed.get("message") if failed is not None else None) or t.get("status") or "failed"
    if not names:
        out["(all)"] = "CTest ran no test"
    for name in {n for n in names if names.count(n) > 1}:
        out[name] = "it is in the report more than once"
    for name in sorted(set(expected or ()) - set(names)):
        out[name] = "it is not in the report"
    return out


def gate_faults(path):
    """A gate result.json as release evidence: the row's raw state, the count in its words, and whether the run was whole and clean."""
    r = load(path)
    out = []
    if r.get("verdict") != "pass" or r.get("passed") is not True:
        out.append("the gate says %s" % r.get("verdict"))
    if r.get("mode") != "final" or r.get("only"):
        out.append("it is a run of a part of the gate (%s, only %s)" % (r.get("mode"), r.get("only")))
    if r.get("dirty") is not False:
        out.append("its tree was not a clean commit")
    rows = r.get("checks") or []
    if not rows:
        out.append("it made no check")
    for c in rows:
        name, aside = c.get("check"), c.get("quarantine") or {}
        if c.get("state") != "pass" or c.get("passed") is not True:
            out.append("%s: %s" % (name, c.get("state")))
        if aside and aside.get("ran") != "pass":
            out.append("%s: it failed (%s) and was set aside as report only" % (name, aside.get("ran")))
        count = re.search(r"\b(\d+) of (\d+) pass\b", str(c.get("detail")))
        if count and int(count[1]) != int(count[2]):
            out.append("%s: %s of %s tests passed" % (name, count[1], count[2]))
        out += ["%s: a record of kind %s: %s" % (name, rec.get("kind"), rec.get("test") or rec.get("name"))
                for rec in c.get("records") or [] if isinstance(rec, dict) and rec.get("kind") not in (None, "pass")]
    return out


# One attempt, and all of them -------------------------------------------------------------------------------------------------------


def attempt_faults(folder, r, case, frozen, seal):
    out = []
    candidate = frozen["candidate"]
    if r.get("manifest") != seal:
        out.append("it answers another list of cases")
    if r.get("commit") != candidate["commit"] or r.get("dirty") is not False:
        out.append("it was made from %s%s" % (r.get("commit"), "" if r.get("dirty") is False else ", not a clean commit"))
    if r.get("state") != "pass" or r.get("raw_status") != "pass":
        out.append("state %s, raw status %s" % (r.get("state"), r.get("raw_status")))
    if type(r.get("exit")) is not int or r["exit"] != 0:
        out.append("exit %s" % r.get("exit"))
    out += ["%s is set" % word for word in ("quarantine", "flaky", "retried", "known", "partial", "local_only", "outlived") if r.get(word)]
    if r.get("target") != case["target"]:
        out.append("it ran on %s, not %s" % (r.get("target"), case["target"]))
    expect = case.get("expect", {})
    observed = dict(r.get("observed") or {})
    if "run.log" in case.get("artifacts", []) and (folder / "run.log").is_file():
        log = (folder / "run.log").read_text(encoding="utf-8", errors="replace")
        observed = {**{k: v for k, v in observed.items() if k not in MUST_STATE}, **log_facts(log)}
        if observed.get("software") and not expect.get("facts", {}).get("software"):
            out.append("a program drew the pictures, not a graphics card")
        if case["runner"] not in HARNESS and LOST.search(log):
            out.append("the graphics device was lost")
    want = {**case.get("mode", {}), **expect.get("facts", {})}
    if case["target"] != "host":
        want["renderer"] = case["renderer"]
    for name, value in want.items():
        if name not in observed:
            out.append("%s was not observed, %s asked" % (name, json.dumps(value)))
        elif type(observed[name]) is not type(value) or observed[name] != value:
            out.append("%s is %s, %s asked" % (name, json.dumps(observed[name]), json.dumps(value)))
    for name, value in (case.get("builds") or {}).items():
        if (r.get("inputs") or {}).get(name) != value:
            out.append("%s is another file than the candidate's" % name)
    spans = list((r.get("spans") or {}).values())
    if not all(type(s) in (int, float) and s >= 0 for s in spans):
        out.append("a time in spans is none")
    else:
        marks = [r["spans"][n] for n in SPANS if n in r.get("spans", {})]
        if marks != sorted(marks):
            out.append("the times in spans run backwards")
    files = r.get("artifacts") or {}
    for name in case.get("artifacts", []):
        path = folder / name
        if name not in files:
            out.append("%s is not in the result" % name)
        elif not path.is_file() or not path.stat().st_size:
            out.append("%s is not there or is empty" % name)
        elif sha(path) != files[name]:
            out.append("%s is not the file the result was made with" % name)
        elif path.stat().st_mtime < frozen["frozen_at"]:
            out.append("%s is older than the list of cases" % name)
    if case["runner"] in HARNESS:
        out += harness_faults(folder, case)
    if case["runner"] == "ctest":
        out += ["%s: %s" % t for t in sorted(ctest_faults(folder / "ctest.xml", case["tests"]).items())]
    if "pictures" in expect:
        out += picture_faults(folder, expect["pictures"])
    if "frames" in expect:
        out += frame_faults(folder, expect["frames"], case.get("mode", {}))
    return out


def judge(frozen_path, seal, require_path, results):
    """(red: [{"id", "why": [..]}], rows) of everything the results folder holds."""
    frozen, require = load(frozen_path), load(require_path)
    red = []
    if sha(frozen_path) != seal:
        red.append({"id": "(cases)", "why": ["the list of cases was changed after it was frozen"]})
    faults = manifest_faults(frozen, require)
    if type(frozen.get("frozen_at")) not in (int, float):
        faults.append("the list of cases was never frozen")
    if any((c.get("expect") or {}).get("pictures") for c in frozen.get("cases") or []):
        fault = decoder_fault()
        faults += [fault] if fault else []
    if faults:
        return red + [{"id": "(cases)", "why": faults}], []
    cases = {c["id"]: c for c in frozen["cases"]}
    found = {i: [] for i in cases}
    for path in sorted(pathlib.Path(results).rglob("nebula-result.json")):
        where = path.parent.relative_to(results).as_posix()
        try:
            r = load(path)
            if r.get("schema") != RESULT:
                raise Bad("is of another form")
            if path.stat().st_mtime < frozen["frozen_at"]:
                raise Bad("is older than the list of cases")
            if r.get("id") not in cases:
                raise Bad("answers %s, which is no case" % r.get("id"))
        except Bad as e:
            red.append({"id": where, "why": [str(e)]})
            continue
        found[r["id"]].append((where, path.parent, r))
    rows, good = [], set()
    for i, case in cases.items():
        aside = [f for f in found[i] if f[2].get("state") in NEVER_STARTED and "launch" not in (f[2].get("spans") or {})]
        tried = [f for f in found[i] if f not in aside]
        why = []
        if len(tried) != case.get("runs", 1):
            why.append("%d results, %d asked" % (len(tried), case.get("runs", 1)))
        names = [f[2].get("attempt") for f in tried]
        if len(set(names)) != len(names) or not all(names):
            why.append("two results name one attempt, or one names none")
        for where, folder, r in tried:
            try:
                why += ["%s: %s" % (where, fault) for fault in attempt_faults(folder, r, case, frozen, seal)]
            except Bad as e:
                why.append("%s: %s" % (where, e))
            except (AttributeError, KeyError, TypeError, ValueError, OSError) as e:
                why.append("%s: it is not of the form a result has: %r" % (where, e))
        if not why:
            good.add(i)
        rows.append({"id": i, "green": not why, "attempts": [f[0] for f in tried], "set_aside": [[f[0], f[2].get("state")] for f in aside], "why": why})
    for row in rows:
        lacks = [n for n in cases[row["id"]].get("needs", []) if n not in good]
        if lacks:
            row["green"], row["why"] = False, row["why"] + ["what it needs is not green: %s" % ", ".join(lacks)]
    return red + [{"id": r["id"], "why": r["why"]} for r in rows if not r["green"]], rows


def write(path, value):
    aside = pathlib.Path(str(path) + ".part")
    aside.write_text(json.dumps(value, indent=1, ensure_ascii=False) + "\n", encoding="utf-8", newline="\n")
    os.replace(aside, path)


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    f = sub.add_parser("freeze")
    j = sub.add_parser("judge")
    f.add_argument("--manifest", required=True)
    j.add_argument("--frozen", required=True)
    j.add_argument("--seal", required=True)
    j.add_argument("--results", required=True)
    for s in (f, j):
        s.add_argument("--require", required=True)
        s.add_argument("--out", required=True)
    for name in ("harness", "ctest", "gate"):
        sub.add_parser(name).add_argument("file")
    args = p.parse_args(argv)
    try:
        if args.what == "freeze":
            m = load(args.manifest)
            faults = manifest_faults(m, load(args.require))
            if faults:
                print("\n".join("verdict: " + fault for fault in faults), file=sys.stderr)
                return 1
            if pathlib.Path(args.out).exists():
                raise Bad("%s is there already: a frozen list is not written twice" % args.out)
            # The time of the freeze on the clock that files' own times come from: Windows stamps a file with the coarse
            # system time, up to a tick (about 16 ms) behind time.time(), so a file written just after a precise freeze
            # read as older than the list. A file made now carries that clock's present time.
            stamp = pathlib.Path(str(args.out) + ".time")
            stamp.write_bytes(b"")
            frozen_at = stamp.stat().st_mtime
            stamp.unlink()
            write(args.out, dict(m, frozen_at=frozen_at))
            print(sha(args.out))
            return 0
        if args.what == "judge":
            pathlib.Path(args.out).unlink(missing_ok=True)      # an earlier verdict never stands for this one
            red, rows = judge(args.frozen, args.seal, args.require, args.results)
            green = sum(r["green"] for r in rows)
            write(args.out, {"schema": VERDICT, "verdict": "red" if red else "green", "seal": args.seal, "green": green, "cases": len(rows),
                             "red": red, "rows": rows})
        else:
            path = pathlib.Path(args.file)
            faults = (harness_faults(path.parent) if args.what == "harness" else gate_faults(path) if args.what == "gate"
                      else ["%s: %s" % t for t in ctest_faults(path).items()])
            red, green, rows = [{"id": path.name, "why": faults}] if faults else [], int(not faults), [1]
    except Bad as e:
        print("verdict: RED, nothing could be judged: %s" % e, file=sys.stderr)
        return 2
    for row in red[:20]:
        print("verdict: %s: %s" % (row["id"], "; ".join(row["why"][:4])))
    print("verdict: %s, %d of %d green" % ("RED" if red else "GREEN", green, len(rows)))
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
