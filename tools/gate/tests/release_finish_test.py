"""release_finish_test.py: what the release PC does after the release workflow: tools/release_finish.py and tools/release_apk.py.

python -X utf8 -I tools/gate/tests/release_finish_test.py

On a stand-in GitHub (a draft's files, a run and what it checked), with stand-ins for the release check and the signing script:
- nothing is downloaded, checked or signed when the run is not a success as a whole, built another commit, or is not there; when
  the release is published; when a package on it is not, by SHA-256, the one the run checked; when a file is there nobody made;
- a dry run sends nothing and signs nothing, and runs the release check with Defender and the private terms;
- after the signing the draft is held against what was signed: a missing signature, a package changed since, sums of other files;
- release_apk.py's small file gives the signed app back byte for byte, and only from the unsigned app it was made for;
- release-join.yml puts an app on the draft only when it has the SHA-256 the release PC gave and apksigner takes it, and has no
  key and no more rights than the release's own workflow.
No network, no key.
"""
import contextlib
import hashlib
import io
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile
import threading
import time
import types
import zipfile

TREE = pathlib.Path(__file__).resolve().parents[3]
sys.path.insert(0, str(TREE / "tools"))
import release_apk  # noqa: E402
import release_finish  # noqa: E402

REAL_GH, REAL_SHUTIL = release_finish.gh, release_finish.shutil

failures = []


def check(ok, what):
    if not ok:
        failures.append(what)


def sha(data):
    return hashlib.sha256(data).hexdigest()


def app(files, comment=b""):
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as packed:
        for name, body in files.items():
            packed.writestr(zipfile.ZipInfo(name), body)
        packed.comment = comment
    return data.getvalue()


ENTRIES = {"classes.dex": bytes(range(256)) * 40, "lib/arm64-v8a/libmain.so": b"\x7fELF" + b"program" * 900, "res/a.png": b"tiny"}
UNSIGNED = app(ENTRIES)
SIGNED = app({**ENTRIES, "META-INF/NEBULA.SF": b"certificate" * 30}, b"signing block")
TAG, COMMIT = "v2.1.0", "c" * 40


class GitHub:
    def __init__(self):
        self.draft = True
        self.files = {"Nebula-Setup.exe": b"setup", "Nebula-Linux-x64.tar.gz": b"linux", "Nebula-Linux-x86_64.AppImage": b"appimage",
                      "Nebula-macOS.zip": b"mac", "Nebula-Android-unsigned.apk": UNSIGNED}
        for name in ("Nebula-Setup.exe", "Nebula-Linux-x64.tar.gz", "Nebula-Linux-x86_64.AppImage", "Nebula-macOS.zip"):
            self.files[name + ".manifest"] = b"manifest of " + name.encode()
        self.checked = {"windows-setup": ["Nebula-Setup.exe", "Nebula-Setup.exe.manifest"],
                        "linux-x64": [n for n in self.files if "Linux" in n], "macos-universal": ["Nebula-macOS.zip", "Nebula-macOS.zip.manifest"],
                        "android": ["Nebula-Android-unsigned.apk"]}
        self.checked = {k: "".join("%s *%s\n" % (sha(self.files[n]), n) for n in v) for k, v in self.checked.items()}
        self.files["Nebula-2.1.0-ModSDK.zip"] = b"sdk"
        self.run = dict(databaseId=7, headSha=COMMIT, headBranch=TAG, event="push", status="completed", conclusion="success", workflowName="Release")
        self.asked, self.joins = [], True

    def __call__(self, *args, limit=None):
        self.asked.append(" ".join(args))
        option = lambda name: args[args.index(name) + 1]  # noqa: E731
        if args[0] == "api":
            return COMMIT + "\n"
        if args[:2] == ("run", "list"):
            return json.dumps([self.run] if self.run else [])
        if args[:2] == ("run", "view"):
            return json.dumps(self.run)
        if args[:2] == ("run", "download"):
            for package, text in self.checked.items():
                at = pathlib.Path(option("--dir"), "checked-" + package)
                at.mkdir()
                (at / (package + ".sha256")).write_text(text, encoding="utf-8")
            return ""
        if args[:2] == ("release", "view"):
            return json.dumps(dict(isDraft=self.draft, body="notes", assets=[dict(name=n, digest="sha256:" + sha(d)) for n, d in self.files.items()]))
        if args[:2] == ("release", "download"):
            pathlib.Path(option("--dir"), option("--pattern")).write_bytes(self.files[option("--pattern")])
            return ""
        if args[:2] == ("release", "upload"):
            self.files[pathlib.Path(args[3]).name] = pathlib.Path(args[3]).read_bytes()
            return ""
        if args[:2] == ("workflow", "run"):
            given = dict(a.split("=", 1) for a in args if re.match(r"(?:tag|name|sha256)=", a))
            if self.joins:
                self.files[given["name"]] = release_apk.join(self.files[given["name"].replace(".apk", "-unsigned.apk")], self.files.pop(given["name"] + ".signature"))
            return ""
        raise AssertionError(args)

    def signed(self):
        """What installer/sign-release.ps1 leaves."""
        self.files["Nebula-Android.apk"] = SIGNED
        self.files.pop("Nebula-Android-unsigned.apk", None)
        for name in [n for n in self.files if n.endswith((".manifest", "Setup.exe", "Android.apk"))]:
            self.files[name + ".sig"] = b"signature"
        self.files["SHA256SUMS"] = "".join("%s *%s\n" % (sha(self.files[n]), n) for n in sorted(self.files) if re.search(r"(?:Setup\.exe|\.tar\.gz|\.AppImage|macOS\.zip|Android\.apk)$", n)).encode()


