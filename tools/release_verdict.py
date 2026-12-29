#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""release_verdict.py: whether a package of a release was tested as it is (D-15, D-32).

    release_verdict.py prepare --package FILE --commit SHA --out FOLDER      the package's cases, frozen, and their seal
    release_verdict.py check   --package FILE --commit SHA --evidence FOLDER

tools/release_cases.json says what each package must have shown, and names each program by its place in the package: Setup holds the game
and its starter as two files called Nebula.exe, and the x86-64-v2 modules have the names of the others. A -Beta- package is built with no
mod support, so it holds no game module with the mod rows: its cases play the plain module. `prepare` reads the package's own programs, writes the cases with their
hashes and freezes them (tools/fleet/verdict.py): FOLDER/frozen.json and FOLDER/seal.txt. Each case is then run by tools/fleet/attempt.py into
FOLDER/results/<a name>. `check` reads the package again and judges: green needs every case of the list, from the commit of the release, with
the very programs the package holds, and this checkout's own list of what is required. installer/sign-release.ps1 asks `check` of every
package and signs none that is red or has no evidence. A package signed with Authenticode or the app key after it was tested still has the
programs that were.

Exit codes: 0 green, 1 red, 2 nothing could be judged."""
import argparse
import hashlib
import io
import json
import pathlib
import re
import sys
import tarfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE / "fleet"))
import verdict  # noqa: E402

CASES = HERE / "release_cases.json"
WHOLE = "@package"      # a program's name that stands for the package file itself


def rules_for(package, path=CASES):
    """release_cases.json's entry for a package by the end of its name, a beta's without the module that carries the mod rows."""
    d = verdict.load(path)
    if d.get("schema") != "nebula-release-cases/1" or not d.get("packages"):
        raise verdict.Bad("%s is not the list of the release's cases" % path)
    name = pathlib.Path(package).name
    found = [v for k, v in d["packages"].items() if re.fullmatch(r"Nebula(-Beta)?-" + re.escape(k), name)]
    if len(found) != 1:
        raise verdict.Bad("%s: the release's cases know no package of this name" % name)
    return without_mod_rows(found[0]) if name.startswith("Nebula-Beta-") else found[0]


def without_mod_rows(rules):
    """A package with no mod support (a beta): smg_game and libsmg_game are not in it, the plain module stands for them, and the
    cases that play mods (mods/...) cannot run on it."""
    rows = {n for n in rules["programs"] if re.search(r"smg_game\.(dll|so)$", n)}
    plain = {n: n.replace("smg_game.", "smg_game_plain.") for n in rows}
    of_mods = {c["id"] for c in rules["cases"] if c.get("selector", "").startswith("mods/")}
    cases = [dict(c, plays=list(dict.fromkeys(plain.get(n, n) for n in c["plays"]))) if "plays" in c else c
             for c in rules["cases"] if c["id"] not in of_mods]
    require = {**rules["require"], "ids": [i for i in rules["require"]["ids"] if i not in of_mods]}
    return {**rules, "programs": {n: p for n, p in rules["programs"].items() if n not in rows}, "cases": cases, "require": require}


def setup_payload(path):
    """The zip Nebula Setup carries (its PAYLOAD resource)."""
    import ctypes
    from ctypes import wintypes
    k = ctypes.WinDLL("kernel32", use_last_error=True)
    for name, result, given in (("LoadLibraryExW", wintypes.HMODULE, (wintypes.LPCWSTR, wintypes.HANDLE, wintypes.DWORD)),
                                ("FindResourceW", wintypes.HANDLE, (wintypes.HMODULE, wintypes.LPCWSTR, ctypes.c_void_p)),
                                ("LoadResource", wintypes.HANDLE, (wintypes.HMODULE, wintypes.HANDLE)), ("LockResource", ctypes.c_void_p, (wintypes.HANDLE,)),
                                ("SizeofResource", wintypes.DWORD, (wintypes.HMODULE, wintypes.HANDLE)), ("FreeLibrary", wintypes.BOOL, (wintypes.HMODULE,))):
        getattr(k, name).restype, getattr(k, name).argtypes = result, given
    module = k.LoadLibraryExW(str(path), None, 0x22)        # as a data file and an image resource: nothing of it runs
    if not module:
        raise verdict.Bad("%s could not be read" % path)
    try:
        info = k.FindResourceW(module, "PAYLOAD", 10)
        if not info:
            raise verdict.Bad("%s carries no PAYLOAD" % pathlib.Path(path).name)
        return ctypes.string_at(k.LockResource(k.LoadResource(module, info)), k.SizeofResource(module, info))
    finally:
        k.FreeLibrary(module)


def members(package):
    """(place in the package with / , a call that opens it) of every file of a package. The Linux archive's places are below its
    one folder, which is named after the version."""
    name = pathlib.Path(package).name
    if name.endswith((".zip", ".apk", ".exe")):
        z = zipfile.ZipFile(io.BytesIO(setup_payload(package)) if name.endswith(".exe") else package)
        return [(i.filename.replace("\\", "/"), lambda i=i: z.open(i)) for i in z.infolist() if not i.is_dir()]
    if name.endswith(".tar.gz"):
        t = tarfile.open(package, "r:gz")
        return [(i.name.partition("/")[2], lambda i=i: t.extractfile(i)) for i in t.getmembers() if i.isfile()]
    return []


def programs_of(package, places):
    """{name: SHA-256} of the package's own programs, `places` being {name: its place in the package}."""
    out = {n: verdict.sha(package) for n, place in places.items() if place == WHOLE}
    wanted = {n: place for n, place in places.items() if place != WHOLE}
    files = members(package) if wanted else []
    for name, place in wanted.items():
        found = [f for f in files if f[0] == place]
        if len(found) != 1:
            raise verdict.Bad("%s holds %d files at %s" % (pathlib.Path(package).name, len(found), place))
        with found[0][1]() as f:
            out[name] = hashlib.file_digest(f, "sha256").hexdigest()
    return out


