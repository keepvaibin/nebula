"""sign_release_test.py: installer/sign-release.ps1's checks of what a draft holds already (D-09). Windows only.

A workflow run again on a draft after signing used to leave the old signatures, which the script took as done. Its
Test-Signature (taken from the script by PowerShell's parser and run alone, with a key made here) holds a .sig to be the
release key's signature over the file as it is now: the file's own passes; a file changed after signing, another key's
signature, an empty or unreadable .sig and a missing one fail. The script's text is checked to run that test on every
.sig the release has, to take an unsigned app beside a signed one, and to end with an error while a package is missing.
Its Test-Release (taken out the same way) runs tools/release_check.ps1 on the folder, told the packages are not signed
yet, and answers as the check ends; the script's text is checked to run it before anything is signed and to stop when it
fails. No GitHub, no release key.

With an app: GitHub's join is started first, every other package's signature goes up while it runs, the app's signature and
SHA256SUMS only once the app is there; a join that fails, or an upload that does, ends the script with what the release has
(HALF SIGNED) and cancels a join still running. Its Repair-SetupManifest writes a manifest again for a Setup its certificate
signed. installer/build-native-setup.ps1's Assert-CleanTree refuses a changed tree when a clean one is required.

    python -X utf8 -I tools/gate/tests/sign_release_test.py
"""
import hashlib
import io
import json
import os
import pathlib
import re
import shutil
import tarfile
import subprocess
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
SCRIPT = HERE.parents[2] / "installer" / "sign-release.ps1"
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


PROBE = r"""
$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('@SCRIPT@', [ref]$tokens, [ref]$errors)
$function = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Test-Signature' }, $true)
if (-not $function) { 'no Test-Signature'; exit 2 }
. ([scriptblock]::Create($function.Extent.Text))
$folder = Join-Path ([IO.Path]::GetTempPath()) ('sign-release-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $folder | Out-Null
try {
    $key = New-Object Security.Cryptography.RSACryptoServiceProvider 2048
    $other = New-Object Security.Cryptography.RSACryptoServiceProvider 2048
    $sha = [Security.Cryptography.CryptoConfig]::MapNameToOID('SHA256')
    $file = Join-Path $folder 'Nebula-Linux-x64.tar.gz.manifest'
    [IO.File]::WriteAllText($file, "version=2.0.0`nasset=Nebula-Linux-x64.tar.gz`n")
    $sign = { param($rsa) [IO.File]::WriteAllText("$file.sig", [Convert]::ToBase64String($rsa.SignData([IO.File]::ReadAllBytes($file), $sha))) }
    & $sign $key; "own=$(Test-Signature $file $key)"
    [IO.File]::AppendAllText($file, "size=1`n"); "changed=$(Test-Signature $file $key)"
    & $sign $other; "other=$(Test-Signature $file $key)"
    [IO.File]::WriteAllText("$file.sig", ''); "empty=$(Test-Signature $file $key)"
    [IO.File]::WriteAllText("$file.sig", 'not base64 !'); "garbage=$(Test-Signature $file $key)"
    Remove-Item -LiteralPath "$file.sig"; "missing=$(Test-Signature $file $key)"
} finally {
    Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
}
"""

if os.name != "nt":
    print("sign_release_test.py: skipped (PowerShell 5.1 on Windows)")
    sys.exit(0)
done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                       PROBE.replace("@SCRIPT@", str(SCRIPT).replace("'", "''"))], capture_output=True, text=True)
seen = dict(line.strip().split("=", 1) for line in done.stdout.splitlines() if "=" in line)
check(done.returncode == 0, "the probe ran: %d %s" % (done.returncode, (done.stdout + done.stderr)[-400:]))
check(seen.get("own") == "True", "a file's own signature passes: %r" % seen)
for case, what in (("changed", "a file changed after signing"), ("other", "another key's signature"), ("empty", "an empty .sig"),
                   ("garbage", "a .sig that is not base64"), ("missing", "a missing .sig")):
    check(seen.get(case) == "False", "planted: %s fails: %r" % (what, seen))

