#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""What GitHub's jobs keep between runs, kept small and checked (.github/actions/compiler-cache, compiler-cache-save, cargo-cache,
luma-cache, luma-cache-save).

    ci_cache.py opened TEMP          after the caches came back: notes what is in TEMP/sccache and TEMP/program-stages
    ci_cache.py closing TEMP STATUS  at the job's end: drops what this build did not use, and says whether the rest is worth saving. STATUS
                                     is GitHub's job.status: after a failure nothing that was kept is dropped, and a job that was
                                     cancelled saves nothing
    ci_cache.py luma-opened TEMP     the same two for TEMP/luma-cache, the row generator's results (instrument.py NEBULA_LUMA_CACHE)
    ci_cache.py luma-closing TEMP STATUS
    ci_cache.py crates HOME LOCK     every kept crate in HOME/registry/cache is the one Cargo.lock names, by its SHA-256

A repository has 10 GB for all of its caches, and a full set of the check workflow's is most of that. Every push to main wrote a second
set, whatever it changed, and GitHub then dropped the entries longest unused. So an entry holds what one build used, and is written again
only when that is something else: sccache sets a file's time when it reads or writes it, so a file older than `opened` was not used.
"""
import hashlib
import json
import os
import pathlib
import re
import sys

NEW_SHARE = 0.05      # of the entry's bytes: what a run compiled that the kept entry has not
UNUSED_SHARE = 0.25   # of the kept entry's bytes: what no build uses any more


def files(folder):
    """path -> (size, time) of everything under the folder but sccache's own tag files."""
    found = {}
    for base, _, names in os.walk(folder):
        for name in names:
            path = os.path.join(base, name)
            at = os.stat(path)
            if name != "CACHEDIR.TAG":
                found[os.path.relpath(path, folder).replace(os.sep, "/")] = (at.st_size, at.st_mtime_ns)
    return found


def opened(temp):
    kept = {name: files(temp / name) for name in ("sccache", "program-stages")}
    # The time as this disk writes it: a file touched from here on is not older.
    mark = temp / "ci-cache-opened"
    mark.write_bytes(b"")
    now = mark.stat().st_mtime_ns
    (temp / "ci-cache-opened.json").write_text(json.dumps({"time": now, "kept": {n: sorted(f) for n, f in kept.items()}}), encoding="utf-8")
    for name, found in kept.items():
        print("%s: %d files, %.0f MB kept from an earlier run" % (name, len(found), sum(s for s, _ in found.values()) / 1e6))


def ended(status):
    if status not in ("success", "failure", "cancelled"):
        raise SystemExit("ci_cache.py: closing after '%s': success, failure or cancelled" % status)


def output(**values):
    out = os.environ.get("GITHUB_OUTPUT")
    if out:
        with open(out, "a", encoding="utf-8") as to:
            to.write("".join("%s=%s\n" % (key.replace("_", "-"), value) for key, value in values.items()))


def luma_opened(temp):
    folder = temp / "luma-cache"
    kept = sorted(name for name in files(folder) if name.endswith(".entry"))
    mark = temp / "ci-cache-luma-opened"
    mark.write_bytes(b"")
    (temp / "ci-cache-luma-opened.json").write_text(json.dumps({"time": mark.stat().st_mtime_ns, "kept": kept}), encoding="utf-8")
    print("row generator: %d results kept from an earlier run" % len(kept))


def luma_closing(temp, status):
    """An entry is named by its bytes, and instrument.py sets the time of one it takes: what a green build neither took nor wrote is
    dropped, and the folder is saved when it holds other entries than the kept one. Its name (output `digest`) is made of theirs."""
    ended(status)
    note = json.loads((temp / "ci-cache-luma-opened.json").read_text(encoding="utf-8"))
    folder, kept = temp / "luma-cache", set(note["kept"])
    now = {name: at for name, at in files(folder).items() if name.endswith(".entry")}
    used = {name for name, (_, time) in now.items() if time >= note["time"]}
    new = used - kept
    if status == "success" and used & kept:
        for name in set(now) - used:
            os.remove(folder / name)
            del now[name]
    total = sum(now[name][0] for name in used)
    idle = sum(size for name, (size, _) in now.items() if name not in used)
    worth = status != "cancelled" and bool(used) and (
        sum(now[name][0] for name in new) > NEW_SHARE * total or (status == "success" and set(now) != kept and len(kept - set(now)) > UNUSED_SHARE * len(kept)))
    digest = hashlib.sha256("\n".join(sorted(now)).encode()).hexdigest()[:32]
    print("row generator: %d results taken, %d new, %.0f MB in the folder (%.0f MB of it unused): %s" % (
        len(used & kept), len(new), (total + idle) / 1e6, idle / 1e6, "saved" if worth else "the kept entry stays"))
    output(worth=str(worth).lower(), digest=digest)
    return worth


