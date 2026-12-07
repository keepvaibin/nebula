"""android_apk_id_test.py: the device tools install only the test app, by the APK's own id (tools/lumacore/luma_test_android.py).

python -X utf8 -I tools/test_driver/tests/android_apk_id_test.py

adb installs an APK by the id in its manifest, so a player's build (dev.nebula.galaxy, a build without -Debuggable) given to
--apk would replace the player's game. apk_package reads the id from AndroidManifest.xml's compiled form; install_test_app asks
adb only when it is dev.nebula.galaxy.test. Planted here: APKs whose manifest is written as aapt2 writes it (the string pool in
UTF-16, and in UTF-8), with the test app's id, the player's, an id given as a typed string, an archive with no manifest and a file
that is no archive; a stand-in device records every adb call. The cases: each id read as written; the test app installed with one
adb call; the player's build, a manifest that cannot be read and no archive refused with no adb call and words naming the id; the
prepare and start-check commands route their install through the check. Exit 0 when every case holds.
"""
import pathlib
import struct
import sys
import tempfile
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(TREE / "tools" / "lumacore"))
import luma_test_android as lta  # noqa: E402

failures = []


def check(ok, text):
    if not ok:
        failures.append(text)


def pool(strings, utf8):
    """A string pool chunk (ResStringPool_header and its strings) as aapt2 writes it."""
    body = b""
    offsets = []
    for s in strings:
        offsets.append(len(body))
        if utf8:
            raw = s.encode("utf-8")
            body += bytes([len(s), len(raw)]) + raw + b"\0"
        else:
            body += struct.pack("<H", len(s)) + s.encode("utf-16-le") + b"\0\0"
    while len(body) % 4:
        body += b"\0"
    head = 28
    start = head + 4 * len(strings)
    size = start + len(body)
    return struct.pack("<HHIIIIII", 0x0001, head, size, len(strings), 0, 0x100 if utf8 else 0, start, 0) + \
        b"".join(struct.pack("<I", o) for o in offsets) + body


def manifest(package, utf8=False, typed=False, element="manifest"):
    """AndroidManifest.xml compiled: the pool, then <manifest versionCode=... package=...> (a namespaced attribute first)."""
    strings = ["versionCode", "package", element, "http://schemas.android.com/apk/res/android", package]
    android_ns, value = 3, 4
    attrs = struct.pack("<IIIHBBI", android_ns, 0, 0xFFFFFFFF, 8, 0, 0x10, 1)
    if typed:  # the value given only as a typed string
        attrs += struct.pack("<IIIHBBI", 0xFFFFFFFF, 1, 0xFFFFFFFF, 8, 0, 0x03, value)
    else:
        attrs += struct.pack("<IIIHBBI", 0xFFFFFFFF, 1, value, 8, 0, 0x03, value)
    start = struct.pack("<HHI", 0x0102, 16, 36 + len(attrs)) + struct.pack("<II", 1, 0xFFFFFFFF) + \
        struct.pack("<IIHHHHHH", 0xFFFFFFFF, 2, 20, 20, 2, 0, 0, 0) + attrs
    chunks = pool(strings, utf8) + start
    return struct.pack("<HHI", 0x0003, 8, 8 + len(chunks)) + chunks


class Device:
    def __init__(self):
        self.calls = []

    def adb(self, *args, **kwargs):
        self.calls.append(args)

        class Done:
            returncode = 0
            stdout = b"Performing Streamed Install\nSuccess\n"
            stderr = b""
        return Done()


with tempfile.TemporaryDirectory() as tmp:
    tmp = pathlib.Path(tmp)

    def apk(name, data=None, entries=None):
        path = tmp / name
        with zipfile.ZipFile(path, "w") as z:
            if data is not None:
                z.writestr("AndroidManifest.xml", data)
            for entry, body in (entries or {}).items():
                z.writestr(entry, body)
        return str(path)

    test16 = apk("test16.apk", manifest(lta.PACKAGE))
    test8 = apk("test8.apk", manifest(lta.PACKAGE, utf8=True))
    typed = apk("typed.apk", manifest(lta.PACKAGE, typed=True))
    player16 = apk("player16.apk", manifest("dev.nebula.galaxy"))
    player8 = apk("player8.apk", manifest("dev.nebula.galaxy", utf8=True))
    nomanifest = apk("none.apk", entries={"classes.dex": b"dex"})
    other = apk("other.apk", manifest(lta.PACKAGE, element="application"))
    garbage = tmp / "garbage.apk"
    garbage.write_bytes(b"not a zip")
    cut = apk("cut.apk", manifest(lta.PACKAGE)[:40])

    for path, want in ((test16, lta.PACKAGE), (test8, lta.PACKAGE), (typed, lta.PACKAGE), (player16, "dev.nebula.galaxy"),
                       (player8, "dev.nebula.galaxy"), (nomanifest, None), (other, None), (str(garbage), None), (cut, None)):
        got = lta.apk_package(path)
        check(got == want, "apk_package(%s) is %r, not %r" % (pathlib.Path(path).name, got, want))

    device = Device()
    said = lta.install_test_app(device, test16)
    check(device.calls == [("install", "-r", test16)], "the test app: adb calls %r" % device.calls)
    check(said == "Success", "the test app: adb's last line %r" % said)

    for path, words in ((player16, "dev.nebula.galaxy"), (player8, "dev.nebula.galaxy"), (nomanifest, "unreadable"),
                        (str(garbage), "unreadable")):
        device = Device()
        try:
            lta.install_test_app(device, path)
            check(False, "%s was not refused" % pathlib.Path(path).name)
        except SystemExit as e:
            check(words in str(e) and lta.PACKAGE in str(e), "%s refused with %r" % (pathlib.Path(path).name, str(e)))
        check(device.calls == [], "%s: adb was asked %r" % (pathlib.Path(path).name, device.calls))

source = (TREE / "tools" / "lumacore" / "luma_test_android.py").read_text(encoding="utf-8")
check(source.count('adb("install"') == 1, "luma_test_android.py has %d adb installs; only install_test_app may install" %
      source.count('adb("install"'))
check(source.count("install_test_app(device, args.apk)") == 2, "prepare and start-check do not both install through the check")

# A real build, where one is on this machine: preflight's test app and a player's build.
for path in sorted(pathlib.Path("D:/NebulaWork/build").glob("fast-Nebula-*/android/Nebula.apk"))[:1]:
    check(lta.apk_package(str(path)) == lta.PACKAGE, "%s reads as %r" % (path, lta.apk_package(str(path))))

if failures:
    print("android_apk_id_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("android_apk_id_test.py: pass")