SIGN_PROBE = r"""
$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('@SCRIPT@', [ref]$tokens, [ref]$errors)
$function = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Write-Signature' }, $true)
if (-not $function) { 'no Write-Signature'; exit 2 }
. ([scriptblock]::Create($function.Extent.Text))
$folder = Join-Path ([IO.Path]::GetTempPath()) ('sign-release-test-' + [Guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory $folder | Out-Null
try {
    $key = New-Object Security.Cryptography.RSACryptoServiceProvider 2048
    $file = Join-Path $folder 'Nebula-macOS.zip'
    [IO.File]::WriteAllText($file, 'the package as it was checked')
    $digest = (Get-FileHash -LiteralPath $file -Algorithm SHA256).Hash.ToLowerInvariant()
    Write-Signature $file $key $digest | Out-Null
    "signed=$($key.VerifyData([IO.File]::ReadAllBytes($file), [Security.Cryptography.CryptoConfig]::MapNameToOID('SHA256'), [Convert]::FromBase64String([IO.File]::ReadAllText("$file.sig"))))"
    Remove-Item -LiteralPath "$file.sig"
    [IO.File]::WriteAllText($file, 'another package')
    foreach ($given in $digest, '') {
        try { Write-Signature $file $key $given | Out-Null; "changed=signed" } catch { "changed=refused" }
        "left=$(Test-Path -LiteralPath "$file.sig")"
    }
} finally {
    Remove-Item -LiteralPath $folder -Recurse -Force -ErrorAction SilentlyContinue
}
"""
done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                       SIGN_PROBE.replace("@SCRIPT@", str(SCRIPT).replace("'", "''"))], capture_output=True, text=True)
said = [word for word in done.stdout.split() if "=" in word]
check(said == ["signed=True", "changed=refused", "left=False", "changed=refused", "left=False"],
      "a signature is made over the checked SHA-256, and none of a file that no longer has it (or has none): %r %s" % (said, done.stderr[-400:]))

RELEASE_PROBE = r"""
$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('@SCRIPT@', [ref]$tokens, [ref]$errors)
$function = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Test-Release' }, $true)
if (-not $function) { 'no Test-Release'; exit 2 }
. ([scriptblock]::Create($function.Extent.Text))
$installer = '@TREE@\installer'
"passes=$(Test-Release '@TREE@\clean' '@TREE@\done.md')"
"refused=$(Test-Release '@TREE@\dirty' '@TREE@\done.md')"
"unfinished=$(Test-Release '@TREE@\clean' '@TREE@\unfinished.md')"
"""
# A stand-in check beside a stand-in installer folder: it refuses a folder named "dirty" and says what it was asked.
STAND_IN = r"""param([string]$Path, [string[]]$ReleaseNotes, [switch]$NotSignedYet, [switch]$SkipDefender, [switch]$NoPrivateTerms)
Write-Output "asked $(Split-Path -Leaf $Path) notsigned=$NotSignedYet skipdefender=$SkipDefender noterms=$NoPrivateTerms"
if ((Split-Path -Leaf $Path) -eq 'dirty' -or (Split-Path -Leaf $ReleaseNotes[0]) -eq 'unfinished.md') { exit 1 }
exit 0
"""
with tempfile.TemporaryDirectory(prefix="sign-release-check-") as folder:
    tree = pathlib.Path(folder)
    for name in ("installer", "tools", "clean", "dirty"):
        (tree / name).mkdir()
    for name in ("done.md", "unfinished.md"):
        (tree / name).write_text("notes\n", encoding="utf-8")
    (tree / "tools" / "release_check.ps1").write_text(STAND_IN, encoding="utf-8")
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                           RELEASE_PROBE.replace("@SCRIPT@", str(SCRIPT).replace("'", "''")).replace("@TREE@", str(tree).replace("'", "''"))],
                          capture_output=True, text=True)
    said = done.stdout + done.stderr
    check("passes=True" in said, "a folder the release check passes is signed: %r" % said[-400:])
    check("refused=False" in said, "planted: a folder the release check refuses is not: %r" % said[-400:])
    check("unfinished=False" in said, "planted: notes the release check refuses stop the signing too: %r" % said[-400:])
    check(said.count("notsigned=True skipdefender=False noterms=False") == 3,
          "the whole check runs, with Defender and the private terms, told the packages are not signed yet: %r" % said[-400:])