def finish(github, *args, check_exit=0, sign=None):
    """(the message it stopped with or None, what it started)."""
    started = []

    def run(command, **_):
        started.append(command)
        if "release_check.ps1" in " ".join(command):
            return types.SimpleNamespace(returncode=check_exit)
        code = sign(github) if sign else 1
        return types.SimpleNamespace(returncode=code or 0)

    release_finish.gh, release_finish.subprocess = github, types.SimpleNamespace(run=run)
    sys.argv = ["release_finish.py", TAG, *args]
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        try:
            release_finish.main()
            return None, started
        except SystemExit as stopped:
            return str(stopped.code), started


SIGN = ("--", "-SkipEvidence")
wrote = re.compile(r"release (?:upload|edit|delete)|workflow run")
github = GitHub()
said, started = finish(github, "--dry-run")
check(said is None and len(started) == 1 and "release_check.ps1" in " ".join(started[0]), "a dry run checks and ends well: %r %r" % (said, started))
check(not any("SkipDefender" in w or "NoPrivateTerms" in w for w in started[0]) and "-NotSignedYet" in started[0], "with Defender and the private terms: %r" % started[0])
check(not any(wrote.search(a) for a in github.asked), "and sends nothing: %r" % github.asked)
said, _ = finish(GitHub(), "--dry-run", check_exit=1)
check(said and "refused" in said, "planted: packages the release check refuses end the dry run: %r" % said)
said, started = finish(GitHub(), *SIGN, sign=GitHub.signed)
check(said is None and len(started) == 1 and "sign-release.ps1" in " ".join(started[0]) and started[0][-1] == "-SkipEvidence", "signing: %r %r" % (said, started))


def failed_run(github):
    github.run["conclusion"] = "failure"


def going_on(github):
    github.run.update(status="in_progress", conclusion="")


def another_commit(github):
    github.run["headSha"] = "d" * 40


def no_run(github):
    github.run = None


def published(github):
    github.draft = False


def another_package(github):
    github.files["Nebula-macOS.zip"] = b"a package built elsewhere"


def missing_package(github):
    del github.files["Nebula-Setup.exe"]


def unknown_file(github):
    github.files["Nebula-Setup-new.exe"] = b"?"


def unchecked_package(github):
    del github.checked["android"]


def unread_line(github):
    github.checked["android"] = "all well\n"


for fault in (failed_run, going_on, another_commit, no_run, published, another_package, missing_package, unknown_file, unchecked_package, unread_line):
    for args in (("--dry-run",), SIGN):
        github = GitHub()
        fault(github)
        said, started = finish(github, *args, sign=GitHub.signed)
        check(said and not started and not any(wrote.search(a) for a in github.asked), "planted: %s stops %s before anything starts: %r %r" % (fault.__name__, args[0], said, started))


