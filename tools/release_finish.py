#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The release PC's part of a release, after the release workflow ended green (docs/releasing.md has the whole way).

    release_finish.py TAG --dry-run [--run ID] [--work FOLDER] [--allow-dirty]
    release_finish.py TAG [--run ID] [--reuse FOLDER] [--allow-dirty] -- -AndroidSigning <signing.properties> -Evidence <folder>
    release_finish.py --tool fetch|send|hash|verdicts ...          (installer/sign-release.ps1's helpers, below)

GitHub builds, checks and uploads every package; this PC holds the keys and signs. Both ways first ask GitHub, and stop at the
first answer that is not right. This checkout, whose scripts check and sign, has to be the tag's commit with nothing changed
(--allow-dirty leaves that out).

1. the release workflow's run for this tag, on the tag's commit, ended with success: every job of it, the denoiser's archives and
   the Intel Mac too;
2. the release is still a draft;
3. every package on it is, by SHA-256, the file that run checked (the artifacts checked-*, .github/actions/release-check), and
   nothing is on it that nobody made: files are named that are neither the run's, nor signatures, nor the denoiser's.

--dry-run then downloads the packages (up to six at a time), holds them against the same SHA-256, and runs tools/release_check.ps1 on them with
Defender, this PC's private terms and the draft's notes, as the signing does first. No key is read, nothing is sent.

Without it, installer/sign-release.ps1 is run with what follows `--` (it downloads and checks the packages again, signs, and sends
the signatures; of the Android app only its signature, tools/release_apk.py). It is given the run's SHA-256 and holds every package
against them. --reuse FOLDER, a dry run's --work folder, gives it those downloads instead: each is copied, hashed again and held
against the run's SHA-256 (a wrong, extra or missing file ends it), and Defender does not scan them a second time when its
definitions are the ones that found them clean. Then the draft is held against what was signed:
every package still the run's, every signature there, SHA256SUMS naming what GitHub has, no `.signature` left. The release stays
a draft: publishing it is a person's last step.

With -AuthenticodeCert after `--`, the draft's Setup and its manifest are no longer the run's. They are taken only when the Setup,
downloaded, has a valid Authenticode signature of that certificate, is byte for byte the run's Setup apart from that signature,
and the manifest is the one of the signed file.
"""
import argparse
import array
import concurrent.futures
import hashlib
import json
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import threading
import time

TREE = pathlib.Path(__file__).resolve().parent.parent
PACKAGES = ("windows-setup", "linux-x64", "macos-universal", "android")
AT_ONCE = 6            # downloads or uploads beside each other
LIMIT = 30 * 60        # seconds for one attempt at one file
TRIES = 3


class Wrong(Exception):
    pass


def gh(*args, limit=None):
    try:
        done = subprocess.run([shutil.which("gh") or "gh", *args], capture_output=True, text=True, encoding="utf-8", timeout=limit)
    except subprocess.TimeoutExpired:
        raise Wrong("gh %s: no end after %d seconds" % (" ".join(args[:3]), limit))
    if done.returncode != 0:
        raise Wrong("gh %s: %s" % (" ".join(args[:3]), (done.stderr or done.stdout).strip()[-300:]))
    return done.stdout


def transfer(calls, limit=None, pause=5):
    """gh calls beside each other, each tried up to TRIES times with a time limit; the first that keeps failing ends the run: no
    other starts, or tries again, after it."""
    stopped = threading.Event()

    def one(args):
        for attempt in range(1, TRIES + 1):
            if stopped.is_set():
                return None
            try:
                return gh(*args, limit=limit or LIMIT)
            except Wrong as wrong:
                print("%s (attempt %d of %d)" % (wrong, attempt, TRIES), file=sys.stderr, flush=True)
                if attempt == TRIES:
                    stopped.set()
                    raise
                time.sleep(pause * attempt)

    with concurrent.futures.ThreadPoolExecutor(AT_ONCE) as pool:
        list(pool.map(one, calls))


def fetch(repo, tag, names, folder):
    # --clobber: an attempt that broke off leaves a part of a file behind.
    transfer([("release", "download", tag, "--repo", repo, "--pattern", name, "--dir", str(folder), "--clobber") for name in names])
    missing = [name for name in names if not pathlib.Path(folder, name).is_file()]
    if missing:
        raise Wrong("not downloaded: %s" % ", ".join(missing))


def send(repo, tag, paths):
    transfer([("release", "upload", tag, str(path), "--repo", repo, "--clobber") for path in paths])


def hashes(paths):
    """{path: SHA-256}, the files read beside each other."""
    with concurrent.futures.ThreadPoolExecutor(AT_ONCE) as pool:
        return dict(zip(paths, pool.map(sha256, paths)))


def verdicts(commit, evidence, packages):
    """The names of the (name, file) packages tools/release_verdict.py does not pass, the packages judged beside each other."""
    def one(item):
        name, path = item
        return name, subprocess.run([sys.executable, "-X", "utf8", "-I", str(TREE / "tools" / "release_verdict.py"), "check", "--package", path,
                                     "--commit", commit, "--evidence", str(pathlib.Path(evidence) / name)],
                                    capture_output=True, text=True, encoding="utf-8", errors="replace")

    untested = []
    with concurrent.futures.ThreadPoolExecutor(AT_ONCE) as pool:
        for name, done in pool.map(one, packages):
            print((done.stdout + done.stderr).rstrip(), file=sys.stderr, flush=True)
            if done.returncode != 0:
                untested.append(name)
    return untested


def tool(argv):
    """fetch REPO TAG FOLDER NAME... | send REPO TAG FILE... | hash FILE... | verdicts COMMIT EVIDENCE NAME=FILE..."""
    what, rest = argv[0], argv[1:]
    if what == "fetch":
        fetch(rest[0], rest[1], rest[3:], rest[2])
    elif what == "send":
        send(rest[0], rest[1], rest[2:])
    elif what == "hash":
        for path, digest in hashes(rest).items():
            print("%s *%s" % (digest, path))
    elif what == "verdicts":
        for name in verdicts(rest[0], rest[1], [each.split("=", 1) for each in rest[2:]]):
            print(name)
    else:
        raise Wrong("no such tool: %s" % what)


def the_run(repo, tag, commit, chosen=None):
    """The release workflow's run whose packages are on the draft."""
    fields = "databaseId,headSha,headBranch,event,status,conclusion,workflowName"
    if chosen:
        runs = [json.loads(gh("run", "view", str(chosen), "--repo", repo, "--json", fields))]
    else:
        runs = json.loads(gh("run", "list", "--repo", repo, "--workflow", "release.yml", "--event", "push", "--branch", tag, "--limit", "20", "--json", fields))
    runs = [r for r in runs if r["workflowName"] == "Release"]
    if not runs:
        raise Wrong("no run of the release workflow for %s (a run started by hand: --run ID)" % tag)
    run = max(runs, key=lambda r: r["databaseId"])
    if run["headSha"] != commit and run["event"] == "push":
        raise Wrong("run %d built %s, and %s is %s" % (run["databaseId"], run["headSha"], tag, commit))
    if run["status"] != "completed" or run["conclusion"] != "success":
        raise Wrong("run %d is %s, not a success: https://github.com/%s/actions/runs/%d" % (
            run["databaseId"], run["conclusion"] or run["status"], repo, run["databaseId"]))
    return run["databaseId"]


def checked_files(repo, run, folder):
    """name -> SHA-256 of every file the run's release checks passed."""
    folder.mkdir(parents=True)
    gh("run", "download", str(run), "--repo", repo, "--pattern", "checked-*", "--dir", str(folder))
    files = {}
    for package in PACKAGES:
        lists = list(folder.rglob(package + ".sha256"))
        if len(lists) != 1:
            raise Wrong("run %d says nothing of the package %s it checked" % (run, package))
        for line in lists[0].read_text(encoding="utf-8").splitlines():
            row = re.fullmatch(r"([0-9a-f]{64}) \*([\w.-]+)", line)
            if not row or files.get(row.group(2), row.group(1)) != row.group(1):
                raise Wrong("%s: not a line of what was checked: %r" % (lists[0].name, line))
            files[row.group(2)] = row.group(1)
    return files


def the_draft(repo, tag):
    state = json.loads(gh("release", "view", tag, "--repo", repo, "--json", "isDraft,assets,body"))
    if not state["isDraft"]:
        raise Wrong("%s is published already" % tag)
    return {a["name"]: (a.get("digest") or "").replace("sha256:", "") for a in state["assets"]}, state["body"]


def delete_asset(repo, tag, name, pause=5):
    """Takes a file off the draft. One that is gone already counts as taken off."""
    for attempt in range(1, TRIES + 1):
        try:
            gh("release", "delete-asset", tag, name, "--repo", repo, "--yes")
            return
        except Wrong:
            try:
                if name not in the_draft(repo, tag)[0]:
                    return
            except Wrong:
                if attempt == TRIES:
                    raise
            if attempt == TRIES:
                raise
            time.sleep(pause * attempt)


def the_checkout(commit, tree=TREE):
    """The scripts that check and sign are this folder's: it has to be the tag's commit, with nothing changed."""
    clean = {name: value for name, value in os.environ.items() if not name.startswith("GIT_")}

    def git(*args):
        done = subprocess.run(["git", "-C", str(tree), *args], capture_output=True, text=True, encoding="utf-8", env=clean)
        if done.returncode != 0:
            raise Wrong("git %s: %s" % (args[0], done.stderr.strip()[-300:]))
        return done.stdout.strip()

    head = git("rev-parse", "HEAD")
    if head != commit:
        raise Wrong("this checkout is %s, the release is %s: check the tag out, or pass --allow-dirty" % (head, commit))
    changed = git("status", "--porcelain")
    if changed:
        raise Wrong("this checkout has changes (commit them, or pass --allow-dirty):\n  " + "\n  ".join(changed.splitlines()[:10]))


def option_of(more, name):
    """The value installer/sign-release.ps1 is given for -name (PowerShell takes any case, a shortened name and name:value)."""
    for at, word in enumerate(more):
        key, colon, value = word.partition(":")
        if len(key) > 4 and key.startswith("-") and name.lower().startswith(key[1:].lower()):
            return value if colon else (more[at + 1] if at + 1 < len(more) else "")
    return ""


def authenticode_of(path):
    """(Status, signer's thumbprint) of a file, as Windows judges it."""
    done = subprocess.run(["powershell.exe", "-NoProfile", "-Command",
                           "$s = Get-AuthenticodeSignature -LiteralPath $env:NEBULA_FILE; \"$($s.Status) $($s.SignerCertificate.Thumbprint)\""],
                          capture_output=True, text=True, env=dict(os.environ, NEBULA_FILE=str(path)))
    if done.returncode != 0:
        raise Wrong("Get-AuthenticodeSignature: %s" % done.stderr.strip()[-300:])
    status, _, thumbprint = done.stdout.strip().partition(" ")
    return status, thumbprint.strip().upper()


def signed_from(data, digest):
    """Whether `data` is the program of SHA-256 `digest` with an Authenticode signature added and nothing else changed.
    Signing pads the file to 8 bytes, appends the certificate table, writes where it lies into the PE header and writes the
    header's checksum: taking those back has to give the checked file."""
    try:
        if data[:2] != b"MZ":
            return False
        pe = int.from_bytes(data[60:64], "little")
        optional = pe + 24
        magic = int.from_bytes(data[optional:optional + 2], "little")
        if data[pe:pe + 4] != b"PE\0\0" or magic not in (0x10B, 0x20B):
            return False
        checksum, entry = optional + 64, optional + (96 if magic == 0x10B else 112) + 32
        offset, size = (int.from_bytes(data[entry + i:entry + i + 4], "little") for i in (0, 4))
        if not size or offset + size != len(data) or offset < entry + 8:
            return False
    except IndexError:
        return False
    body = bytearray(data[:offset])
    body[entry:entry + 8] = bytes(8)

    def computed(length):
        words = array.array("H", bytes(body[:length]) + bytes(length & 1))
        total = sum(words)
        while total >> 16:
            total = (total & 0xFFFF) + (total >> 16)
        return total + length

    lengths = [offset]
    while len(lengths) < 8 and body[lengths[-1] - 1] == 0:
        lengths.append(lengths[-1] - 1)
    for given in (lambda length: 0, computed):
        for length in lengths:
            body[checksum:checksum + 4] = bytes(4)
            body[checksum:checksum + 4] = given(length).to_bytes(4, "little")
            if hashlib.sha256(memoryview(body)[:length]).hexdigest() == digest:
                return True
    return False


def with_authenticode(repo, tag, files, assets, thumbprint, folder, after):
    """`files` with the draft's Authenticode-signed Setup and its manifest in place of the run's, once both are shown to be what
    they claim. `after` the signing, the manifest has to be the signed Setup's; before it, a signing that broke off may have left
    the run's manifest beside the signed Setup (installer/sign-release.ps1 writes it again)."""
    setup = next((n for n in files if n.endswith("-Setup.exe")), "")
    manifest = setup + ".manifest"
    if not setup or assets.get(setup) in (None, files[setup]):
        return files
    folder.mkdir(parents=True)
    fetch(repo, tag, [setup], folder)
    path = folder / setup
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != assets[setup]:
        raise Wrong("%s as downloaded is not the draft's: run this again" % setup)
    want = re.sub(r"[^0-9A-Fa-f]", "", thumbprint).upper()
    status, by = authenticode_of(path)
    if status != "Valid" or by != want:
        raise Wrong("%s on the draft is not the run's, and its Authenticode signature is not %s's (%s %s)" % (setup, want, status, by or "no signer"))
    if not signed_from(data, files[setup]):
        raise Wrong("%s on the draft is not the file that was checked with a signature added: nothing of it is taken" % setup)
    taken = {**files, setup: assets[setup]}
    if after or assets.get(manifest) != files.get(manifest):
        fetch(repo, tag, [manifest], folder)
        said = (folder / manifest).read_bytes()
        right = "version=%s\nasset=%s\nsize=%d\nsha256=%s\n" % (tag.removeprefix("v"), setup, len(data), assets[setup])
        if said != right.encode() or hashlib.sha256(said).hexdigest() != assets.get(manifest):
            raise Wrong("%s on the draft is not the signed Setup's manifest" % manifest)
        taken[manifest] = assets[manifest]
    return taken


def compare(files, assets, signed=False):
    """What is not right with the draft's files; and those this does not know."""
    bad, apk = [], next((n for n in files if n.endswith("-Android-unsigned.apk")), "")
    app = apk.replace("-unsigned", "")
    for name, digest in sorted(files.items()):
        if name == apk and app in assets and (signed or name not in assets):
            continue  # signed: the app takes its place (apksigner has verified it, and the join held its SHA-256)
        if assets.get(name) != digest:
            bad.append("%s on the release is %s, not the %s that was checked" % (name, assets.get(name) or "not there", digest))
    known = set(files) | {app, "SHA256SUMS"} | {n + ".sig" for n in list(files) + [app]}
    return bad, sorted(n for n in assets if n not in known and not re.fullmatch(r"nebula-nrd-(?:win64|linux64|macos)\.zip|Nebula-[\d.]+-ModSDK\.zip", n))


def signatures_wanted(files):
    apps = [n.replace("-unsigned", "") for n in files if n.endswith("-unsigned.apk")]
    return sorted([n + ".sig" for n in files if n.endswith((".manifest", "-Setup.exe"))] + [n + ".sig" for n in apps])


def sha256(path):
    digest = hashlib.sha256()
    with open(path, "rb") as data:
        while block := data.read(1 << 20):
            digest.update(block)
    return digest.hexdigest()


def dry_run(repo, tag, files, assets, body, work):
    packages = work / "packages"
    packages.mkdir()
    wanted = sorted(n for n in files if n in assets)
    for name in sorted(set(files) - set(wanted)):
        print("%s is signed already: its unsigned app is gone" % name)
    fetch(repo, tag, wanted, packages)
    digests = hashes([packages / name for name in wanted])
    for name in wanted:
        if digests[packages / name] != files[name]:
            raise Wrong("%s as downloaded is not the file that was checked: run this again" % name)
        print("%s: %d bytes, as checked" % (name, (packages / name).stat().st_size), flush=True)
    notes = work / "notes.md"
    notes.write_text(body, encoding="utf-8")
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TREE / "tools" / "release_check.ps1"),
                           "-Path", str(packages), "-ReleaseNotes", str(notes), "-NotSignedYet",
                           "-DefenderRecord", str(work / "defender-clean.txt")])
    if done.returncode != 0:
        raise Wrong("the release check refused the packages or the notes: nothing may be signed")
    print("dry run: every package is the run's and passes the release check with Defender and the private terms.\n"
          "To be signed: the Android app, and %s" % ", ".join(n[:-4] for n in signatures_wanted(files)))


