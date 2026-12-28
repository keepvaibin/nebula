"""release_check_source_test.py: tools/release_check.ps1 -SourceOnly, on this tree and on small ones made here.

python -X utf8 -I tools/gate/tests/release_check_source_test.py

- The tracked sources pass, and the scanner is one of the files it read: a comment in it that quotes what it looks for is refused here and
  in the first minute of a run on GitHub, not by four finished packages (v2.0.1's first run, 12-27).
- In a repository made here with the scanner in it: one with nothing wrong passes; a home folder's path, a network card's address, an
  e-mail address in a source file, and the same address in the scanner's own comment are each refused and named by file and line; a file that is
  not tracked is not read; a folder with no repository fails (nothing read is no pass).
- -SourceOnly goes with neither a package nor -SkipSource.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
SCANNER = TREE / "tools" / "release_check.ps1"
SHELL = shutil.which("pwsh") or shutil.which("powershell")
# In parts, so that this file holds nothing the scanner refuses.
HOME = "/ho" + "me/someone/build"
CARD = "3c:7c:" + "3f:12:9a:e4"
MAIL = "some.one" + "@" + "mail-of-someone.net"
# A self-test's own repository, never the one a hook or a landing points git at.
ENV = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}
failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def scan(script, *more):
    done = subprocess.run([SHELL, "-NoProfile", "-ExecutionPolicy", "Bypass", "-File", str(script), "-SourceOnly", "-NoPrivateTerms", *more],
                          env=ENV, capture_output=True, text=True, encoding="utf-8", errors="replace")
    return done.returncode, done.stdout + done.stderr


def git(folder, *args):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@example.com", "-c", "core.autocrlf=false", *args], cwd=folder, env=ENV,
                   check=True, capture_output=True)


def small(files, tracked=True, repository=True, scanner=lambda text: text):
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as folder:
        top = pathlib.Path(folder)
        for name in ("native", "runtime", "platform", "tools"):
            (top / name).mkdir()
        # What the scanner reads beside itself.
        for name in NEEDS:
            (top / name).parent.mkdir(parents=True, exist_ok=True)
            shutil.copy(TREE / name, top / name)
        text = SCANNER.read_bytes().decode("utf-8")
        (top / "tools" / "release_check.ps1").write_bytes(scanner(text).encode("utf-8"))
        (top / "runtime" / "fine.cpp").write_text("int fine() { return 1; }\n")
        if repository:
            git(top, "init", "-q")
            git(top, "add", "-A")
        for name, content in files.items():
            (top / name).write_text(content)
        if repository and tracked:
            git(top, "add", "-A")
        return scan(top / "tools" / "release_check.ps1")


NEEDS = [n for n in ("tools/release_check_allow.txt", "tools/release_scan.py", "CMakeLists.txt", "THIRD-PARTY-NOTICES.md") if (TREE / n).is_file()]

if not SHELL:
    check(False, "no PowerShell here")
else:
    code, said = scan(SCANNER)
    check(code == 0 and "the sources passed" in said, "the tracked sources pass, the scanner's own among them: exit %d\n%s" % (code, said[-2500:]))
    listed = subprocess.run(["git", "ls-files", "tools/release_check.ps1", "tools/gate/tests/release_check_source_test.py"], cwd=TREE, env=ENV,
                            capture_output=True, text=True).stdout.split()
    check("tools/release_check.ps1" in listed, "the scanner is a tracked file: it reads itself")
    code, said = small({})
    check(code == 0 and "the sources passed" in said, "a small tree with nothing wrong passes: exit %d %s" % (code, said[-800:]))
    for what, files in (("a home folder's path", {"runtime/a.cpp": "\nconst char* at = \"%s\";\n" % HOME}), ("a network card's address", {"tools/a.txt": "\n%s\n" % CARD}),
                        ("an e-mail address", {"runtime/a.cpp": "\n// %s\n" % MAIL})):
        name = next(iter(files))
        code, said = small(files)
        check(code == 1 and name in said.replace("\\", "/"), "planted: %s in a source file is refused and named: exit %d %s" % (what, code, said[-800:]))
    code, said = small({}, scanner=lambda text: text.replace("\n", "\n# reads as an address: %s\n" % MAIL, 1))
    check(code == 1 and "tools/release_check.ps1" in said.replace("\\", "/"), "planted: an address in the scanner's own comment is refused: exit %d %s" % (code, said[-800:]))
    code, said = small({"runtime/a.cpp": "// %s\n" % MAIL}, tracked=False)
    check(code == 0, "a file that is not tracked is not read: exit %d %s" % (code, said[-800:]))
    code, said = small({}, repository=False)
    check(code != 0, "a folder with no repository is no pass: exit %d %s" % (code, said[-800:]))
    for more in (("-SkipSource",), ("-Path", str(TREE / "docs"))):
        code, said = scan(SCANNER, *more)
        check(code == 1 and "checks the sources and nothing else" in said, "-SourceOnly with %s is refused: exit %d %s" % (more[0], code, said[-300:]))

if failures:
    print("release_check_source_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_check_source_test.py: pass")
