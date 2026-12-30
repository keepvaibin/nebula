"""release_finish_test.py: what the release PC does after the release workflow: tools/release_finish.py and tools/release_apk.py.

python -X utf8 -I tools/gate/tests/release_finish_test.py

On a stand-in GitHub (a draft's files, a run and what it checked), with stand-ins for the release check and the signing script:
- nothing is downloaded, checked or signed when the run is not a success as a whole, built another commit, or is not there; when
  the release is published; when a package on it is not, by SHA-256, the one the run checked; when a file is there nobody made;
- a dry run sends nothing and signs nothing, and runs the release check with Defender and the private terms;
- after the signing the draft is held against what was signed: a missing signature, a package changed since, sums of other files;
- a checkout that is another commit than the tag's, or has changes, signs nothing; a signature file left by a signing that broke
  off is taken away and none may be left after it; an Authenticode-signed Setup is taken only when it is the checked file with that
  certificate's signature added, and its manifest is that file's;
- a join that ends without the app ends the waiting at once, and a signing that breaks off cancels it;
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
REAL_CHECKOUT, REAL_AUTHENTICODE = release_finish.the_checkout, release_finish.authenticode_of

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
        self.files["recomplauncher.json"] = b"{}"
        self.checked = {"windows-setup": ["Nebula-Setup.exe", "Nebula-Setup.exe.manifest"],
                        "linux-x64": [n for n in self.files if "Linux" in n or n == "recomplauncher.json"], "macos-universal": ["Nebula-macOS.zip", "Nebula-macOS.zip.manifest"],
                        "android": ["Nebula-Android-unsigned.apk"]}
        self.checked = {k: "".join("%s *%s\n" % (sha(self.files[n]), n) for n in v) for k, v in self.checked.items()}
        self.files["Nebula-2.1.0-ModSDK.zip"] = b"sdk"
        self.run = dict(databaseId=7, headSha=COMMIT, headBranch=TAG, event="push", status="completed", conclusion="success", workflowName="Release")
        self.asked, self.joins = [], True
        self.join_runs, self.ends = [], "success"

    def __call__(self, *args, limit=None):
        self.asked.append(" ".join(args))
        option = lambda name: args[args.index(name) + 1]  # noqa: E731
        if args[0] == "api":
            return COMMIT + "\n"
        if args[:2] == ("run", "list") and option("--workflow") == "release-join.yml":
            return json.dumps(self.join_runs)
        if args[:2] == ("run", "cancel"):
            next(r for r in self.join_runs if str(r["databaseId"]) == args[2])["status"] = "completed"
            return ""
        if args[:2] == ("release", "delete-asset"):
            del self.files[args[3]]
            return ""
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
            done = self.joins in (True, "no run")
            if done:
                self.files[given["name"]] = release_apk.join(self.files[given["name"].replace(".apk", "-unsigned.apk")], self.files.pop(given["name"] + ".signature"))
            if self.joins != "no run":
                self.join_runs.append(dict(databaseId=100 + len(self.join_runs), headBranch=option("--ref"), status="completed" if done or self.joins == "fails" else "in_progress",
                                           conclusion="success" if done else "failure" if self.joins == "fails" else ""))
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
    release_finish.the_checkout = lambda commit: None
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
                   ("the launcher's file changed since the check", after(lambda g: g.files.update({"recomplauncher.json": b"other"}))),
                   ("the launcher's file is gone", after(lambda g: g.files.pop("recomplauncher.json"))),
                   ("the sums leave a package out", after(lambda g: g.files.update({"SHA256SUMS": g.files["SHA256SUMS"].split(b"\n", 1)[1]}))),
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


# ---- the checkout that checks and signs is the tag's commit
def checkout_refused(*args, fault=None):
    def checkout(commit):
        raise release_finish.Wrong(fault)

    started = []
    release_finish.the_checkout = checkout
    release_finish.gh, release_finish.subprocess = GitHub(), types.SimpleNamespace(run=lambda command, **_: started.append(command) or types.SimpleNamespace(returncode=0))
    sys.argv = ["release_finish.py", TAG, *args]
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        try:
            release_finish.main()
            return None, started
        except SystemExit as stopped:
            return str(stopped.code), started


for args in (("--dry-run",), SIGN):
    said, started = checkout_refused(*args, fault="another commit")
    check(said and "another commit" in said and not started, "planted: a checkout that is not the tag's stops %s: %r %r" % (args[0], said, started))
said, _ = checkout_refused("--dry-run", "--allow-dirty", fault="another commit")
check(said is None, "--allow-dirty leaves the checkout out: %r" % said)


def stops(call):
    with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
        try:
            call()
            return False
        except release_finish.Wrong:
            return True


release_finish.subprocess, release_finish.the_checkout = subprocess, REAL_CHECKOUT
with tempfile.TemporaryDirectory(prefix="release-checkout-test-") as folder:
    clean = {k: v for k, v in os.environ.items() if not k.startswith("GIT_")}

    def git(*command):
        return subprocess.run(["git", "-c", "user.name=test", "-c", "user.email=test@localhost", "-c", "core.autocrlf=false", *command],
                              cwd=folder, env=clean, capture_output=True, text=True, check=True).stdout.strip()

    git("init", "-q")
    pathlib.Path(folder, "a").write_bytes(b"one\n")
    git("add", "a")
    git("commit", "-q", "--no-verify", "-m", "a commit")
    head = git("rev-parse", "HEAD")
    check(not stops(lambda: release_finish.the_checkout(head, folder)), "a clean checkout of the commit passes")
    check(stops(lambda: release_finish.the_checkout("d" * 40, folder)), "planted: another commit is refused")
    pathlib.Path(folder, "a").write_bytes(b"two\n")
    check(stops(lambda: release_finish.the_checkout(head, folder)), "planted: a changed file is refused")
    pathlib.Path(folder, "a").write_bytes(b"one\n")
    pathlib.Path(folder, "new").write_bytes(b"?")
    check(stops(lambda: release_finish.the_checkout(head, folder)), "planted: a new file is refused")

# ---- the small file of a signing that broke off
left = GitHub()
left.files["Nebula-Android.apk.signature"] = b"left"
said, _ = finish(left, "--dry-run")
check(said is None and "Nebula-Android.apk.signature" in left.files and not any(wrote.search(a) for a in left.asked), "a dry run says so and sends nothing: %r %r" % (said, left.asked))
said, _ = finish(left, *SIGN, sign=GitHub.signed)
check(said is None and "Nebula-Android.apk.signature" not in left.files, "a signing takes it away and goes on: %r" % said)
said, _ = finish(GitHub(), *SIGN, sign=after(lambda g: g.files.update({"Nebula-Android.apk.signature": b"left"})))
check(said and ".signature is still on the release" in said, "planted: a signature file left after the signing is said: %r" % said)


# ---- -AuthenticodeCert: the signed Setup is the checked one with a signature added
def program(body):
    """A small PE32+ program: headers and `body`."""
    data = bytearray(512)
    data[:2], data[60:64], data[64:68] = b"MZ", (64).to_bytes(4, "little"), b"PE\0\0"
    data[88:90] = (0x20B).to_bytes(2, "little")
    return bytes(data) + body


def with_signature(data, checksum=0):
    """What signing does to a program: padded to 8 bytes, the certificate table behind it, its place and the checksum in the header."""
    out = bytearray(data + bytes(-len(data) % 8))
    out[232:240] = len(out).to_bytes(4, "little") + (64).to_bytes(4, "little")
    out[152:156] = checksum.to_bytes(4, "little")
    return bytes(out) + b"certificate 12345" + bytes(47)


PLAIN = program(b"the setup's program" * 33)
check(release_finish.signed_from(with_signature(PLAIN), sha(PLAIN)), "the checked program with a signature added is that program")
for what, data in (("another program", with_signature(program(b"another program" * 40))), ("one byte changed beside the signature", with_signature(PLAIN[:600] + b"X" + PLAIN[601:])),
                   ("no signature", PLAIN), ("bytes behind the certificates", with_signature(PLAIN) + b"more"), ("no program", b"MZ")):
    check(not release_finish.signed_from(data, sha(PLAIN)), "planted: %s is not taken" % what)

THUMB = "AB" * 20
SIGNED_SETUP = with_signature(PLAIN)
CERT = ("--", "-SkipEvidence", "-AuthenticodeCert", THUMB)


def manifest_of(data, version="2.1.0"):
    return ("version=%s\nasset=Nebula-Setup.exe\nsize=%d\nsha256=%s\n" % (version, len(data), sha(data))).encode()


def unsigned_setup():
    github = GitHub()
    github.files["Nebula-Setup.exe"], github.files["Nebula-Setup.exe.manifest"] = PLAIN, manifest_of(PLAIN)
    github.checked["windows-setup"] = "".join("%s *%s\n" % (sha(github.files[n]), n) for n in ("Nebula-Setup.exe", "Nebula-Setup.exe.manifest"))
    return github


def authenticode_signs(setup=SIGNED_SETUP, manifest=None):
    def sign(github):
        github.signed()
        github.files["Nebula-Setup.exe"], github.files["Nebula-Setup.exe.manifest"] = setup, manifest_of(setup) if manifest is None else manifest
        sums = github.files["SHA256SUMS"].decode().splitlines()
        github.files["SHA256SUMS"] = "".join("%s\n" % (line if not line.endswith("*Nebula-Setup.exe") else sha(setup) + " *Nebula-Setup.exe") for line in sums).encode()
    return sign


release_finish.authenticode_of = lambda path: ("Valid", THUMB)
said, started = finish(unsigned_setup(), *CERT, sign=authenticode_signs())
check(said is None, "an Authenticode signing ends well: %r" % said)
said, _ = finish(unsigned_setup(), *SIGN, sign=authenticode_signs())
check(said and "Nebula-Setup.exe on the release is" in said, "planted: without -AuthenticodeCert another Setup is not taken: %r" % said)
for what, sign in (("a Setup of another build, signed", authenticode_signs(with_signature(program(b"another" * 50)))),
                   ("a manifest of the unsigned Setup", authenticode_signs(manifest=manifest_of(PLAIN))),
                   ("a manifest of another version", authenticode_signs(manifest=manifest_of(SIGNED_SETUP, "2.0.9")))):
    said, _ = finish(unsigned_setup(), *CERT, sign=sign)
    check(said, "planted: %s is refused after the signing: %r" % (what, said))
for status in (("NotSigned", ""), ("HashMismatch", THUMB), ("Valid", "CD" * 20)):
    release_finish.authenticode_of = lambda path, status=status: status
    said, _ = finish(unsigned_setup(), *CERT, sign=authenticode_signs())
    check(said and "Authenticode signature is not" in said, "planted: a signature Windows says %s of is refused: %r" % (status, said))
release_finish.authenticode_of = lambda path: ("Valid", THUMB)
for what, manifest in (("its manifest too", manifest_of(SIGNED_SETUP)), ("its manifest still the run's", manifest_of(PLAIN))):
    broke = unsigned_setup()
    broke.files["Nebula-Setup.exe"], broke.files["Nebula-Setup.exe.manifest"] = SIGNED_SETUP, manifest
    said, started = finish(broke, *CERT, sign=authenticode_signs())
    check(said is None and started and "sign-release.ps1" in " ".join(started[0]), "a signing that broke off with the Setup signed, %s, is taken up again: %r" % (what, said))
release_finish.authenticode_of, release_finish.subprocess = REAL_AUTHENTICODE, subprocess
check(release_finish.option_of(["-SkipEvidence", "-authenticodecert", "AB"], "AuthenticodeCert") == "AB" and release_finish.option_of(["-AuthenticodeCert:CD"], "AuthenticodeCert") == "CD"
      and release_finish.option_of(["-AndroidSigning", "x", "-SkipEvidence"], "AuthenticodeCert") == "", "-AuthenticodeCert is read as PowerShell reads it")


# The real signtool, with a key made here that is in no certificate store: what it does to a program is what signed_from takes back.
def real_signtool():
    kits = pathlib.Path(os.environ.get("ProgramFiles(x86)", r"C:\Program Files (x86)")) / "Windows Kits" / "10" / "bin"
    found = sorted(kits.glob("10.*/x64/signtool.exe"))
    return found[-1] if found else None


if os.name == "nt" and real_signtool():
    with tempfile.TemporaryDirectory(prefix="release-signtool-test-") as folder:
        folder = pathlib.Path(folder)
        compiled = pathlib.Path(os.environ["SystemRoot"], "Microsoft.NET", "Framework64", "v4.0.30319", "csc.exe")
        (folder / "a.cs").write_text("class P { static void Main() {} }\n", encoding="ascii")
        subprocess.run([str(compiled), "/nologo", "/out:" + str(folder / "a.exe"), str(folder / "a.cs")], check=True, capture_output=True)
        make = ("$k = [Security.Cryptography.RSA]::Create(2048); $r = New-Object Security.Cryptography.X509Certificates.CertificateRequest("
                "'CN=throwaway', $k, [Security.Cryptography.HashAlgorithmName]::SHA256, [Security.Cryptography.RSASignaturePadding]::Pkcs1); "
                "$u = New-Object Security.Cryptography.OidCollection; [void]$u.Add((New-Object Security.Cryptography.Oid '1.3.6.1.5.5.7.3.3')); "
                "$r.CertificateExtensions.Add((New-Object Security.Cryptography.X509Certificates.X509EnhancedKeyUsageExtension($u, $false))); "
                "$c = $r.CreateSelfSigned([DateTimeOffset]::Now.AddDays(-1), [DateTimeOffset]::Now.AddDays(1)); "
                "[IO.File]::WriteAllBytes('%s', $c.Export('Pfx', 'x'))" % (folder / "t.pfx"))
        subprocess.run(["powershell.exe", "-NoProfile", "-Command", make], check=True, capture_output=True)
        plain = (folder / "a.exe").read_bytes()
        subprocess.run([str(real_signtool()), "sign", "/f", str(folder / "t.pfx"), "/p", "x", "/fd", "SHA256", str(folder / "a.exe")], check=True, capture_output=True)
        signed = (folder / "a.exe").read_bytes()
        check(signed != plain and release_finish.signed_from(signed, sha(plain)), "signtool's signature is taken back to the checked program: %d -> %d" % (len(plain), len(signed)))
        changed = bytearray(signed)
        changed[len(plain) // 2] ^= 1
        check(not release_finish.signed_from(bytes(changed), sha(plain)), "planted: a signed program with a byte changed is not")
        status, by = release_finish.authenticode_of(folder / "a.exe")
        check(status != "Valid" and len(by) == 40, "Windows does not call a throwaway key's signature valid: %s %s" % (status, by))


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
    release_finish.AT_ONCE, at_once = 1, release_finish.AT_ONCE
    release_finish.gh = flaky = Flaky({"a.sig": 9})
    check(stops(lambda: release_finish.send("o/r", TAG, ["x/a.sig", "x/b.sig", "x/c.sig"])) and set(flaky.calls) == {"a.sig"},
          "planted: after one upload gave up no other is started: %r" % flaky.calls)
    release_finish.AT_ONCE = at_once
    # One that was going on beside it is not tried again.
    given_up, going = threading.Event(), threading.Event()

    class Beside(Flaky):
        def __call__(self, *args, limit=None):
            if args[3].endswith("b.sig"):
                going.set()
                given_up.wait(10)
                time.sleep(0.5)
            else:
                going.wait(10)
            try:
                return super().__call__(*args)
            finally:
                if self.calls.get("a.sig") == release_finish.TRIES:
                    given_up.set()

    release_finish.gh = flaky = Beside({"a.sig": 9, "b.sig": 9})
    check(stops(lambda: release_finish.send("o/r", TAG, ["x/a.sig", "x/b.sig"])) and flaky.calls == {"a.sig": release_finish.TRIES, "b.sig": 1},
          "planted: an upload beside one that gave up is not tried again: %r" % flaky.calls)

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

    def refused(call, *args, **named):
        try:
            call(*args, **named)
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

    def put(github, dry_run=False, **how):
        release_apk.gh, release_apk.time = github, types.SimpleNamespace(monotonic=iter(range(0, 9000, 300)).__next__, sleep=lambda s: None)
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return refused(release_apk.put, TAG, signed, unsigned, "o/r", dry_run, **how)

    github = GitHub()
    check(not put(github) and github.files["Nebula-Android.apk"] == SIGNED and "Nebula-Android.apk.signature" not in github.files, "the signed app gets on the draft")
    sent = len(github.asked)
    check(not put(github) and not any(wrote.search(a) for a in github.asked[sent:]), "and is not sent twice")
    github = GitHub()
    check(not put(github, True) and not any(wrote.search(a) for a in github.asked), "a dry run sends nothing")
    github = GitHub()
    put(github)
    check(any(a.startswith("workflow run release-join.yml --repo o/r --ref %s " % TAG) for a in github.asked), "the join runs as the tag has it: %r" % github.asked)

    # A join that ends without the app: said at once, not after the whole wait.
    github = GitHub()
    github.joins = "fails"
    failed = put(github)
    check(failed and len([a for a in github.asked if a.startswith("run list")]) == 2 and not any("Nebula-Android.apk" == n for n in github.files),
          "planted: a join that failed ends the waiting at once: %r" % github.asked)

    # --no-wait and `wait`, and `stop` when the signing around it fails.
    state = folder / "join.json"
    github = GitHub()
    check(not put(github, state_file=state) and json.loads(state.read_text()) == {"before": []}, "started and not waited for")
    with contextlib.redirect_stdout(io.StringIO()):
        check(not refused(release_apk.await_join, TAG, signed.name, "sha256:" + sha(SIGNED), "o/r", []), "and waited for later")
    github = GitHub()
    github.joins = False
    put(github, state_file=state)
    with contextlib.redirect_stdout(io.StringIO()):
        release_apk.stop(TAG, "o/r", [])
    check("run cancel 100 --repo o/r" in github.asked, "a join that is running is cancelled: %r" % github.asked)

    # An upload that broke off is tried again; one that keeps failing is an error. The join is never started twice.
    class Breaks(GitHub):
        def __init__(self, times):
            super().__init__()
            self.times = times

        def __call__(self, *args, limit=None):
            if args[:2] == ("release", "upload") and self.times:
                self.times -= 1
                raise release_apk.Wrong("broke off")
            return super().__call__(*args)

    github = Breaks(2)
    check(not put(github) and github.files["Nebula-Android.apk"] == SIGNED and len([a for a in github.asked if a.startswith("workflow run")]) == 1,
          "an upload that broke off twice goes up the third time")
    github = Breaks(3)
    check(put(github) and not any(a.startswith("workflow run") for a in github.asked), "planted: one that keeps failing starts no join")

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
def run_of(step):
    return "\n".join(line[10:] for line in step.partition("        run: |\n")[2].split("\n      - name:")[0].split("\n      #")[0].split("\n"))


join_step, cleanup_step = JOIN.partition("      - name: Join it")[2].partition("      - name: Take the signature off the draft")[::2]
script, cleanup = run_of(join_step), run_of(cleanup_step)
check("${{" not in script + cleanup, "its inputs reach the script as variables")
check("          ref: ${{ inputs.tag }}\n" in JOIN, "release-join.yml takes the tag's own scripts")
check("set -euo pipefail\n" in script and '[ -x "$signer" ]' in script, "a command that fails ends the join, and apksigner has to be there")
check("if: always()\n" in cleanup_step.partition("run: |")[0] and cleanup, "the signature file is taken off however the join ended")
bash = next((b for b in (r"C:\Program Files\Git\bin\bash.exe", "/bin/bash", "/usr/bin/bash") if pathlib.Path(b).is_file()), "bash")


def join_run(files, want, name="Nebula-Android.apk", tag=TAG, signer=0, text=script, breaks=0):
    """(exit code, what was sent, output). The workflow's two steps, the second run as `if: always()` runs it."""
    with tempfile.TemporaryDirectory(prefix="release-join-") as at:
        at = pathlib.Path(at)
        for each in ("draft", "temp", "sdk/build-tools/35.0.0"):
            (at / each).mkdir(parents=True)
        for file, data in files.items():
            (at / "draft" / file).write_bytes(data)
        if signer is not None:
            (at / "sdk/build-tools/35.0.0/apksigner").write_text("#!/bin/sh\nexit %d\n" % signer, encoding="utf-8", newline="\n")
            (at / "sdk/build-tools/35.0.0/apksigner").chmod(0o755)
        (at / "breaks").write_text("x" * breaks, encoding="ascii")
        head = """python3() { "%s" "$@"; }
sleep() { :; }
gh() { case "$1 $2" in
  "release download") if [ -s "@/breaks" ]; then b=$(cat "@/breaks"); printf %%s "${b%%x}" > "@/breaks"; return 1; fi; cp "@/draft/$7" "$9/" ;;
  "release view") ls "@/draft" ;;
  "release delete-asset") rm "@/draft/$4" && echo "gone $4" >> "@/log" ;;
  *) return 9 ;; esac; }
sh() { shift 2; for f in "$@"; do echo "sent ${f##*/} $(sha256sum < "$f" | cut -c1-64)" >> "@/log"; done; }
""" % pathlib.Path(sys.executable).as_posix()
        head = head.replace('"@/', '"%s/' % at.as_posix())
        env = dict(os.environ, TAG=tag, NAME=name, WANT=want, RUNNER_TEMP=(at / "temp").as_posix(), ANDROID_HOME=(at / "sdk").as_posix(), GITHUB_REPOSITORY="o/r")
        out, codes = "", []
        for each in (text, cleanup):
            done = subprocess.run([bash, "--noprofile", "--norc", "-e", "-o", "pipefail", "-c", head + each], cwd=TREE, env=env, capture_output=True, text=True)
            codes.append(done.returncode)
            out += done.stdout + done.stderr
        log = (at / "log").read_text(encoding="utf-8") if (at / "log").is_file() else ""
        check(codes[1] == 0 and not (at / "draft" / "Nebula-Android.apk.signature").is_file() or name != "Nebula-Android.apk" or tag != TAG,
              "no signature file stays on the draft: %r %s" % (codes, out[-300:]))
        return codes[0], log, out[-300:]