def whole(repo, tag, files, assets):
    """The draft after the signing: `files` still there, every signature, and SHA256SUMS of the packages a player downloads."""
    bad, _ = compare(files, assets, signed=True)
    bad += ["%s is still on the release" % n for n in assets if n.endswith(".signature")]
    bad += ["%s is not on the release" % n for n in signatures_wanted(files) + ["SHA256SUMS"] if n not in assets]
    bad += ["%s is still on the release" % n for n in files if n.endswith("-unsigned.apk") and n in assets]
    with tempfile.TemporaryDirectory(prefix="release-sums-") as folder:
        gh("release", "download", tag, "--repo", repo, "--pattern", "SHA256SUMS", "--dir", folder)
        sums = dict(reversed(line.split(" *")) for line in pathlib.Path(folder, "SHA256SUMS").read_text(encoding="utf-8").splitlines())
    bad += ["SHA256SUMS says %s of %s, GitHub has %s" % (digest, name, assets.get(name)) for name, digest in sums.items() if assets.get(name) != digest]
    # recomplauncher.json tells RecompLauncher about the packages; it is none itself, and compare() holds it against the run's.
    packages = {n.replace("-unsigned", "") for n in files if not n.endswith(".manifest") and n != "recomplauncher.json"}
    bad += ["SHA256SUMS names %s, not %s" % (sorted(sums), sorted(packages))] if set(sums) != packages else []
    if bad:
        raise Wrong("the draft is not what was signed:\n  " + "\n  ".join(bad))
    print("%s is signed and whole: %d packages, %d signatures. It is a draft until a person publishes it:\n"
          "  gh release edit %s --repo %s --draft=false" % (tag, len(packages), len(signatures_wanted(files)), tag, repo))