def closing(temp, status):
    ended(status)
    note = json.loads((temp / "ci-cache-opened.json").read_text(encoding="utf-8"))
    # sccache
    folder = temp / "sccache"
    kept, now = set(note["kept"]["sccache"]), files(folder)
    used = {name for name, (_, time) in now.items() if time >= note["time"]}
    new = sum(now[name][0] for name in used - kept)
    total = sum(now[name][0] for name in used)
    idle = sum(size for name, (size, _) in now.items() if name in kept and name not in used)
    # Not one kept file used: a build that compiled nothing, a sccache that marks no file, or every compile a miss (another compiler, another
    # version in every command). They look alike, so nothing is dropped; what such a build wrote is saved all the same, or the entry
    # that no build can use would stay for good.
    known = bool(used & kept) or not kept
    if known:
        # With what came from another job's cache (compiler-cache's `also`). A build that stopped half-way did not ask for all it needs.
        for name in set(now) - used - (set() if status == "success" else kept):
            os.remove(folder / name)
    worth = bool(used) and (not kept or new > NEW_SHARE * total or (known and status == "success" and idle > UNUSED_SHARE * (total + idle)))
    if status == "cancelled":
        worth = False
    print("sccache: this build used %.0f MB, %.0f MB of it new; %.0f MB of the kept entry unused%s: %s" % (
        total / 1e6, new / 1e6, idle / 1e6, "" if known else " (this build read nothing of it: nothing dropped)",
        "saved" if worth else "the kept entry stays"))
    # The program stages: the build itself leaves its own set (compile_programs.py drop_spare).
    before, after = set(note["kept"]["program-stages"]), set(files(temp / "program-stages"))
    stages = bool(after) and bool(after - before) and status != "cancelled"
    print("program stages: %d, %d of them new: %s" % (len(after), len(after - before), "saved" if stages else "the kept entry stays"))
    output(worth=str(worth).lower(), stages_worth=str(stages).lower())
    return worth, stages


def crates(home, lock):
    """Cargo holds a crate against Cargo.lock when it fetches it, not when it finds it in its folder."""
    text = lock.read_text(encoding="utf-8")
    named = {}
    for package in text.split("[[package]]")[1:]:
        name, version, digest = (re.search(r'^%s = "([^"]+)"' % key, package, re.M) for key in ("name", "version", "checksum"))
        if digest:
            named["%s-%s.crate" % (name.group(1), version.group(1))] = digest.group(1)
    if not named:
        raise SystemExit("ci_cache.py: %s names no crate" % lock)
    right = dropped = 0
    for path in sorted((home / "registry" / "cache").glob("*/*")):
        if path.is_file() and hashlib.sha256(path.read_bytes()).hexdigest() == named.get(path.name):
            right += 1
        else:
            print("not a crate of %s: %s is deleted" % (lock, path.name))
            path.unlink()
            dropped += 1
    print("%d of %d crates kept from an earlier run, each as Cargo.lock names it (%d deleted)" % (right, len(named), dropped))
    return right, dropped


def main(args):
    if len(args) == 2 and args[0] == "opened":
        opened(pathlib.Path(args[1]))
    elif len(args) == 3 and args[0] == "closing":
        closing(pathlib.Path(args[1]), args[2])
    elif len(args) == 2 and args[0] == "luma-opened":
        luma_opened(pathlib.Path(args[1]))
    elif len(args) == 3 and args[0] == "luma-closing":
        luma_closing(pathlib.Path(args[1]), args[2])
    elif len(args) == 3 and args[0] == "crates":
        crates(pathlib.Path(args[1]), pathlib.Path(args[2]))
    else:
        sys.exit(__doc__.split("\n\n")[1])


if __name__ == "__main__":
    main(sys.argv[1:])