with tempfile.TemporaryDirectory(prefix="release-join-test-") as folder:
    (pathlib.Path(folder) / "u.apk").write_bytes(UNSIGNED)
    (pathlib.Path(folder) / "s.apk").write_bytes(SIGNED)
    small = release_apk.signature(pathlib.Path(folder) / "u.apk", pathlib.Path(folder) / "s.apk")
draft = {"Nebula-Android-unsigned.apk": UNSIGNED, "Nebula-Android.apk.signature": small}
done_log = "sent Nebula-Android.apk %s\ngone Nebula-Android.apk.signature\n" % sha(SIGNED)
code, log, out = join_run(draft, sha(SIGNED))
check(code == 0 and log == done_log, "the joined app goes on the draft: %d %r %s" % (code, log, out))
code, log, out = join_run(draft, sha(SIGNED), breaks=2)
check(code == 0 and log == done_log, "a download that broke off twice is made again: %d %r %s" % (code, log, out))
for what, files, given in (("another SHA-256 than the release PC's", draft, dict(want=sha(b"other"))), ("another unsigned app", {**draft, "Nebula-Android-unsigned.apk": UNSIGNED + b"x"}, {}),
                           ("an app apksigner refuses", draft, dict(signer=1)), ("no apksigner", draft, dict(signer=None)), ("a download that keeps failing", draft, dict(breaks=3)),
                           ("no signature on the draft", {"Nebula-Android-unsigned.apk": UNSIGNED}, {}),
                           ("another file's name", draft, dict(name="Nebula-Setup.exe")), ("a tag that is none", draft, dict(tag="v2.1.0;id"))):
    code, log, out = join_run(files, **{"want": sha(SIGNED), **given})
    check(code != 0 and "sent" not in log, "planted: %s puts nothing on the draft: %d %r %s" % (what, code, log, out))