def sign(repo, tag, files, more, work, reuse=None, thumbprint="", of_run=None):
    """`files`: what installer/sign-release.ps1 holds the draft against; `of_run`: what the run checked, when those differ."""
    checked = work / "checked.txt"
    checked.write_text("".join("%s *%s\n" % (digest, name) for name, digest in sorted(files.items())), encoding="ascii", newline="\n")
    given = ["-Checked", str(checked)]
    if reuse:
        if not (reuse / "packages").is_dir():
            raise Wrong("%s is no dry run's --work folder: it holds no packages" % reuse)
        given += ["-CachedDir", str(reuse / "packages"), "-DefenderRecord", str(reuse / "defender-clean.txt")]
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TREE / "installer" / "sign-release.ps1"),
                           "-Tag", tag, "-Repository", repo, *given, *more])
    if done.returncode != 0:
        raise Wrong("installer/sign-release.ps1 ended with %d: read what it says above, then run this again" % done.returncode)
    assets, _ = the_draft(repo, tag)
    if thumbprint:
        files = with_authenticode(repo, tag, of_run or files, assets, thumbprint, work / "signed", after=True)
    whole(repo, tag, files, assets)


def main():
    if sys.argv[1:2] == ["--tool"]:
        try:
            tool(sys.argv[2:])
        except (Wrong, OSError, IndexError, ValueError) as wrong:
            sys.exit("release_finish.py: %s" % wrong)
        return
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("tag")
    p.add_argument("--repo", default="keepvaibin/nebula")
    p.add_argument("--run", type=int, help="the run's number, for one started by hand")
    p.add_argument("--work", type=pathlib.Path, help="a new folder for the downloads (a dry run keeps them there)")
    p.add_argument("--dry-run", action="store_true")
    p.add_argument("--reuse", type=pathlib.Path, help="a dry run's --work folder: its downloads are checked again and signed")
    p.add_argument("--allow-dirty", action="store_true", help="this checkout may be another commit than the tag's, or have changes")
    own, more = sys.argv[1:], []
    if "--" in own:
        own, more = own[:own.index("--")], own[own.index("--") + 1:]
    a = p.parse_args(own)
    if a.dry_run and a.reuse:
        p.error("--reuse is for the signing")
    if a.dry_run == bool(more):
        p.error("--dry-run, or `--` and what installer/sign-release.ps1 is given")
    work = a.work or pathlib.Path(tempfile.mkdtemp(prefix="nebula-release-"))
    try:
        if a.work:
            work.mkdir(parents=True)
        commit = gh("api", "repos/%s/commits/%s" % (a.repo, a.tag), "--jq", ".sha").strip()
        if a.allow_dirty:
            print("--allow-dirty: this checkout is not held against %s" % commit[:10], flush=True)
        else:
            the_checkout(commit)
        run = the_run(a.repo, a.tag, commit, a.run)
        files = checked_files(a.repo, run, work / "checked")
        assets, body = the_draft(a.repo, a.tag)
        # The small file a signing that broke off sent for release-join.yml (tools/release_apk.py). The next signing sends its own.
        for left in [n for n in assets if n.endswith("-Android.apk.signature") and n[:-len(".signature")].replace(".apk", "-unsigned.apk") in files]:
            print("%s is left from a signing that broke off: %s" % (left, "a signing takes it away" if a.dry_run else "taken away"), flush=True)
            if not a.dry_run:
                delete_asset(a.repo, a.tag, left)
            del assets[left]
        thumbprint = option_of(more, "AuthenticodeCert")
        reuse, of_run = a.reuse, files
        if thumbprint:
            taken = with_authenticode(a.repo, a.tag, files, assets, thumbprint, work / "draft", after=False)
            if taken != files and reuse:
                print("the draft's Setup is Authenticode-signed since the dry run: --reuse is left out, every package is downloaded again", flush=True)
                reuse = None
            files = taken
        bad, unknown = compare(files, assets)
        if bad or unknown:
            raise Wrong("the draft is not what run %d checked:\n  %s" % (run, "\n  ".join(bad + ["%s: nobody here made it" % n for n in unknown])))
        print("%s: run %d ended green on %s; %d files on the draft, each as it was checked" % (a.tag, run, commit[:10], len(files)), flush=True)
        if a.dry_run:
            dry_run(a.repo, a.tag, files, assets, body, work)
        else:
            sign(a.repo, a.tag, files, more, work, reuse, thumbprint, of_run)
    except (Wrong, OSError, ValueError, KeyError) as wrong:
        sys.exit("release_finish.py: %s" % wrong)
    finally:
        if not a.work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