def after(change):
    def sign(github):
        github.signed()
        change(github)
    return sign


for what, sign in (("the signing script stops", lambda github: 1), ("a signature is missing", after(lambda g: g.files.pop("Nebula-Setup.exe.sig"))),
                   ("a package changed since the check", after(lambda g: g.files.update({"Nebula-Setup.exe": b"other"}))),
                   ("the sums name other content", after(lambda g: g.files.update({"Nebula-Android.apk": b"other"}))),
                   ("the unsigned app stays", after(lambda g: g.files.update({"Nebula-Android-unsigned.apk": UNSIGNED})))):
    said, _ = finish(GitHub(), *SIGN, sign=sign)
    check(said, "planted: %s, and it says so" % what)
again = GitHub()
again.signed()
said, _ = finish(again, *SIGN, sign=GitHub.signed)
check(said is None, "a signed draft run again ends well: %r" % said)
check(finish(GitHub())[0] == "2" and finish(GitHub(), "--dry-run", *SIGN)[0] == "2", "a dry run or a signing, never neither or both")

# ---- a dry run keeps its downloads for the signing: --reuse
said, started = finish(GitHub(), "--dry-run")
check("-DefenderRecord" in started[0], "a dry run records its clean Defender scan: %r" % started[0])
with tempfile.TemporaryDirectory(prefix="release-reuse-test-") as folder:
    github = GitHub()
    said, started = finish(github, "--dry-run", "--work", folder + "/dry")
    check(said is None and (pathlib.Path(folder) / "dry" / "packages" / "Nebula-Setup.exe").is_file(), "a dry run's --work keeps the packages: %r" % said)
    said, started = finish(github, "--reuse", folder + "/dry", *SIGN, sign=GitHub.signed)
    command = started[0] if started else []
    check(said is None and command[command.index("-CachedDir") + 1].endswith("packages") and "-Checked" in command and "-DefenderRecord" in command,
          "--reuse gives the signing the folder, the run's SHA-256 and the record: %r %r" % (said, command))
    said, started = finish(GitHub(), "--reuse", folder + "/nothing", *SIGN, sign=GitHub.signed)
    check(said and not started, "planted: --reuse of a folder that is none stops: %r" % said)
said, started = finish(GitHub(), *SIGN, sign=GitHub.signed)
check("-Checked" in started[0] and "-CachedDir" not in started[0], "the signing is always given the run's SHA-256: %r" % started[0])


# ---- downloads and uploads beside each other: tried again, ended when they keep failing, and never left hanging
class Flaky:
    def __init__(self, fail):
        self.fail, self.calls = fail, {}

    def __call__(self, *args, limit=None):
        name = args[args.index("--pattern") + 1] if "--pattern" in args else pathlib.Path(args[3]).name
        self.calls[name] = self.calls.get(name, 0) + 1
        if self.calls[name] <= self.fail.get(name, 0):
            raise release_finish.Wrong("broke off")
        if "--pattern" in args:
            pathlib.Path(args[args.index("--dir") + 1], name).write_bytes(name.encode())
        return ""


def stops(call):
    with contextlib.redirect_stderr(io.StringIO()):
        try:
            call()
            return False
        except release_finish.Wrong:
            return True


release_finish.time = types.SimpleNamespace(sleep=lambda seconds: None)
with tempfile.TemporaryDirectory(prefix="release-fetch-test-") as folder:
    release_finish.gh = flaky = Flaky({"b": 2})
    check(not stops(lambda: release_finish.fetch("o/r", TAG, ["a", "b", "c"], folder)) and flaky.calls == {"a": 1, "b": 3, "c": 1},
          "a download that broke off is tried again: %r" % flaky.calls)
    release_finish.gh = flaky = Flaky({"b": 9})
    check(stops(lambda: release_finish.fetch("o/r", TAG, ["a", "b"], folder)) and flaky.calls["b"] == release_finish.TRIES,
          "planted: a download that keeps failing ends the run: %r" % flaky.calls)
    release_finish.gh = flaky = Flaky({})
    check(not stops(lambda: release_finish.send("o/r", TAG, ["x/a.sig", "x/b.sig"])) and flaky.calls == {"a.sig": 1, "b.sig": 1},
          "uploads go beside each other: %r" % flaky.calls)
    release_finish.gh = Flaky({"b.sig": 9})
    check(stops(lambda: release_finish.send("o/r", TAG, ["x/a.sig", "x/b.sig"])), "planted: an upload that keeps failing ends the run")