# The whole script, run on a release of one package: a throwaway key pair, a stand-in gh, the real release_verdict.py.
# A package no test is of, or whose tests are of other programs, is signed by nothing; only a green verdict signs.
GH = r"""@echo off
python -X utf8 -I "%~dp0gh.py" %*
"""
GH_PY = r"""import json, pathlib, shutil, sys
here = pathlib.Path(__file__).parent
args = sys.argv[1:]
with open(here / "asked.txt", "a", encoding="utf-8") as f:
    f.write(" ".join(args) + "\n")
assets = sorted(p.name for p in (here / "assets").iterdir())
if args[0] == "api":
    print("a" * 40)
elif args[:2] == ["release", "view"]:
    print("\n".join(assets) if "assets" in args else "finished notes")
elif args[:2] == ["release", "download"]:
    shutil.copy(here / "assets" / args[args.index("--pattern") + 1], args[args.index("--dir") + 1])
elif args[:2] == ["release", "upload"]:
    shutil.copy(args[3], here / "assets" / pathlib.Path(args[3]).name)
"""


def whole_script(green, script_text, given=None, check_exit=0, manifest=None, checked=None, cache=None):
    with tempfile.TemporaryDirectory(prefix="sign-release-run-") as folder:
        root = pathlib.Path(folder)
        for name in ("installer", "tools/fleet", "bin/assets", "evidence", "temp"):
            (root / name).mkdir(parents=True)
        (root / "installer" / "sign-release.ps1").write_text(script_text, encoding="utf-8")
        shutil.copy(SCRIPT.parent / "authenticode.ps1", root / "installer")
        shutil.copy(SCRIPT.parent.parent / "tools" / "fleet" / "verdict.py", root / "tools" / "fleet")
        shutil.copy(SCRIPT.parent.parent / "tools" / "release_cases.json", root / "tools")
        shutil.copy(SCRIPT.parent.parent / "tools" / "release_finish.py", root / "tools")
        if green:
            (root / "tools" / "release_verdict.py").write_text("print('GREEN')\n", encoding="utf-8")
        else:
            shutil.copy(SCRIPT.parent.parent / "tools" / "release_verdict.py", root / "tools")
        (root / "tools" / "release_check.ps1").write_text("exit %d\n" % check_exit, encoding="utf-8")
        (root / "bin" / "gh.cmd").write_text(GH, encoding="ascii")
        (root / "bin" / "gh.py").write_text(GH_PY, encoding="utf-8")
        with tarfile.open(root / "bin" / "assets" / "Nebula-Linux-x64.tar.gz", "w:gz") as t:
            program = root / "temp" / "nebula"
            program.write_bytes(b"a program")
            t.add(program, "Nebula-2.0.0-linux-x64/files/nebula")
        if manifest:
            (root / "bin" / "assets" / "Nebula-Linux-x64.tar.gz.manifest").write_text(manifest, encoding="utf-8")
        key = root / "temp" / "key.xml"
        make = ("$r = New-Object Security.Cryptography.RSACryptoServiceProvider 2048; $r.PersistKeyInCsp = $false; "
                "Set-Content -LiteralPath '%s' $r.ToXmlString($true); Set-Content -LiteralPath '%s' $r.ToXmlString($false)"
                % (key, root / "installer" / "release-public-key.xml"))
        subprocess.run(["powershell.exe", "-NoProfile", "-Command", make], check=True, capture_output=True)
        env = dict(os.environ, PATH=str(root / "bin") + os.pathsep + os.environ.get("PATH", ""), TEMP=str(root / "temp"),
                   TMP=str(root / "temp"))
        more = []
        package = (root / "bin" / "assets" / "Nebula-Linux-x64.tar.gz").read_bytes()
        if checked is not None:  # what the run checked: {name: bytes, None for the package on the release}
            (root / "checked.txt").write_text("".join("%s *%s\n" % (hashlib.sha256(package if data is None else data).hexdigest(), name)
                                                      for name, data in checked.items()), encoding="ascii", newline="\n")
            more += ["-Checked", str(root / "checked.txt")]
        if cache is not None:  # a dry run's downloads, the same way
            (root / "cache").mkdir()
            for name, data in cache.items():
                (root / "cache" / name).write_bytes(package if data is None else data)
            more += ["-CachedDir", str(root / "cache")]
        done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(root / "installer" / "sign-release.ps1"),
                               "-Tag", "v2.0.0", *(["-Evidence", str(root / "evidence")] if given is None else given), "-SigningKey", str(key), *more],
                              capture_output=True, text=True, env=env, cwd=folder)
        asked = (root / "bin" / "asked.txt").read_text(encoding="utf-8") if (root / "bin" / "asked.txt").is_file() else ""
        return done.stdout + done.stderr, asked


