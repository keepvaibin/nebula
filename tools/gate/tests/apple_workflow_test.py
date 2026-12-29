#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""apple_workflow_test.py: apple.yml, which no push to main starts, keeps building as Check's Mac jobs do.

    python -X utf8 -I tools/gate/tests/apple_workflow_test.py

It runs every night on main; it takes the pinned LLVM and pinned downloads (no curl of its own); NASM is there and required; the
compiler caches it reads are ones check.yml's Mac jobs keep; its logs go up with check.yml's upload-artifact; and Rosetta is
installed as root, with what it says shown."""
import pathlib
import re
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]


def read(name):
    return (TREE / ".github" / "workflows" / name).read_text(encoding="utf-8").replace("\r\n", "\n")


def job(text, name):
    match = re.search(r"^  %s:\n(.*?)(?=^  [\w-]+:\n|\Z)" % re.escape(name), text, re.M | re.S)
    return match.group(1) if match else ""


def kept_caches(check):
    """The names check.yml's Mac part jobs keep their compiler caches under."""
    part = job(check, "macos-part")
    template = re.search(r"uses: \./\.github/actions/compiler-cache\n\s+with:\n\s+name: (.+)\n", part)
    names = {template.group(1).strip()} if template else set()
    for key, values in re.findall(r"^        (\w+): \[([^\]]*)\]$", part, re.M):
        names = {n.replace("${{ matrix.%s }}" % key, v.strip()) for n in names for v in values.split(",")}
    return names


def faults(apple, check):
    out, mac = [], job(apple, "apple")
    if not re.search(r"^  schedule:\n    - cron: '\d+ \d+ \* \* \*'\n", apple, re.M):
        out.append("nothing starts it every night")
    if "uses: ./.github/actions/llvm\n" not in mac or "folder: ~/nebula-tools/toolchain/llvm\n" not in mac:
        out.append("the pinned LLVM is not taken")
    if re.search(r"^[^#\n]*\bcurl\b", apple, re.M):
        out.append("a curl of its own: tools/pinned_download.sh fetches what is pinned")
    if "NEBULA_REQUIRE_NASM: 'ON'\n" not in mac or not re.search(r"brew install [^\n]*\bnasm\b", mac):
        out.append("NASM is not there and required")
    read_names = set(re.findall(r"^          (?:name|also): (macos-[\w-]+)$", mac, re.M)) | set(re.findall(r"restore-keys: sccache-(macos-[\w-]+?)-\$\{\{", mac))
    kept = kept_caches(check)
    if not kept or read_names != kept:
        out.append("the compiler caches read (%s) are not those check.yml keeps (%s)" % (sorted(read_names), sorted(kept)))
    upload = re.search(r"actions/upload-artifact@\w+", check)
    if not upload or set(re.findall(r"actions/upload-artifact@\w+", apple)) != {upload.group(0)}:
        out.append("upload-artifact is not check.yml's")
    if not re.search(r"\|\| sudo softwareupdate --install-rosetta --agree-to-license\n", mac):
        out.append("Rosetta is not installed as root, with what it says shown")
    if re.search(r"sccache --show-stats(?! \|\| true)", mac):
        out.append("the compiler cache's figures can fail the job")
    return out


def main():
    apple, check = read("apple.yml"), read("check.yml")
    failures = faults(apple, check)
    for what, old, new, words in (
            ("no nightly run", "  schedule:\n", "  scheduled:\n", "every night"),
            ("another LLVM", "uses: ./.github/actions/llvm\n", "run: brew install llvm\n", "pinned LLVM"),
            ("a bare curl", "          brew install ninja nasm\n", "          brew install ninja nasm\n          curl -fsSL -o x y\n", "curl"),
            ("NASM not required", "NEBULA_REQUIRE_NASM: 'ON'", "NEBULA_REQUIRE_NASM: 'OFF'", "NASM"),
            ("an old cache name", "name: macos-arm64-game\n", "name: macos-arm64\n", "compiler caches"),
            ("an old upload-artifact", "actions/upload-artifact@", "actions/upload-artifact@0", "upload-artifact"),
            ("Rosetta without sudo", "sudo softwareupdate", "softwareupdate", "Rosetta"),
            ("figures that can fail the job", "sccache --show-stats || true", "sccache --show-stats", "figures")):
        planted = apple.replace(old, new, 1)
        said = faults(planted, check)
        if planted == apple or not any(words in line for line in said):
            failures.append("planted, %s: %s" % (what, said))
    for line in failures:
        print("apple_workflow_test: " + line)
    print("apple_workflow_test: %s" % ("FAIL" if failures else "pass"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