together = threading.Barrier(3, timeout=10)


def meet(*args, limit=None):
    try:
        together.wait()
    except threading.BrokenBarrierError:
        raise release_finish.Wrong("one after the other")
    return ""


release_finish.gh = meet
check(not stops(lambda: release_finish.transfer([("a",), ("b",), ("c",)])), "the transfers run beside each other")

# The real gh(), with this Python in gh's place: a transfer that hangs is ended at its limit and tried again.
release_finish.gh, release_finish.subprocess, release_finish.shutil = REAL_GH, subprocess, types.SimpleNamespace(which=lambda name: sys.executable)
began = time.monotonic()
check(stops(lambda: release_finish.transfer([("-c", "import time; time.sleep(60)", "x")], limit=1)) and time.monotonic() - began < 30,
      "planted: a stuck transfer ends at its time limit")
release_finish.shutil, release_finish.time = REAL_SHUTIL, time

# ---- release_apk.py
with tempfile.TemporaryDirectory(prefix="release-apk-test-") as folder:
    folder = pathlib.Path(folder)
    unsigned, signed, other = folder / "Nebula-Android-unsigned.apk", folder / "Nebula-Android.apk", folder / "other.apk"
    unsigned.write_bytes(UNSIGNED)
    signed.write_bytes(SIGNED)
    other.write_bytes(app({**ENTRIES, "classes.dex": b"other" * 2048}))
    small = release_apk.signature(unsigned, signed)
    check(release_apk.join(UNSIGNED, small) == SIGNED and len(small) < 3000, "the small file (%d bytes) gives the signed app back" % len(small))

    def refused(call, *args):
        try:
            call(*args)
            return False
        except release_apk.Wrong:
            return True

    check(refused(release_apk.join, other.read_bytes(), small), "planted: another unsigned app is refused")
    check(refused(release_apk.join, UNSIGNED, small[:-1] + bytes([small[-1] ^ 1])), "planted: a damaged small file is refused")
    check(refused(release_apk.join, UNSIGNED, small[:-5]) and refused(release_apk.join, UNSIGNED, b"x" + small), "planted: a cut or a strange one too")
    line = small.split(b"\n")[1]
    check(refused(release_apk.join, UNSIGNED, small.replace(line, line.replace(b'["copy",', b'["copy",9'))), "planted: a step out of the file is refused")
    release_apk.MOST, most = 2000, release_apk.MOST
    check(refused(release_apk.signature, other, signed), "planted: a signed app of another build is refused")
    release_apk.MOST = most

    def put(github, dry_run=False):
        release_apk.gh, release_apk.time = github, types.SimpleNamespace(monotonic=iter(range(0, 9000, 300)).__next__, sleep=lambda s: None)
        with contextlib.redirect_stdout(io.StringIO()):
            return refused(release_apk.put, TAG, signed, unsigned, "o/r", dry_run)

    github = GitHub()
    check(not put(github) and github.files["Nebula-Android.apk"] == SIGNED and "Nebula-Android.apk.signature" not in github.files, "the signed app gets on the draft")
    sent = len(github.asked)
    check(not put(github) and not any(wrote.search(a) for a in github.asked[sent:]), "and is not sent twice")
    github = GitHub()
    check(not put(github, True) and not any(wrote.search(a) for a in github.asked), "a dry run sends nothing")
    for fault, change in (("a published release", dict(draft=False)), ("a draft with another unsigned app", dict(files={"Nebula-Android-unsigned.apk": b"other"})),
                          ("a workflow that joins nothing", dict(joins=False))):
        github = GitHub()
        for name, value in change.items():
            setattr(github, name, value)
        check(put(github), "planted: %s is an error" % fault)

