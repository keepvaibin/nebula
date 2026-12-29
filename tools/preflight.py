#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""The first job of check.yml and release.yml: what a commit can be refused for without compiling anything, in about a minute.

    preflight.py [--jobs N]        all of it, on this checkout (GitHub's Ubuntu, or any PC with PowerShell)
    preflight.py --list            what it runs, and what it leaves out and why

- tools/release_check.ps1 -SourceOnly: every tracked file as the release check reads it (private paths, secrets, names a release may not
  have). It is the scan each package's release check did at the end of a run.
- The checks of the tree that need no build, which the jobs behind this one run again where they were: tools/audit_repo.ps1 (no game
  content, no credentials) and CHECKS below.
- The gate's own tests (tools/gate/tests/*_test.py): the workflows' order, what they pin and keep, NASM, the release's tools.
  tools/gate/preflight_skips.tsv names each test that is left out and why; a test added to the folder runs here from then on.
The rest of the workflow waits for it: no compiler starts on a commit that would be refused at the end.
Exit 0 when everything passed. The output of whatever failed is shown whole.
"""
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys
import time

TREE = pathlib.Path(__file__).resolve().parents[1]
# These always run: a run without one of them proves less than its name says.
ALWAYS = ("release_check_source", "nasm_build", "release_graph", "release_workflow", "pinned_downloads", "pinned_tools", "github_rule",
          "release_guard", "release_finish", "preflight", "strictness", "unit_list_static", "sdl_sources", "apple_workflow")
# The tree's checks in Python, as the workflows' jobs run them. (console_census.py counts for half a minute and stays in the Linux unit job.)
CHECKS = (("cast_check", ["tools/verify/cast_check.py", "."]), ("byte_order_check", ["tools/verify/byte_order_check.py", "."]), ("nebula_text --check", ["tools/nebula_text.py", "--check"]),
          ("check_platform_items", ["tools/check_platform_items.py", "."]), ("check_sdl_sources", ["platform/sdl/check_sdl_sources.py", "."]))
LIMIT = 180  # seconds for one of them


def tests(tree):
    """(what runs, {what is left out: why}, what is wrong with the list)"""
    there = sorted(p.name[:-len("_test.py")] for p in (tree / "tools" / "gate" / "tests").glob("*_test.py"))
    out, wrong = {}, []
    for line in (tree / "tools" / "gate" / "preflight_skips.tsv").read_text(encoding="utf-8").splitlines():
        if line.startswith("#") or not line.strip() or line == "test\twhy":
            continue
        name, _, why = line.partition("\t")
        if name in out or name not in there or not why.strip():
            wrong.append("preflight_skips.tsv: %s is there twice, names no test of tools/gate/tests, or has no reason" % name)
        out[name] = why
    for name in ALWAYS:
        if name in out or name not in there:
            wrong.append("%s_test.py is not run, and has to be" % name)
    return [name for name in there if name not in out], out, wrong


def powershell():
    for name in ("pwsh", "powershell"):
        if shutil.which(name):
            return shutil.which(name)
    return None


def one(name, command, tree):
    env = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    begun = time.monotonic()
    try:
        done = subprocess.run(command, cwd=tree, env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                              timeout=LIMIT, encoding="utf-8", errors="replace")
        code, said = done.returncode, done.stdout
    except subprocess.TimeoutExpired as late:
        said = late.stdout or ""  # bytes or text, by the system
        code, said = "no end after %d s" % LIMIT, said.decode("utf-8", "replace") if isinstance(said, bytes) else said
    return name, code, said, time.monotonic() - begun


def main(args):
    run, out, wrong = tests(TREE)
    if args == ["--list"]:
        print("runs: release_check -SourceOnly, audit_repo, %s" % ", ".join([name for name, _ in CHECKS] + run))
        print("left out:\n" + "\n".join("  %-22s %s" % row for row in out.items()))
        return 1 if wrong else 0
    jobs = int(args[1]) if len(args) == 2 and args[0] == "--jobs" else None if not args else sys.exit(__doc__.split("\n\n")[1])
    begun, shell = time.monotonic(), powershell()
    if not shell:
        wrong.append("no PowerShell here: the sources are not checked")
    script = [shell, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File"]
    work = [("release_check -SourceOnly", script + [str(TREE / "tools" / "release_check.ps1"), "-SourceOnly", "-NoPrivateTerms"]),
            ("audit_repo", script + [str(TREE / "tools" / "audit_repo.ps1")])] if shell else []
    work += [(name, [sys.executable, "-X", "utf8", "-I", *what]) for name, what in CHECKS]
    work += [(name, [sys.executable, "-X", "utf8", "-I", str(TREE / "tools" / "gate" / "tests" / (name + "_test.py"))]) for name in run]
    bad = 0
    with concurrent.futures.ThreadPoolExecutor(jobs or (os.cpu_count() or 4)) as pool:
        for name, code, said, seconds in pool.map(lambda job: one(*job, TREE), work):
            print("%-4s %-26s %5.1f s" % ("ok" if code == 0 else "FAIL", name, seconds), flush=True)
            if code != 0:
                bad += 1
                print("---- %s (exit %s)\n%s\n----" % (name, code, said.rstrip()), flush=True)
    for line in wrong:
        print("FAIL " + line)
    print("preflight: %s, %d checks in %.0f s (%d tests left out: tools/gate/preflight_skips.tsv)" % (
        "%d failure(s)" % (bad + len(wrong)) if bad or wrong else "passed", len(work), time.monotonic() - begun, len(out)))
    return 1 if bad or wrong else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