def manifest_of(package, commit, rules):
    """The cases of a package as verdict.py takes them, each with the hashes of the programs it plays."""
    programs = programs_of(package, rules["programs"])
    cases = []
    for case in rules["cases"]:
        c = {k: v for k, v in case.items() if k != "plays"}
        c["required"] = True
        if "plays" in case:
            c["builds"] = {n: programs[n] for n in case["plays"]}
        cases.append(c)
    return {"schema": verdict.MANIFEST, "candidate": {"commit": commit, "dirty": False}, "cases": cases}


def required(rules):
    return {"schema": verdict.REQUIRE, **rules["require"]}


def prepare(package, commit, out):
    out = pathlib.Path(out)
    if out.exists():
        raise verdict.Bad("%s is there already: a package's cases are frozen once" % out)
    rules = rules_for(package)
    manifest = manifest_of(package, commit, rules)
    (out / "results").mkdir(parents=True)
    verdict.write(out / "cases.json", manifest)
    verdict.write(out / "require.json", required(rules))
    said = io.StringIO()
    import contextlib
    with contextlib.redirect_stdout(said):
        code = verdict.main(["freeze", "--manifest", str(out / "cases.json"), "--require", str(out / "require.json"), "--out", str(out / "frozen.json")])
    if code != 0:
        return code
    (out / "seal.txt").write_text(said.getvalue(), encoding="ascii", newline="\n")
    print("release_verdict: %d cases of %s in %s; seal %s" % (len(manifest["cases"]), pathlib.Path(package).name, out, said.getvalue().strip()))
    return 0


def why_not(package, commit, evidence):
    """[] when the package is tested as it is, else why not."""
    rules, evidence = rules_for(package), pathlib.Path(evidence)
    if not (evidence / "frozen.json").is_file() or not (evidence / "seal.txt").is_file():
        return ["no test of it is in %s" % evidence]
    frozen = verdict.load(evidence / "frozen.json")
    # What the package must have shown, from the package in hand and this checkout, never from the evidence.
    asked = manifest_of(package, commit, rules)
    if frozen.get("candidate") != asked["candidate"]:
        return ["its tests are of %s, the release is %s" % ((frozen.get("candidate") or {}).get("commit"), commit)]
    given = {c.get("id"): c for c in frozen.get("cases") or []}
    out = []
    for case in asked["cases"]:
        if given.get(case["id"]) != case:
            builds = (given.get(case["id"]) or {}).get("builds") or {}
            other = sorted(n for n, h in case.get("builds", {}).items() if builds.get(n) not in (None, h))
            out.append("%s: %s" % (case["id"], "its %s is not the package's" % ", ".join(other) if other else "it is not among its tests as the release asks it"))
    if out:
        return out
    require = evidence / "require.now.json"
    verdict.write(require, required(rules))
    red, _ = verdict.judge(evidence / "frozen.json", (evidence / "seal.txt").read_text(encoding="ascii").strip(), require, evidence / "results")
    return ["%s: %s" % (r["id"], "; ".join(r["why"][:3])) for r in red]


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    for name, folder in (("prepare", "--out"), ("check", "--evidence")):
        s = sub.add_parser(name)
        s.add_argument("--package", required=True)
        s.add_argument("--commit", required=True)
        s.add_argument(folder, dest="folder", required=True)
    a = p.parse_args(argv)
    name = pathlib.Path(a.package).name
    try:
        if not verdict.HEX40.fullmatch(a.commit):
            raise verdict.Bad("%s is no whole commit" % a.commit)
        if a.what == "prepare":
            return prepare(a.package, a.commit, a.folder)
        reasons = why_not(a.package, a.commit, a.folder)
    except (verdict.Bad, OSError, KeyError, ValueError, tarfile.TarError, zipfile.BadZipFile) as e:
        print("release_verdict: %s: RED, nothing could be judged: %s" % (name, e), file=sys.stderr)
        return 2
    for reason in reasons[:20]:
        print("release_verdict: %s: %s" % (name, reason))
    print("release_verdict: %s: %s" % (name, "RED" if reasons else "GREEN"))
    return 1 if reasons else 0


if __name__ == "__main__":
    sys.exit(main())