# ---- .github/workflows/release-join.yml, its one script as it is, with a stand-in gh and apksigner
JOIN = (TREE / ".github" / "workflows" / "release-join.yml").read_text(encoding="utf-8").replace("\r\n", "\n")
check("\npermissions:\n  contents: write\n\n" in JOIN and "secrets." not in JOIN and "\n    permissions:" not in JOIN and "on:\n  workflow_dispatch:\n" in JOIN,
      "release-join.yml has contents: write alone, no secret, and is started by hand or by the release PC")
script = "\n".join(line[10:] for line in JOIN.partition("        run: |\n")[2].split("\n"))
check("${{" not in script, "its inputs reach the script as variables")
bash = next((b for b in (r"C:\Program Files\Git\bin\bash.exe", "/bin/bash", "/usr/bin/bash") if pathlib.Path(b).is_file()), "bash")


def join_run(files, want, name="Nebula-Android.apk", tag=TAG, signer=0, text=script):
    """(exit code, what was sent, output)."""
    with tempfile.TemporaryDirectory(prefix="release-join-") as at:
        at = pathlib.Path(at)
        for each in ("draft", "temp", "sdk/build-tools/35.0.0"):
            (at / each).mkdir(parents=True)
        for file, data in files.items():
            (at / "draft" / file).write_bytes(data)
        (at / "sdk/build-tools/35.0.0/apksigner").write_text("#!/bin/sh\nexit %d\n" % signer, encoding="utf-8", newline="\n")
        (at / "sdk/build-tools/35.0.0/apksigner").chmod(0o755)
        head = """python3() { "%s" "$@"; }
gh() { case "$1 $2" in "release download") cp "%s/draft/$7" "$9/" ;; "release delete-asset") echo "gone $4" >> "%s/log" ;; *) exit 9 ;; esac; }
sh() { shift 2; for f in "$@"; do echo "sent ${f##*/} $(sha256sum < "$f" | cut -c1-64)" >> "%s/log"; done; }
""" % (pathlib.Path(sys.executable).as_posix(), at.as_posix(), at.as_posix(), at.as_posix())
        env = dict(os.environ, TAG=tag, NAME=name, WANT=want, RUNNER_TEMP=(at / "temp").as_posix(), ANDROID_HOME=(at / "sdk").as_posix(), GITHUB_REPOSITORY="o/r")
        done = subprocess.run([bash, "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", head + text], cwd=TREE, env=env, capture_output=True, text=True)
        log = (at / "log").read_text(encoding="utf-8") if (at / "log").is_file() else ""
        return done.returncode, log, (done.stdout + done.stderr)[-300:]


with tempfile.TemporaryDirectory(prefix="release-join-test-") as folder:
    (pathlib.Path(folder) / "u.apk").write_bytes(UNSIGNED)
    (pathlib.Path(folder) / "s.apk").write_bytes(SIGNED)
    small = release_apk.signature(pathlib.Path(folder) / "u.apk", pathlib.Path(folder) / "s.apk")
draft = {"Nebula-Android-unsigned.apk": UNSIGNED, "Nebula-Android.apk.signature": small}
code, log, out = join_run(draft, sha(SIGNED))
check(code == 0 and log == "sent Nebula-Android.apk %s\ngone Nebula-Android.apk.signature\n" % sha(SIGNED), "the joined app goes on the draft: %d %r %s" % (code, log, out))
for what, files, given in (("another SHA-256 than the release PC's", draft, dict(want=sha(b"other"))), ("another unsigned app", {**draft, "Nebula-Android-unsigned.apk": UNSIGNED + b"x"}, {}),
                           ("an app apksigner refuses", draft, dict(signer=1)), ("no signature on the draft", {"Nebula-Android-unsigned.apk": UNSIGNED}, {}),
                           ("another file's name", draft, dict(name="Nebula-Setup.exe")), ("a tag that is none", draft, dict(tag="v2.1.0;id"))):
    code, log, out = join_run(files, **{"want": sha(SIGNED), **given})
    check(code != 0 and not log, "planted: %s puts nothing on the draft: %d %r %s" % (what, code, log, out))

if failures:
    print("release_finish_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_finish_test.py: pass")