source = SCRIPT.read_text(encoding="utf-8")
said, asked = whole_script(False, source)
check("Nothing was signed. Not tested as they are: Nebula-Linux-x64.tar.gz" in " ".join(said.split()) and "release upload" not in asked,
      "a package no test is of is not signed and nothing is uploaded: %r / %r" % (said[-500:], asked))
said, asked = whole_script(True, source)
check("release upload" in asked and "SHA256SUMS" in asked, "a package tested as it is goes on to be signed: %r / %r" % (said[-500:], asked))

# -SkipEvidence leaves out the evidence alone: the release check and the manifest still stop the signing. It is never the default.
said, asked = whole_script(False, source, ["-SkipEvidence"])
check("signed without the evidence of its tests" in " ".join(said.split()) and "release upload" in asked and "SHA256SUMS" in asked,
      "-SkipEvidence signs a package no test is of, and says so: %r / %r" % (said[-500:], asked))
said, asked = whole_script(False, source, ["-SkipEvidence"], check_exit=1)
check("the release check refused" in " ".join(said.split()) and "release upload" not in asked,
      "planted: -SkipEvidence signs nothing the release check refuses: %r / %r" % (said[-500:], asked))
said, asked = whole_script(False, source, ["-SkipEvidence"], manifest="version=2.0.0\nasset=Nebula-Linux-x64.tar.gz\nsize=1\nsha256=%s\n" % ("0" * 64))
check("names another file than" in " ".join(said.split()) and "release upload" not in asked,
      "planted: -SkipEvidence signs nothing beside a manifest of another file: %r / %r" % (said[-500:], asked))
for given in ([], ["-SkipEvidence", "-Evidence", "evidence"]):
    said, asked = whole_script(True, source, given)
    check("-SkipEvidence to sign without them" in " ".join(said.split()) and not asked,
          "one of -Evidence and -SkipEvidence, never neither or both (%s): %r / %r" % (given, said[-500:], asked))

PACKAGE = "Nebula-Linux-x64.tar.gz"
got = "release download v2.0.0 --repo keepvaibin/nebula --pattern " + PACKAGE
said, asked = whole_script(True, source, checked={PACKAGE: None})
check(got in asked and "release upload" in asked, "a download that is the run's file is signed: %r / %r" % (said[-500:], asked))
said, asked = whole_script(True, source, checked={PACKAGE: b"the run checked another file"})
check("is not the file the run checked" in " ".join(said.split()) and "release upload" not in asked,
      "planted: a download the run did not check is not signed: %r / %r" % (said[-500:], asked))
said, asked = whole_script(True, source, checked={PACKAGE: None}, cache={PACKAGE: None})
check(got not in asked and "release upload" in asked and "SHA256SUMS" in asked,
      "a dry run's file is signed without a second download: %r / %r" % (said[-500:], asked))
for what, cache in (("a changed file", {PACKAGE: b"changed since the dry run"}), ("an extra file", {PACKAGE: None, "Nebula-more.exe": b"?"}),
                    ("a missing file", {})):
    said, asked = whole_script(True, source, checked={PACKAGE: None}, cache=cache)
    check("Nothing was signed" in " ".join(said.split()) and "release upload" not in asked and got not in asked,
          "planted: %s in the dry run's folder ends the run: %r / %r" % (what, said[-500:], asked))
said, asked = whole_script(True, source, cache={PACKAGE: None})
check("-CachedDir needs -Checked" in " ".join(said.split()) and not asked, "no folder is taken without the run's SHA-256: %r" % said[-500:])

