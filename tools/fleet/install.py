"""install.py: puts one commit's fleet tools where every agent runs them, and says so in READY.json.

    python -X utf8 -I tools/fleet/install.py [--to FOLDER]      refuses a tree whose fleet files are not committed

Each file is replaced whole. READY.json names the commit and the hash of every file; `--check` compares them.
"""
import argparse
import hashlib
import json
import os
import pathlib
import subprocess
import sys

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parent.parent
FILES = ["tools/fleet/" + n for n in ("fleet.py", "leases.py", "hosts.py", "winproc.py", "verdict.py", "background.py", "owner_play.py")] + \
        ["tools/gate/" + n for n in ("lockholder.py", "measure_wait.py", "yielding.py", "interactive.py")]


def digest(path):
    return hashlib.sha256(pathlib.Path(path).read_bytes()).hexdigest()


def main():
    p = argparse.ArgumentParser()
    p.add_argument("--to", default="D:/NebulaWork/v2-overhaul/builds/w8-fleet")
    p.add_argument("--git", default="C:/Program Files/Git/cmd/git.exe")
    p.add_argument("--check", action="store_true")
    args = p.parse_args()
    root = pathlib.Path(args.to)
    if args.check:
        ready = json.loads((root / "READY.json").read_text(encoding="utf-8"))
        bad = [n for n, h in ready["files"].items() if not (root / "bin" / n).is_file() or digest(root / "bin" / n) != h]
        print("installed %s: %s" % (ready["commit"][:10], "whole" if not bad else "CHANGED: " + ", ".join(bad)))
        return 1 if bad else 0

    def git(*a):
        return subprocess.run([args.git, "-C", str(TREE), *a], capture_output=True, text=True, check=True).stdout.strip()
    if git("status", "--porcelain", "--", *FILES):
        print("install: the fleet files are not committed", file=sys.stderr)
        return 1
    (root / "bin").mkdir(parents=True, exist_ok=True)
    said = {}
    for name in FILES:
        body, target = (TREE / name).read_bytes(), root / "bin" / pathlib.PurePath(name).name
        aside = target.with_suffix(".new")
        aside.write_bytes(body)
        os.replace(aside, target)
        said[target.name] = hashlib.sha256(body).hexdigest()
    aside = root / "READY.new"
    aside.write_text(json.dumps({"commit": git("rev-parse", "HEAD"), "files": said}, indent=1) + "\n", encoding="utf-8", newline="\n")
    os.replace(aside, root / "READY.json")
    print("installed %s in %s" % (git("rev-parse", "--short", "HEAD"), root / "bin"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
