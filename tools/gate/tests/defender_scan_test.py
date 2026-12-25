"""defender_scan_test.py: tools/defender_scan.ps1 with a stand-in scanner made here. Windows only.

The stand-in answers as MpCmdRun does: clean, a path with forward slashes (hr = 0x80508023, nothing scanned), an
excluded path (exit 0, "was skipped"), an exit 0 that says nothing, a found threat. Only a clean answer passes. Defender
itself is not asked and no test virus is made. No network.

    python -X utf8 -I tools/gate/tests/defender_scan_test.py
"""
import os
import pathlib
import subprocess
import sys
import tempfile

TOOL = pathlib.Path(__file__).resolve().parents[2] / "defender_scan.ps1"

# The stand-in: the fifth argument is the path (-Scan -ScanType 3 -File <path> -DisableRemediation), and the file's name
# picks the answer. As MpCmdRun, it refuses forward slashes.
SCANNER = """$file = $args[4]
if ($file -match '/') { 'Scan starting...'; 'CmdTool: Failed with hr = 0x80508023. Check MpCmdRun.log'; exit 2 }
$name = [IO.Path]::GetFileName($file)
'Scan starting...'
if ($name -like 'clean*') { 'Scan finished.'; "Scanning $file found no threats."; exit 0 }
if ($name -like 'skipped*') { 'Scan finished.'; "Scanning $file was skipped."; exit 0 }
if ($name -like 'silent*') { exit 0 }
if ($name -like 'notrun*') { 'CmdTool: Failed with hr = 0x80508023. Check MpCmdRun.log'; exit 2 }
'Scan finished.'; "Scanning $file found 1 threats."; exit 2
"""

failures = []


def run(paths, scanner):
    command = "& '%s' -Path %s -Scanner '%s'; exit $LASTEXITCODE" % (TOOL, ",".join("'%s'" % p for p in paths), scanner)
    done = subprocess.run(["powershell.exe", "-NoProfile", "-ExecutionPolicy", "Bypass", "-Command", command],
                          capture_output=True, text=True)
    return done.returncode, done.stdout + done.stderr


def case(what, paths, scanner, expect, *words):
    code, out = run(paths, scanner)
    if code != expect or not all(word in out for word in words):
        failures.append("%s (exit %d): %s" % (what, code, " | ".join(out.strip().splitlines())[:600]))


if os.name != "nt":
    print("defender_scan_test.py: skipped (defender_scan.ps1 runs on Windows)")
    sys.exit(0)
with tempfile.TemporaryDirectory(prefix="defender-scan-") as folder:
    base = pathlib.Path(folder)
    scanner = base / "scanner.ps1"
    scanner.write_text(SCANNER, encoding="ascii")
    files = {}
    for name in ("clean.exe", "skipped.exe", "silent.exe", "notrun.exe", "threat.exe"):
        files[name] = base / name
        files[name].write_bytes(b"x")
    case("a clean file", [files["clean.exe"]], scanner, 0, "defender_scan: clean")
    case("a path given with forward slashes is still scanned", [files["clean.exe"].as_posix()], scanner, 0, "defender_scan: clean")
    case("a scan that did not run", [files["notrun.exe"]], scanner, 1, "FAIL", "did not scan", "0x80508023")
    case("a skipped path, which ends with 0", [files["skipped.exe"]], scanner, 1, "FAIL", "was skipped")
    case("an end of 0 with no verdict", [files["silent.exe"]], scanner, 1, "FAIL")
    case("a found threat", [files["threat.exe"]], scanner, 1, "FAIL", "found 1 threats")
    case("one bad path among clean ones", [files["clean.exe"], files["notrun.exe"]], scanner, 1, "clean", "FAIL")
    case("a file that is not there", [base / "gone.exe"], scanner, 1, "no such file")
    case("no scanner", [files["clean.exe"]], base / "no-scanner.exe", 1, "scanner is missing")
if failures:
    print("defender_scan_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("defender_scan_test.py: pass")