# ---- tools/release_upload.sh: the check jobs add their files beside each other, so a call that fails is made again
def upload_run(breaks, listed=("SHA256SUMS",), gone=False):
    """(exit code, the calls made, output). breaks: {call: how often it fails}; gone: a delete that fails has taken the file."""
    with tempfile.TemporaryDirectory(prefix="release-upload-") as at:
        at = pathlib.Path(at)
        (at / "assets").write_text("".join(n + "\n" for n in listed), encoding="ascii", newline="\n")
        for call, times in breaks.items():
            (at / ("break-" + call)).write_text("x" * times, encoding="ascii")
        head = """gh() { echo "$2" >> "@/log"
  if [ -s "@/break-$2" ]; then b=$(cat "@/break-$2"); printf %%s "${b%%x}" > "@/break-$2"; [ %d = 0 ] || [ "$2" != delete-asset ] || : > "@/assets"; return 1; fi
  case "$2" in
  view) case "$*" in *isDraft*) echo true ;; *) cat "@/assets" ;; esac ;;
  delete-asset) : > "@/assets" ;;
  esac; }
export -f gh
""" % gone
        script = head.replace('"@/', '"%s/' % at.as_posix()) + 'export NEBULA_GH_PAUSE=0 GITHUB_REPOSITORY=o/r; bash tools/release_upload.sh v2.0.0 dist/Nebula-Setup.exe'
        done = subprocess.run([bash, "--noprofile", "--norc", "-c", script], cwd=TREE, capture_output=True, text=True)
        calls = (at / "log").read_text().split() if (at / "log").is_file() else []
        return done.returncode, calls, (done.stdout + done.stderr)[-300:]


code, calls, out = upload_run({"view": 2, "upload": 2, "delete-asset": 2})
check(code == 0 and calls.count("upload") == 3 and calls.count("delete-asset") == 3, "release_upload.sh tries each call again: %d %r %s" % (code, calls, out))
code, calls, out = upload_run({"delete-asset": 1}, gone=True)
check(code == 0 and calls.count("delete-asset") == 1 and calls[-1] == "upload", "a delete that failed but took the file is done: %d %r %s" % (code, calls, out))
for what, breaks in (("an upload", {"upload": 3}), ("a delete", {"delete-asset": 3}), ("a question about the draft", {"view": 3})):
    code, calls, out = upload_run(breaks)
    check(code != 0 and (what == "an upload" or "upload" not in calls), "planted: %s that keeps failing ends it: %d %r %s" % (what, code, calls, out))

if failures:
    print("release_finish_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("release_finish_test.py: pass")