# ---- the whole script with an app: GitHub joins it while the other signatures go up. A stand-in gh keeps the release in a folder.
APK_GH_PY = r"""import hashlib, json, pathlib, shutil, sys
here = pathlib.Path(__file__).parent
assets = here / "assets"
args = sys.argv[1:]
with open(here / "asked.txt", "a", encoding="utf-8") as f:
    f.write(" ".join(pathlib.Path(a).name if ("\\" in a or "/" in a) and a.endswith((".sig", "SHA256SUMS", ".apk", ".signature")) else a for a in args) + "\n")
option = lambda name: args[args.index(name) + 1]
runs = json.loads((here / "runs.json").read_text()) if (here / "runs.json").is_file() else []
names = sorted(p.name for p in assets.iterdir())
if args[0] == "api":
    print("a" * 40)
elif args[:2] == ["release", "view"]:
    if "isDraft,assets" in args:
        print(json.dumps({"isDraft": True, "assets": [{"name": n, "digest": "sha256:" + hashlib.sha256((assets / n).read_bytes()).hexdigest()} for n in names]}))
    else:
        print("\n".join(names) if "assets" in args else "finished notes")
elif args[:2] == ["release", "download"]:
    shutil.copy(assets / option("--pattern"), option("--dir"))
elif args[:2] == ["release", "upload"]:
    name = pathlib.Path(args[3]).name
    if (here / "broken").is_file() and name == (here / "broken").read_text():
        sys.exit("upload broke off")
    if (here / "lost").is_file() and name == (here / "lost").read_text():
        sys.exit(0)  # an upload that says it went well and left nothing on the release
    shutil.copy(args[3], assets / name)
elif args[:2] == ["release", "delete-asset"]:
    (assets / args[3]).unlink()
elif args[:2] == ["run", "list"]:
    # A join left running ends some questions later, so that a script that waits for it where it may not does not hang the test.
    with open(here / "lists", "a") as f:
        f.write("x")
    if len((here / "lists").read_text()) > 6:
        for r in runs:
            r.update(status="completed", conclusion="failure")
    print(json.dumps(runs))
elif args[:2] in (["run", "cancel"], ["workflow", "run"]):
    if args[0] == "workflow":
        how = (here / "join").read_text()
        given = dict(a.split("=", 1) for a in args if "=" in a)
        if how == "ok":
            sys.path.insert(0, str(here.parent / "tools"))
            import release_apk
            name = given["name"]
            (assets / name).write_bytes(release_apk.join((assets / name.replace(".apk", "-unsigned.apk")).read_bytes(), (assets / (name + ".signature")).read_bytes()))
            (assets / (name + ".signature")).unlink()
        runs.append({"databaseId": 100, "headBranch": option("--ref"), "status": "in_progress" if how == "slow" else "completed",
                     "conclusion": {"ok": "success", "fails": "failure", "slow": ""}[how]})
        (here / "runs.json").write_text(json.dumps(runs))
"""
APKSIGNER_PY = r"""import io, sys, zipfile
args = sys.argv[1:]
if args[0] == "sign":
    out, source = args[args.index("--out") + 1], args[-1]
    with zipfile.ZipFile(source) as old, zipfile.ZipFile(out, "w") as new:
        for entry in old.infolist():
            new.writestr(entry, old.read(entry))
        new.writestr(zipfile.ZipInfo("META-INF/NEBULA.SF"), b"certificate" * 30)
"""


OTHERS = ("Nebula-Setup.exe", "Nebula-Linux-x64.tar.gz", "Nebula-Linux-x86_64.AppImage", "Nebula-macOS.zip")
SIGNATURES = sorted([n + ".manifest.sig" for n in OTHERS] + ["Nebula-Setup.exe.sig", "Nebula-Android.apk.sig"])


