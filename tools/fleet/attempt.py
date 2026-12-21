#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""attempt.py: runs one case of a frozen list and writes what verdict.py reads of it, nebula-result.json (D-15).

    attempt.py --frozen FROZEN.json --seal SEAL --id CASE --out FOLDER --checkout TREE [--file NAME=PATH ...] [--target T] -- COMMAND ...

FOLDER is a new one: an attempt is never made over another. `{out}` in COMMAND is FOLDER. The command runs with NEBULA_MANIFEST_SEAL set
and leaves the case's artifacts in FOLDER; the test harness leaves them in a folder of its own inside it, and the result is then written
there. --file names each program and data file the case has a hash of: it is hashed before and after the run. A command may leave
observed.json ({name: value}), what it saw that no log of the game says.

This tool judges nothing. It writes what happened, also when that is a failure; `verdict.py judge` says what it is worth.
Exit codes: 0 the command ended with 0, 1 it did not, 2 no attempt was made.
"""
import argparse
import json
import os
import pathlib
import subprocess
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import verdict  # noqa: E402

GIT = next((g for g in ("C:/Program Files/Git/cmd/git.exe",) if os.path.exists(g)), "git")


def tree_of(checkout):
    """(commit, whether something in it is not committed)."""
    def git(*a):
        r = subprocess.run([GIT, "-C", str(checkout), *a], capture_output=True, text=True, encoding="utf-8")
        if r.returncode != 0:
            raise verdict.Bad("%s is no checkout: %s" % (checkout, r.stderr.strip()[-200:]))
        return r.stdout.strip()
    return git("rev-parse", "HEAD"), bool(git("status", "--porcelain"))


def result_folder(out):
    """Where the run's own result.json lies: FOLDER, or the one folder in it that has one."""
    found = [p.parent for p in sorted(out.rglob("result.json"))]
    return found[0] if len(found) == 1 else out


def observed_in(folder):
    seen = {}
    if (folder / "result.json").is_file():
        r = verdict.load(folder / "result.json")
        seen = {k: r[k] for k in ("renderer",) if isinstance(r.get(k), str)}
    if (folder / "observed.json").is_file():
        seen.update(verdict.load(folder / "observed.json"))
    return seen


def attempt(args, command):
    frozen = verdict.load(args.frozen)
    if verdict.sha(args.frozen) != args.seal:
        raise verdict.Bad("the list of cases is not the one the seal is of")
    case = next((c for c in frozen.get("cases") or [] if c.get("id") == args.id), None)
    if case is None:
        raise verdict.Bad("%s is no case of the list" % args.id)
    files = dict(f.split("=", 1) for f in args.file)
    unnamed = sorted(set(case.get("builds") or {}) - set(files))
    if unnamed:
        raise verdict.Bad("no --file for %s" % ", ".join(unnamed))
    out = pathlib.Path(args.out).resolve()
    if out.exists():
        raise verdict.Bad("%s is there already: an attempt is not made over another" % out)
    start = time.monotonic()
    commit, dirty = tree_of(args.checkout)
    inputs = {name: verdict.sha(path) for name, path in files.items()}
    out.mkdir(parents=True)
    spans = {"request": 0.0}
    result = {"schema": verdict.RESULT, "id": args.id, "attempt": "%s-%d-%d" % (args.id, time.time_ns(), os.getpid()), "manifest": args.seal,
              "commit": commit, "dirty": dirty, "target": args.target or case["target"], "inputs": inputs, "spans": spans,
              "command": command}
    code = None
    try:
        ran = subprocess.Popen([a.replace("{out}", str(out)) for a in command], cwd=args.checkout, env={**os.environ, "NEBULA_MANIFEST_SEAL": args.seal})
        spans["launch"] = time.monotonic() - start
        code = ran.wait()
        spans["end"] = time.monotonic() - start
    except OSError as e:
        result["why"] = "the command did not start: %s" % e
    changed = sorted(name for name, path in files.items() if not os.path.isfile(path) or verdict.sha(path) != inputs[name])
    if changed:
        result["why"] = "%s changed while the case ran" % ", ".join(changed)
        result["inputs"] = {n: v for n, v in inputs.items() if n not in changed}
    folder = result_folder(out)
    try:
        result["observed"] = observed_in(folder)
    except verdict.Bad as e:
        result["observed"], result["why"] = {}, str(e)
    good = code == 0 and not changed and "why" not in result
    result.update(exit=code, raw_status="pass" if code == 0 else "fail", state="not-run" if code is None else "pass" if good else "fail",
                  artifacts={n: verdict.sha(folder / n) for n in case.get("artifacts", []) if (folder / n).is_file()})
    verdict.write(folder / "nebula-result.json", result)
    print("attempt: %s: %s, exit %s: %s" % (args.id, result["state"], code, folder / "nebula-result.json"))
    return 0 if good else 1


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    if "--" not in argv:
        print("attempt: no command: -- COMMAND ...", file=sys.stderr)
        return 2
    cut = argv.index("--")
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    for name in ("frozen", "seal", "id", "out", "checkout"):
        p.add_argument("--" + name, required=True)
    p.add_argument("--file", action="append", default=[], metavar="NAME=PATH")
    p.add_argument("--target")
    args = p.parse_args(argv[:cut])
    try:
        if not argv[cut + 1:]:
            raise verdict.Bad("no command")
        return attempt(args, argv[cut + 1:])
    except (verdict.Bad, OSError, ValueError) as e:
        print("attempt: no attempt was made: %s" % e, file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
