#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The signed Android app's way onto the draft release: only its signature leaves the release PC.

    release_apk.py signature UNSIGNED SIGNED OUT              what SIGNED has that UNSIGNED has not, as one small file
    release_apk.py join UNSIGNED SIGNATURE OUT                the signed app again, byte for byte, or nothing
    release_apk.py put TAG SIGNED --unsigned FILE [--repo OWNER/NAME] [--dry-run]

apksigner leaves every entry of the app as it is and adds the certificates, the signing block and new headers: some 100 KB of
200 MB. Sent whole from a home line, the signed app was cut off again and again (2.0.0: an upload over some 60 MB broke). So `put`,
which installer/sign-release.ps1 runs on the release PC, sends the small file to the draft, starts the workflow
release-join.yml, which makes the signed app on GitHub from it and the unsigned app already there, and waits until the draft
has the app with the SHA-256 it has here. The key and the signing stay on the release PC; GitHub gets nothing an app's
download does not show anyone.

The file: "NBAPKSIG1\\n", one line of JSON (both files' size and SHA-256, and the steps: bytes to copy from the unsigned app, or
bytes that follow), a newline, and those bytes. `join` holds both SHA-256 before it leaves a file.
"""
import argparse
import hashlib
import io
import json
import pathlib
import re
import subprocess
import sys
import tempfile
import time
import zipfile

MAGIC = b"NBAPKSIG1\n"
MOST = 8 << 20  # a signature is far smaller; more means these are two builds
NAME = re.compile(r"^Nebula(?:-Beta)?-Android\.apk$")
WORKFLOW = "release-join.yml"


class Wrong(Exception):
    pass


def sha256(data):
    return hashlib.sha256(data).hexdigest()


def places(data):
    """name -> (offset, length) of each entry's bytes as they lie in the file."""
    found = {}
    with zipfile.ZipFile(io.BytesIO(data)) as packed:
        raw = packed.fp
        for entry in packed.infolist():
            raw.seek(entry.header_offset)
            head = raw.read(30)
            if head[:4] != b"PK\3\4":
                raise Wrong("%s has no header where the archive says" % entry.filename)
            start = entry.header_offset + 30 + int.from_bytes(head[26:28], "little") + int.from_bytes(head[28:30], "little")
            found[entry.filename] = (start, entry.compress_size)
    return found


def signature(unsigned, signed):
    """The small file's bytes."""
    old, new = pathlib.Path(unsigned).read_bytes(), pathlib.Path(signed).read_bytes()
    there, steps, own, at = places(old), [], [], 0
    for name, (start, length) in sorted(places(new).items(), key=lambda item: item[1]):
        have = there.get(name)
        if length < 64 or have is None or have[1] != length or old[have[0]:have[0] + length] != new[start:start + length]:
            continue
        if start > at:
            steps.append(["new", start - at])
            own.append(new[at:start])
        steps.append(["copy", have[0], length])
        at = start + length
    if at < len(new):
        steps.append(["new", len(new) - at])
        own.append(new[at:])
    own = b"".join(own)
    if len(own) > MOST:
        raise Wrong("%s is not %s signed: %d bytes of it are in no entry of the unsigned app" % (signed, unsigned, len(own)))
    head = {"unsigned": {"size": len(old), "sha256": sha256(old)}, "signed": {"size": len(new), "sha256": sha256(new)}, "steps": steps}
    return MAGIC + json.dumps(head, separators=(",", ":")).encode() + b"\n" + own


def join(unsigned, small):
    """The signed app's bytes, from the unsigned app and the small file."""
    if not small.startswith(MAGIC):
        raise Wrong("this is no signature release_apk.py made")
    line, _, own = small[len(MAGIC):].partition(b"\n")
    head = json.loads(line)
    if sha256(unsigned) != head["unsigned"]["sha256"] or len(unsigned) != head["unsigned"]["size"]:
        raise Wrong("the signature was made for another unsigned app (%s, this is %s)" % (head["unsigned"]["sha256"], sha256(unsigned)))
    out, at = [], 0
    for step in head["steps"]:
        if step[0] == "copy" and 0 <= step[1] and 0 <= step[2] and step[1] + step[2] <= len(unsigned):
            out.append(unsigned[step[1]:step[1] + step[2]])
        elif step[0] == "new" and 0 <= step[1] and at + step[1] <= len(own):
            out.append(own[at:at + step[1]])
            at += step[1]
        else:
            raise Wrong("a step that leads out of the files: %r" % (step,))
    data = b"".join(out)
    if at != len(own) or len(data) != head["signed"]["size"] or sha256(data) != head["signed"]["sha256"]:
        raise Wrong("the joined app is not the one that was signed: SHA-256 %s, not %s" % (sha256(data), head["signed"]["sha256"]))
    return data