def with_app(join, broken="", lost="", script=None):
    """(what it said, what gh was asked, the release's files, the exit code) on a release of all five packages."""
    with tempfile.TemporaryDirectory(prefix="sign-release-app-") as folder:
        root = pathlib.Path(folder)
        for name in ("installer", "tools", "bin/assets", "temp", "sdk/build-tools/35.0.0"):
            (root / name).mkdir(parents=True)
        (root / "installer" / "sign-release.ps1").write_text(script or SCRIPT.read_text(encoding="utf-8"), encoding="utf-8")
        shutil.copy(SCRIPT.parent / "authenticode.ps1", root / "installer")
        for name in ("release_finish.py", "release_apk.py"):
            shutil.copy(SCRIPT.parent.parent / "tools" / name, root / "tools")
        (root / "tools" / "release_check.ps1").write_text("exit 0\n", encoding="utf-8")
        (root / "bin" / "gh.cmd").write_text(GH, encoding="ascii")
        (root / "bin" / "gh.py").write_text(APK_GH_PY, encoding="utf-8")
        (root / "bin" / "join").write_text(join)
        if broken:
            (root / "bin" / "broken").write_text(broken)
        if lost:
            (root / "bin" / "lost").write_text(lost)
        (root / "sdk/build-tools/35.0.0/apksigner.bat").write_text('@echo off\npython -X utf8 -I "%~dp0apksigner.py" %*\n', encoding="ascii")
        (root / "sdk/build-tools/35.0.0/apksigner.py").write_text(APKSIGNER_PY, encoding="utf-8")
        with zipfile.ZipFile(root / "bin/assets/Nebula-Android-unsigned.apk", "w") as packed:
            packed.writestr(zipfile.ZipInfo("classes.dex"), bytes(range(256)) * 40)
        for name in OTHERS:
            package = root / "bin/assets" / name
            package.write_bytes(b"the package " + name.encode())
            (root / "bin/assets" / (name + ".manifest")).write_text(
                "version=2.0.0\nasset=%s\nsize=%d\nsha256=%s\n" % (name, package.stat().st_size, hashlib.sha256(package.read_bytes()).hexdigest()), encoding="ascii", newline="\n")
        (root / "temp" / "signing.properties").write_text("storeFile=none\nstorePassword=none\nkeyAlias=none\nkeyPassword=none\n", encoding="ascii")
        key = root / "temp" / "key.xml"
        make = ("$r = New-Object Security.Cryptography.RSACryptoServiceProvider 2048; $r.PersistKeyInCsp = $false; "
                "Set-Content -LiteralPath '%s' $r.ToXmlString($true); Set-Content -LiteralPath '%s' $r.ToXmlString($false)"
                % (key, root / "installer" / "release-public-key.xml"))
        subprocess.run(["powershell.exe", "-NoProfile", "-Command", make], check=True, capture_output=True)
        # No real GitHub even if the stand-in were not found: no token, and a settings folder with no login.
        env = dict(os.environ, PATH=str(root / "bin") + os.pathsep + os.environ.get("PATH", ""), TEMP=str(root / "temp"), TMP=str(root / "temp"),
                   ANDROID_HOME=str(root / "sdk"), GH_CONFIG_DIR=str(root / "temp" / "no-gh"), GH_TOKEN="none")
        done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(root / "installer" / "sign-release.ps1"),
                               "-Tag", "v2.0.0", "-SkipEvidence", "-SigningKey", str(key), "-AndroidSigning", str(root / "temp" / "signing.properties")],
                              capture_output=True, text=True, env=env, cwd=folder, timeout=600)
        asked = (root / "bin" / "asked.txt").read_text(encoding="utf-8").splitlines()
        return " ".join((done.stdout + done.stderr).split()), asked, sorted(p.name for p in (root / "bin" / "assets").iterdir()), done.returncode


def at(asked, start, name=""):
    return next((i for i, a in enumerate(asked) if a.startswith(start) and (not name or name in a.split())), -1)


said, asked, files, code = with_app("ok")
check(code == 0 and sorted(n for n in files if n.endswith(".sig")) == SIGNATURES,
      "Setup, the app and every manifest have their signature, and the script ends well: %d %r %s" % (code, files, said[-600:]))
# Any one of them missing at the end is refused by name, however it came to be.
source = SCRIPT.read_text(encoding="utf-8")
call = "    . $addSignatures (@($setup) + $manifests)\n"
check(source.count(call) == 1, "the script signs Setup and the manifests")
said_planted, _, files_planted, code = with_app("ok", script=source.replace(call, ""))
refusal = said_planted.partition("no verifying signature on the release of")[2]
check(code != 0 and all(n[:-4] in refusal for n in SIGNATURES if n != "Nebula-Android.apk.sig") and "SHA256SUMS" in files_planted,
      "planted: the call that signs Setup and the manifests taken out: refused: %d %s" % (code, said_planted[-700:]))
said_lost, _, _, code = with_app("ok", lost="Nebula-macOS.zip.manifest.sig")
check(code != 0 and "Nebula-macOS.zip.manifest" in said_lost.partition("no verifying signature on the release of")[2] and "HALF SIGNED" in said_lost,
      "planted: an upload that left nothing is refused: %d %s" % (code, said_lost[-700:]))
join_at = at(asked, "workflow run")
manifest_sig = at(asked, "release upload", "Nebula-Linux-x64.tar.gz.manifest.sig")
apk_gone = at(asked, "release delete-asset", "Nebula-Android-unsigned.apk")
apk_sig = at(asked, "release upload", "Nebula-Android.apk.sig")
sums = at(asked, "release upload", "SHA256SUMS")
check(0 <= join_at < manifest_sig < apk_gone < apk_sig < sums, "the join is started, the other signatures go up while it runs, the app's after it: %r %s" % (
    (join_at, manifest_sig, apk_gone, apk_sig, sums), said[-600:]))
