#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The release PC's part of a release, after the release workflow ended green (docs/releasing.md has the whole way).

    release_finish.py TAG --dry-run [--run ID] [--work FOLDER]
    release_finish.py TAG [--run ID] -- -AndroidSigning <signing.properties> -Evidence <folder>

GitHub builds, checks and uploads every package; this PC holds the keys and signs. Both ways first ask GitHub, and stop at the
first answer that is not right:

1. the release workflow's run for this tag, on the tag's commit, ended with success: every job of it, the denoiser's archives and
   the Intel Mac too;
2. the release is still a draft;
3. every package on it is, by SHA-256, the file that run checked (the artifacts checked-*, .github/actions/release-check), and
   nothing is on it that nobody made: files are named that are neither the run's, nor signatures, nor the denoiser's.

--dry-run then downloads the packages, holds them against the same SHA-256, and runs tools/release_check.ps1 on them with
Defender, this PC's private terms and the draft's notes, as the signing does first. No key is read, nothing is sent.

Without it, installer/sign-release.ps1 is run with what follows `--` (it downloads and checks the packages again, signs, and sends
the signatures; of the Android app only its signature, tools/release_apk.py). Then the draft is held against what was signed:
every package still the run's, every signature there, SHA256SUMS naming what GitHub has. The release stays a draft: publishing it
is a person's last step.
"""
import argparse
import hashlib
import json
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parent.parent
PACKAGES = ("windows-setup", "linux-x64", "macos-universal", "android")


class Wrong(Exception):
    pass


def gh(*args):
    done = subprocess.run(["gh", *args], capture_output=True, text=True, encoding="utf-8")
    if done.returncode != 0:
        raise Wrong("gh %s: %s" % (" ".join(args[:3]), (done.stderr or done.stdout).strip()[-300:]))
    return done.stdout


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
    for name in sorted(files):
        if name not in assets:
            print("%s is signed already: its unsigned app is gone" % name)
            continue
        gh("release", "download", tag, "--repo", repo, "--pattern", name, "--dir", str(packages))
        if sha256(packages / name) != files[name]:
            raise Wrong("%s as downloaded is not the file that was checked: run this again" % name)
        print("%s: %d bytes, as checked" % (name, (packages / name).stat().st_size), flush=True)
    notes = work / "notes.md"
    notes.write_text(body, encoding="utf-8")
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TREE / "tools" / "release_check.ps1"),
                           "-Path", str(packages), "-ReleaseNotes", str(notes), "-NotSignedYet"])
    if done.returncode != 0:
        raise Wrong("the release check refused the packages or the notes: nothing may be signed")
    print("dry run: every package is the run's and passes the release check with Defender and the private terms.\n"
          "To be signed: the Android app, and %s" % ", ".join(n[:-4] for n in signatures_wanted(files)))


def sign(repo, tag, files, more):
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(TREE / "installer" / "sign-release.ps1"),
                           "-Tag", tag, "-Repository", repo, *more])
    if done.returncode != 0:
        raise Wrong("installer/sign-release.ps1 ended with %d: read what it says above, then run this again" % done.returncode)
    assets, _ = the_draft(repo, tag)
    bad, _ = compare(files, assets, signed=True)
    bad += ["%s is not on the release" % n for n in signatures_wanted(files) + ["SHA256SUMS"] if n not in assets]
    bad += ["%s is still on the release" % n for n in files if n.endswith("-unsigned.apk") and n in assets]
    with tempfile.TemporaryDirectory(prefix="release-sums-") as folder:
        gh("release", "download", tag, "--repo", repo, "--pattern", "SHA256SUMS", "--dir", folder)
        sums = dict(reversed(line.split(" *")) for line in pathlib.Path(folder, "SHA256SUMS").read_text(encoding="utf-8").splitlines())
    bad += ["SHA256SUMS says %s of %s, GitHub has %s" % (digest, name, assets.get(name)) for name, digest in sums.items() if assets.get(name) != digest]
    packages = {n.replace("-unsigned", "") for n in files if not n.endswith(".manifest")}
    bad += ["SHA256SUMS names %s, not %s" % (sorted(sums), sorted(packages))] if set(sums) != packages else []
    if bad:
        raise Wrong("the draft is not what was signed:\n  " + "\n  ".join(bad))
    print("%s is signed and whole: %d packages, %d signatures. It is a draft until a person publishes it:\n"
          "  gh release edit %s --repo %s --draft=false" % (tag, len(packages), len(signatures_wanted(files)), tag, repo))


def main():
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("tag")
    p.add_argument("--repo", default="keepvaibin/nebula")
    p.add_argument("--run", type=int, help="the run's number, for one started by hand")
    p.add_argument("--work", type=pathlib.Path, help="a new folder for the downloads (a dry run keeps them there)")
    p.add_argument("--dry-run", action="store_true")
    own, more = sys.argv[1:], []
    if "--" in own:
        own, more = own[:own.index("--")], own[own.index("--") + 1:]
    a = p.parse_args(own)
    if a.dry_run == bool(more):
        p.error("--dry-run, or `--` and what installer/sign-release.ps1 is given")
    work = a.work or pathlib.Path(tempfile.mkdtemp(prefix="nebula-release-"))
    try:
        if a.work:
            work.mkdir(parents=True)
        commit = gh("api", "repos/%s/commits/%s" % (a.repo, a.tag), "--jq", ".sha").strip()
        run = the_run(a.repo, a.tag, commit, a.run)
        files = checked_files(a.repo, run, work / "checked")
        assets, body = the_draft(a.repo, a.tag)
        bad, unknown = compare(files, assets)
        if bad or unknown:
            raise Wrong("the draft is not what run %d checked:\n  %s" % (run, "\n  ".join(bad + ["%s: nobody here made it" % n for n in unknown])))
        print("%s: run %d ended green on %s; %d files on the draft, each as it was checked" % (a.tag, run, commit[:10], len(files)), flush=True)
        if a.dry_run:
            dry_run(a.repo, a.tag, files, assets, body, work)
        else:
            sign(a.repo, a.tag, files, more)
    except (Wrong, OSError, ValueError, KeyError) as wrong:
        sys.exit("release_finish.py: %s" % wrong)
    finally:
        if not a.work:
            shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    main()
