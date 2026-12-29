#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""Whether a release run builds the ray tracing denoiser's plug-in (release.yml's denoiser-plan job).

    denoiser_plan.py --repo OWNER/NAME --work FOLDER [--rebuild]

Players download the archives runtime/include/galaxy/nrd_packages.h names, by their SHA-256, from the release it names. A
hotfix that changes nothing of the plug-in goes on naming the last release's, and building it again gives archives nobody
gets. So it is left out when all of this holds, and built when any of it does not, or cannot be told:

- every archive the table names lies on its release, and tools/nrd_plugin/pack.py check passes them;
- everything that goes into the plug-in is as it was in that release's commit (`parts`): its folder with the commits of NRD and
  what NRD builds with (tools/nrd_plugin/CMakeLists.txt), the headers it takes from the runtime, SPIRV-Cross's pin, the shader
  compiler's, the MSVC environment's script, and the runners, options and steps of the jobs that build it.

A release download is tried three times, and git fetches with GH_TOKEN, so that a slow or a counted connection does not build
the plug-in (or fail) by itself. Prints the reasons and writes build=true or build=false to GITHUB_OUTPUT. release.yml's denoiser-check job asks the release for
the archives again in every release run, whatever this says. Needs gh (GH_TOKEN) and git. The release's commit is fetched into a
repository of its own under FOLDER: the checkout this runs in is only read.
"""
import argparse
import base64
import os
import pathlib
import re
import subprocess
import sys
import time

TREE = pathlib.Path(__file__).resolve().parent.parent
PACK = TREE / "tools" / "nrd_plugin" / "pack.py"
WORKFLOW = ".github/workflows/release.yml"
JOBS = ("denoiser-windows", "denoiser")
SYSTEMS = ("win64", "linux64", "macos")
ADDRESS = re.compile(r"^https://github\.com/([^/]+/[^/]+)/releases/download/([^/]+)/([^/]+)$")
# git finds the repository by the folder it is started in, not by what a hook or another tool left in the environment.
CLEAN = {name: value for name, value in os.environ.items() if name not in ("GIT_DIR", "GIT_WORK_TREE", "GIT_INDEX_FILE", "GIT_COMMON_DIR")}


class Untold(Exception):
    """Something this script has to know and does not find: the plug-in is built."""


def signed_in(environment):
    """`environment` for a git that talks to GitHub as GH_TOKEN: a header in git's configuration from the environment, so the token is
    on no command line, in no message and in no file."""
    token = environment.get("GH_TOKEN")
    if not token:
        return environment
    at = int(environment.get("GIT_CONFIG_COUNT", "0"))
    header = "AUTHORIZATION: basic " + base64.b64encode(("x-access-token:" + token).encode()).decode()
    return dict(environment, GIT_CONFIG_COUNT=str(at + 1), **{"GIT_CONFIG_KEY_%d" % at: "http.https://github.com/.extraheader",
                                                             "GIT_CONFIG_VALUE_%d" % at: header})


def tried(*command, pause=5, **how):
    """run(), up to three times: for what only asks or downloads."""
    for attempt in (1, 2):
        try:
            return run(*command, **how)
        except Untold as wrong:
            print("%s (attempt %d of 3)" % (wrong, attempt), flush=True)
            time.sleep(pause * attempt)
    return run(*command, **how)


def run(*command, cwd=TREE, environment=None):
    done = subprocess.run(command, cwd=cwd, capture_output=True, text=True, encoding="utf-8", env=environment or CLEAN)
    if done.returncode != 0:
        raise Untold("%s: %s" % (" ".join(map(str, command[:4])), (done.stderr or done.stdout).strip()[-300:]))
    return done.stdout


def one(pattern, text, what):
    found = re.findall(pattern, text, re.M)
    if len(found) != 1:
        raise Untold("%s: found %d times, not once" % (what, len(found)))
    return found[0]


def job_text(workflow, job):
    return one(r"(?s)^  %s:\n(.*?)(?=^  [a-z][a-z-]*:\n|\Z)" % re.escape(job), workflow, "job %s of release.yml" % job)


def job_parts(workflow, job):
    """What of a job makes the archive: its runner and matrix, its environment, and each step that runs a command."""
    head, _, steps = job_text(workflow, job).partition("    steps:\n")
    if not steps:
        raise Untold("job %s has no steps" % job)
    kept = [line for line in head.splitlines() if line.strip() and not re.match(r"    (?:name|needs|if|timeout-minutes): |\s*#", line)]
    for step in re.split(r"(?m)^      - ", steps)[1:]:
        # How the pinned shader compiler gets there is not what it is: its SHA-256 is a part of its own.
        if re.search(r"(?m)^(?: {8})?run:", step) and not step.startswith("name: DirectX Shader Compiler"):
            kept += [line.strip() for line in step.splitlines() if line.strip() and not line.lstrip().startswith("#")]
    return "\n".join(kept)


def parts(show, tree):
    """name -> text of everything that goes into the plug-in. show(path): a file's text; tree(path): a folder's git object."""
    workflow, deps = show(WORKFLOW), show("tools/fetch_build_deps.sh")
    found = {"tools/nrd_plugin": tree("tools/nrd_plugin"), "tools/enter_msvc_environment.ps1": show("tools/enter_msvc_environment.ps1"),
             "SPIRV-Cross's pin": one(r'"SPIRV-Cross-\$VULKAN_SDK" ([0-9a-f]{64})$', deps, "SPIRV-Cross's pin"),
             "DXC_SHA256": one(r"^  DXC_SHA256: (\S+)$", workflow, "DXC_SHA256")}
    for job in JOBS:
        found["the job " + job] = job_parts(workflow, job)
    # The runtime's headers, with those they take themselves.
    waiting = ["galaxy/render/rt/rt_nrd_abi.h"]
    while waiting:
        header = "runtime/include/" + waiting.pop()
        if header not in found:
            found[header] = show(header)
            waiting += re.findall(r'^\s*#\s*include\s+"(galaxy/[^"]+)"', found[header], re.M)
    return found


def at_commit(repository, commit):
    return parts(lambda path: run("git", "show", "%s:%s" % (commit, path), cwd=repository).replace("\r\n", "\n"),
                 lambda path: run("git", "rev-parse", "%s:%s" % (commit, path), cwd=repository).strip())


def table():
    """system -> (repository, tag, file) of what nrd_packages.h names."""
    named = {}
    for system in SYSTEMS:
        address = (run(sys.executable, "-X", "utf8", "-I", str(PACK), "list", system).split() or [""])[0]
        match = ADDRESS.match(address)
        if not match:
            raise Untold("nrd_packages.h names no archive on a GitHub release for %s: %r" % (system, address))
        named[system] = match.groups()
    return named


def reasons(repo, work):
    """Why the plug-in is built: [] when nothing asks for it."""
    named = table()
    tags = sorted({tag for _, tag, _ in named.values()})
    if any(where.lower() != repo.lower() for where, _, _ in named.values()) or len(tags) != 1:
        return ["the archives are not all on one release of %s: %s" % (repo, named)]
    archives, release = work / "archives", work / "release.git"
    archives.mkdir(parents=True, exist_ok=True)
    for _, tag, name in named.values():
        tried("gh", "release", "download", tag, "--repo", repo, "--pattern", name, "--dir", str(archives), "--clobber")
    print(run(sys.executable, "-X", "utf8", "-I", str(PACK), "check", str(archives)).strip())
    run("git", "init", "-q", "--bare", str(release), cwd=work)
    tried("git", "--git-dir", str(release), "fetch", "-q", "--depth", "1", "https://github.com/%s.git" % repo, "refs/tags/" + tags[0], cwd=work,
          environment=signed_in(CLEAN))
    before, now = at_commit(release, "FETCH_HEAD"), at_commit(TREE, "HEAD")
    print("compared with %s: %s" % (tags[0], ", ".join(sorted(now))))
    return ["%s is not what it was in %s" % (name, tags[0]) for name in sorted(set(before) | set(now)) if before.get(name) != now.get(name)]


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--repo", required=True)
    p.add_argument("--work", required=True, type=pathlib.Path)
    p.add_argument("--rebuild", action="store_true")
    a = p.parse_args()
    if a.rebuild:
        why = ["asked for (rebuild denoiser)"]
    else:
        try:
            why = reasons(a.repo, a.work.resolve())
        except (Untold, OSError) as wrong:
            why = ["it cannot be told whether it is needed: %s" % wrong]
    print("\n".join("the plug-in is built: %s" % line for line in why) or
          "the plug-in is not built: its archives are on their release as named, and nothing that goes into it changed")
    if os.environ.get("GITHUB_OUTPUT"):
        with open(os.environ["GITHUB_OUTPUT"], "a", encoding="utf-8") as out:
            out.write("build=%s\n" % ("true" if why else "false"))


if __name__ == "__main__":
    main()