check("--ref v2.0.0" in asked[join_at] and {"Nebula-Android.apk", "Nebula-Android.apk.sig", "SHA256SUMS"} <= set(files) and "HALF SIGNED" not in said,
      "the app is on the release with its signature: %r %s" % (files, said[-600:]))
said, asked, files, code = with_app("fails")
check("HALF SIGNED" in said and "Nebula-Linux-x64.tar.gz.manifest.sig" in said.partition("HALF SIGNED")[2] and "SHA256SUMS" not in files
      and "Nebula-Android.apk.sig" not in files and "Nebula-Android-unsigned.apk" in files,
      "planted: a join that fails leaves no app's signature and no sums, keeps the unsigned app and says what is up: %r %s" % (files, said[-700:]))
said, asked, files, code = with_app("slow", broken="Nebula-Linux-x64.tar.gz.manifest.sig")
check("HALF SIGNED" in said and at(asked, "run cancel") > at(asked, "release upload", "Nebula-Linux-x64.tar.gz.manifest.sig") >= 0 and "SHA256SUMS" not in files,
      "planted: an upload that keeps failing cancels the join and says the release is half signed: %r %s" % (asked[-6:], said[-700:]))

ASSERT_PROBE = r"""
$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('@SCRIPT@', [ref]$tokens, [ref]$errors)
foreach ($name in 'Test-Signature', 'Assert-Signatures') {
    $function = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name }, $true)
    if (-not $function) { "no $name"; exit 2 }
    . ([scriptblock]::Create($function.Extent.Text))
}
$key = New-Object Security.Cryptography.RSACryptoServiceProvider 2048
$names = @('Nebula-Setup.exe', 'Nebula-Android.apk', 'Nebula-Setup.exe.manifest', 'Nebula-macOS.zip.manifest')
foreach ($name in $names) {
    $file = Join-Path '@FOLDER@' $name
    [IO.File]::WriteAllText($file, $name)
    [IO.File]::WriteAllText("$file.sig", [Convert]::ToBase64String($key.SignData([IO.File]::ReadAllBytes($file), [Security.Cryptography.CryptoConfig]::MapNameToOID('SHA256'))))
}
$there = @($names | ForEach-Object { "$_.sig" })
function Probe($case, $listed) {
    try { Assert-Signatures $names $listed '@FOLDER@' $key; "$case=passes" } catch { "$case=$(($_.Exception.Message -split ' of ')[-1] -replace ' ', '')" }
}
Probe 'all' $there
foreach ($name in $names) {
    Probe "release:$name" @($there | Where-Object { $_ -ne "$name.sig" })
    $file = Join-Path '@FOLDER@' "$name.sig"
    Move-Item -LiteralPath $file "$file.away"
    Probe "here:$name" $there
    Move-Item -LiteralPath "$file.away" $file
}
"""
with tempfile.TemporaryDirectory(prefix="sign-release-assert-") as folder:
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                           ASSERT_PROBE.replace("@SCRIPT@", str(SCRIPT)).replace("@FOLDER@", folder)], capture_output=True, text=True)
    seen = dict(line.strip().split("=", 1) for line in done.stdout.splitlines() if "=" in line)
    wanted = {"all": "passes"}
    for name in ("Nebula-Setup.exe", "Nebula-Android.apk", "Nebula-Setup.exe.manifest", "Nebula-macOS.zip.manifest"):
        wanted["release:" + name] = wanted["here:" + name] = name
    check(seen == wanted, "each signature missing alone, on the release or here, is named: %r %s" % (seen, done.stderr[-400:]))