def gh(*args):
    done = subprocess.run(["gh", *args], capture_output=True, text=True, encoding="utf-8")
    if done.returncode != 0:
        raise Wrong("gh %s: %s" % (" ".join(args[:3]), (done.stderr or done.stdout).strip()[-300:]))
    return done.stdout


def release(repo, tag):
    return json.loads(gh("release", "view", tag, "--repo", repo, "--json", "isDraft,assets"))


def digest_of(state, name):
    return next((a.get("digest") or "" for a in state["assets"] if a["name"] == name), "")


def put(tag, signed, unsigned, repo, dry_run, wait=900):
    signed = pathlib.Path(signed)
    if not NAME.match(signed.name):
        raise Wrong("%s is no name of the Android app" % signed.name)
    small = signature(unsigned, signed)
    if join(pathlib.Path(unsigned).read_bytes(), small) != signed.read_bytes():
        raise Wrong("the signature does not give the signed app back")
    want = "sha256:" + sha256(signed.read_bytes())
    print("%s: %d bytes, of which %d go up; %s" % (signed.name, signed.stat().st_size, len(small), want))
    state = release(repo, tag)
    if not state["isDraft"]:
        raise Wrong("%s is published: nothing is added to it" % tag)
    on_draft = digest_of(state, signed.name.replace(".apk", "-unsigned.apk"))
    if on_draft != "sha256:" + sha256(pathlib.Path(unsigned).read_bytes()):
        raise Wrong("the unsigned app on %s is not the one that was signed (%s)" % (tag, on_draft or "none"))
    if dry_run:
        print("dry run: nothing sent")
        return
    if digest_of(state, signed.name) == want:
        print("%s has it already" % tag)
        return
    with tempfile.TemporaryDirectory(prefix="release-apk-") as folder:
        path = pathlib.Path(folder, signed.name + ".signature")
        path.write_bytes(small)
        gh("release", "upload", tag, str(path), "--repo", repo, "--clobber")
    if digest_of(release(repo, tag), signed.name + ".signature") != "sha256:" + sha256(small):
        raise Wrong("the signature on %s is not the one made here: run this again" % tag)
    gh("workflow", "run", WORKFLOW, "--repo", repo, "-f", "tag=" + tag, "-f", "name=" + signed.name, "-f", "sha256=" + want[7:])
    print("GitHub joins them (%s)..." % WORKFLOW, flush=True)
    until = time.monotonic() + wait
    while time.monotonic() < until:
        if digest_of(release(repo, tag), signed.name) == want:
            print("%s on %s has the SHA-256 it has here" % (signed.name, tag))
            return
        time.sleep(10)
    raise Wrong("%s has no %s with %s after %d minutes: see the runs of %s, then run this again" % (tag, signed.name, want, wait // 60, WORKFLOW))


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    sub = p.add_subparsers(dest="command", required=True)
    for name, names in (("signature", ("unsigned", "signed", "out")), ("join", ("unsigned", "signature", "out"))):
        s = sub.add_parser(name)
        for each in names:
            s.add_argument(each)
    s = sub.add_parser("put")
    s.add_argument("tag")
    s.add_argument("signed")
    s.add_argument("--unsigned", required=True)
    s.add_argument("--repo", default="keepvaibin/nebula")
    s.add_argument("--dry-run", action="store_true")
    a = p.parse_args()
    try:
        if a.command == "put":
            put(a.tag, a.signed, a.unsigned, a.repo, a.dry_run)
            return
        data = signature(a.unsigned, a.signed) if a.command == "signature" else join(
            pathlib.Path(a.unsigned).read_bytes(), pathlib.Path(a.signature).read_bytes())
        pathlib.Path(a.out).write_bytes(data)
        print("%s: %d bytes, SHA-256 %s" % (a.out, len(data), sha256(data)))
    except (Wrong, OSError, ValueError, KeyError, zipfile.BadZipFile) as wrong:
        sys.exit("release_apk.py: %s" % wrong)


if __name__ == "__main__":
    main()
