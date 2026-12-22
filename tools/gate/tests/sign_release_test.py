"""sign_release_test.py: installer/sign-release.ps1's checks of what a draft holds already (D-09). Windows only.

A workflow run again on a draft after signing used to leave the old signatures, which the script took as done. Its
Test-Signature (taken from the script by PowerShell's parser and run alone, with a key made here) holds a .sig to be the
release key's signature over the file as it is now: the file's own passes; a file changed after signing, another key's
signature, an empty or unreadable .sig and a missing one fail. The script's text is checked to run that test on every
.sig the release has, to take an unsigned app beside a signed one, and to end with an error while a package is missing.
Its Test-Release (taken out the same way) runs tools/release_check.ps1 on the folder, told the packages are not signed
yet, and answers as the check ends; the script's text is checked to run it before anything is signed and to stop when it
fails. No GitHub, no release key.

    python -X utf8 -I tools/gate/tests/sign_release_test.py
"""
import os
import pathlib
import re
import subprocess
import sys
import tempfile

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

text = SCRIPT.read_text(encoding="utf-8")
check("'--json', 'body', '--jq', '.body'" in text, "the notes it checks are the draft release's own text")
refusal = re.search(r"^    if \(-not \(Test-Release \$folder \$notesFile\)\) \{ throw 'Nothing was signed", text, re.M)
check(refusal is not None and refusal.start() < text.find("# 1. The Android app") and
      refusal.start() < text.find("Sign-Apk (Join-Path") and refusal.start() < text.find("Write-Signature $local $rsa"),
      "the release check runs before anything is signed, and its refusal stops the script")
check(re.search(r'if \(\$assets -contains "\$name\.sig"\) \{\s*\n\s*Invoke-Checked gh @\(\'release\', \'download\'[^\n]*"\$name\.sig"[^\n]*\n\s*if \(Test-Signature \$local \$rsa\)',
                text) is not None, "every .sig there already is downloaded and tested before it is taken as done")
check("\"$name.sig is there already.\"; continue" not in text, "no .sig is taken as done untested")
check(re.search(r"# 1\. The Android app[^\n]*\n\s*if \(\$assets -contains \$unsignedApk\)", text) is not None,
      "an unsigned app is signed even when a signed one is there")
check(re.search(r"if \(\$missing\.Count\) \{ throw ", text) is not None, "a release missing a package ends with an error")

if failures:
    print("sign_release_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("sign_release_test.py: pass (5 planted signatures refused)")