# ---- a signed Setup beside the unsigned one's manifest: written again, for this certificate alone
REPAIR_PROBE = r"""
$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('@SCRIPT@', [ref]$tokens, [ref]$errors)
foreach ($name in 'Invoke-Checked', 'Repair-SetupManifest') {
    $function = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq $name }, $true)
    if (-not $function) { "no $name"; exit 2 }
    . ([scriptblock]::Create($function.Extent.Text))
}
function Get-AuthenticodeSignature([string]$LiteralPath) {
    [pscustomobject]@{ Status = $env:PROBE_STATUS; SignerCertificate = [pscustomobject]@{ Thumbprint = 'AA' } }
}
$installer = '@INSTALLER@'
[IO.File]::WriteAllText('@SETUP@', 'a signed setup')
foreach ($case in @('Valid AA', 'Valid BB', 'NotSigned AA')) {
    $status, $print = $case -split ' '
    $env:PROBE_STATUS = $status
    Remove-Item -LiteralPath '@SETUP@.manifest' -ErrorAction SilentlyContinue
    $said = Repair-SetupManifest '@SETUP@' $print '2.0.0'
    "$status-$print=$said,$(Test-Path -LiteralPath '@SETUP@.manifest')"
}
"""
with tempfile.TemporaryDirectory(prefix="sign-release-repair-") as folder:
    setup = pathlib.Path(folder) / "Nebula-Setup.exe"
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                           REPAIR_PROBE.replace("@SCRIPT@", str(SCRIPT)).replace("@INSTALLER@", str(SCRIPT.parent)).replace("@SETUP@", str(setup))], capture_output=True, text=True)
    said = [w for w in done.stdout.split() if re.fullmatch(r"\w+-\w+=\w+,\w+", w)]
    check(said == ["Valid-AA=True,True", "Valid-BB=False,False", "NotSigned-AA=False,False"], "a manifest is written again for this certificate's signature alone: %r %s" % (
        said, (done.stdout + done.stderr)[-400:]))

# ---- installer/build-native-setup.ps1: a tree with changes is refused when a clean one is required
BUILD = SCRIPT.parent / "build-native-setup.ps1"
CLEAN_PROBE = r"""
$ErrorActionPreference = 'Stop'
$tokens = $null; $errors = $null
$ast = [System.Management.Automation.Language.Parser]::ParseFile('@SCRIPT@', [ref]$tokens, [ref]$errors)
$function = $ast.Find({ param($n) $n -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $n.Name -eq 'Assert-CleanTree' }, $true)
if (-not $function) { 'no Assert-CleanTree'; exit 2 }
. ([scriptblock]::Create($function.Extent.Text))
function Probe($case, $require) { try { Assert-CleanTree '@TREE@' $require 3>$null; "$case=passes" } catch { "$case=refused" } }
Probe 'clean' $true
[IO.File]::WriteAllText('@TREE@\new.txt', 'x')
Probe 'changed' $true
Probe 'warned' $false
"""
with tempfile.TemporaryDirectory(prefix="setup-clean-") as folder:
    clean = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
    subprocess.run(["git", "init", "-q", folder], check=True, env=clean)
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command",
                           CLEAN_PROBE.replace("@SCRIPT@", str(BUILD)).replace("@TREE@", folder)], capture_output=True, text=True, env=clean)
    said = [w for w in done.stdout.split() if "=" in w]
    check(said == ["clean=passes", "changed=refused", "warned=passes"], "Assert-CleanTree: %r %s" % (said, done.stderr[-400:]))
build = BUILD.read_text(encoding="utf-8")
check("$RequireClean = $env:GITHUB_ACTIONS -eq 'true'" in build and re.search(r"(?m)^    Assert-CleanTree \$repo \$RequireClean$", build) is not None,
      "the build asks for a clean tree on GitHub, and checks before it packs")

text = SCRIPT.read_text(encoding="utf-8")
check("'--json', 'body', '--jq', '.body'" in text, "the notes it checks are the draft release's own text")
refusal = re.search(r"^    if \(-not \(Test-Release \$folder \$notesFile \$DefenderRecord\)\) \{ throw 'Nothing was signed", text, re.M)
check(refusal is not None and refusal.start() < text.find("# 1. The Android app") and
      refusal.start() < text.find("Sign-Apk (Join-Path") and refusal.start() < text.find("Write-Signature $local $rsa"),
      "the release check runs before anything is signed, and its refusal stops the script")
check(re.search(r'\$sigs = [^\n]*"\$_\.sig"[^\n]*\n\s*if \(\$sigs\.Count\) \{ Invoke-Tool \(@\(\'fetch\'', text) is not None and
      re.search(r'if \(\$assets -contains "\$name\.sig"\) \{\s*\n\s*if \(Test-Signature \$local \$rsa\)', text) is not None,
      "every .sig there already is downloaded and tested before it is taken as done")
check("\"$name.sig is there already.\"; continue" not in text, "no .sig is taken as done untested")
check(re.search(r"# 1\. The Android app[^\n]*\n\s*if \(\$assets -contains \$unsignedApk\)", text) is not None,
      "an unsigned app is signed even when a signed one is there")
check(re.search(r"if \(\$missing\.Count\) \{ throw ", text) is not None, "a release missing a package ends with an error")

if failures:
    print("sign_release_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("sign_release_test.py: pass (5 planted signatures refused)")
