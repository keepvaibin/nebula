"""ios_app_check_test.py: tools/check_ios_app.py tells an iPhone and iPad app whose every program an install signs from one it does not.

python -X utf8 -I tools/gate/tests/ios_app_check_test.py

Apps are planted in a temporary folder with Mach-O files made here. The app as build_ios.sh makes it passes, as a folder, an .ipa and
a zip, with mod support and without; then each of these is planted alone and must be refused: both game modules in one framework (the
2.0.0 layout: the plain module kept its old signature after AltStore's or Sideloadly's, and the start stopped with NEB-S03), a framework
with no program, one whose CFBundleExecutable is another name or that has no Info.plist, two frameworks with one identifier, an
identifier with an underscore, a program outside Frameworks, one with no signature, one with another install name, one with an Intel
half's processor, no plain module, no rows module with --mods and one with --no-mods. Exit 0 when every case holds.
"""
import io
import pathlib
import plistlib
import struct
import subprocess
import sys
import tempfile
import zipfile

TOOL = pathlib.Path(__file__).resolve().parents[3] / "tools" / "check_ios_app.py"
ARM, X86 = 0x0100000C, 0x01000007
failures = []


def macho(install_name=None, signed=True, cpu=ARM):
    commands, count = b"", 0
    if install_name:
        name = install_name.encode() + b"\0"
        size = (24 + len(name) + 7) & ~7
        commands += struct.pack("<IIIIII", 0x0D, size, 24, 0, 0, 0) + name.ljust(size - 24, b"\0")
        count += 1
    blob = b""
    if signed:
        directory = struct.pack(">IIIIIIIIIBBBBIII", 0xFADE0C02, 54, 0x20500, 2, 52, 52, 0, 0, 0, 32, 2, 0, 12, 0, 0, 0) + b"n\0"
        blob = struct.pack(">IIIII", 0xFADE0CC0, 20 + len(directory), 1, 0, 20) + directory
        commands += struct.pack("<IIII", 0x1D, 16, 32 + len(commands) + 16, len(blob))
        count += 1
    return struct.pack("<IiiIIIII", 0xFEEDFACF, cpu, 0, 6 if install_name else 2, count, len(commands), 0, 0) + commands + blob


def framework(name, identifier):
    at = "Frameworks/%s.framework/" % name
    return {at + name: macho("@rpath/%s.framework/%s" % (name, name)),
            at + "Info.plist": plistlib.dumps({"CFBundleExecutable": name, "CFBundleIdentifier": identifier}),
            at + "_CodeSignature/CodeResources": b"<plist/>"}


def app(mods=True):
    files = {"Info.plist": plistlib.dumps({"CFBundleExecutable": "Nebula"}, fmt=plistlib.FMT_BINARY), "Nebula": macho(), "Assets.car": b"BOMStore"}
    files.update(framework("smg_game_plain", "dev.nebula.galaxy.smg-game-plain"))
    if mods:
        files.update(framework("smg_game", "dev.nebula.galaxy.game"))
    return files


def run(files, how, *more):
    with tempfile.TemporaryDirectory() as folder:
        root = pathlib.Path(folder)
        if how == "folder":
            path = root / "Nebula.app"
            for name, data in files.items():
                (path / name).parent.mkdir(parents=True, exist_ok=True)
                (path / name).write_bytes(data)
        else:
            held = io.BytesIO()
            with zipfile.ZipFile(held, "w") as archive:
                for name, data in files.items():
                    archive.writestr(("Payload/Nebula.app/" if how == "ipa" else "Nebula.app/") + name, data)
            path = root / ("Nebula." + how)
            path.write_bytes(held.getvalue())
        done = subprocess.run([sys.executable, "-X", "utf8", "-I", str(TOOL), str(path), *more], capture_output=True, text=True, encoding="utf-8")
        return done.returncode, done.stdout + done.stderr


for how in ("folder", "ipa", "zip"):
    for mods in (True, False):
        code, out = run(app(mods), how, "--mods" if mods else "--no-mods")
        if code != 0 or "FAULT" in out:
            failures.append("the app build_ios.sh makes passes (%s, mods %s): %d %s" % (how, mods, code, out))

PLAIN, ROWS = "Frameworks/smg_game_plain.framework/", "Frameworks/smg_game.framework/"


def without(files, start):
    return {n: d for n, d in files.items() if not n.startswith(start)}


both = dict(without(app(), PLAIN), **{ROWS + "smg_game_plain": macho("@rpath/smg_game.framework/smg_game_plain")})
for what, files, words, mode in (
        ("both modules in one framework", both, ["holds 2 programs (smg_game, smg_game_plain)", "no Frameworks/smg_game_plain.framework"], "--mods"),
        ("a second program in a framework", dict(app(), **{ROWS + "smg_game_plain": macho("@rpath/x")}), ["smg_game.framework holds 2 programs"], "--mods"),
        ("a framework with no program", {n: d for n, d in app().items() if n != PLAIN + "smg_game_plain"}, ["holds 0 programs"], "--mods"),
        ("another CFBundleExecutable", dict(app(), **{PLAIN + "Info.plist": plistlib.dumps({"CFBundleExecutable": "smg_game", "CFBundleIdentifier": "a.b"})}),
         ["its CFBundleExecutable is 'smg_game'"], "--mods"),
        ("no Info.plist", {n: d for n, d in app().items() if n != PLAIN + "Info.plist"}, ["CFBundleExecutable is None"], "--mods"),
        ("one identifier twice", dict(app(), **framework("smg_game_plain", "dev.nebula.galaxy.game")), ["has the identifier of"], "--mods"),
        ("an identifier with an underscore", dict(app(), **framework("smg_game_plain", "dev.nebula.smg_game")), ["is none iOS takes"], "--mods"),
        ("a program outside Frameworks", dict(app(), **{"tool": macho()}), ["tool is a program outside Frameworks"], "--mods"),
        ("a program with no signature", dict(app(), **{PLAIN + "smg_game_plain": macho("@rpath/smg_game_plain.framework/smg_game_plain", signed=False)}),
         ["smg_game_plain has no code signature"], "--mods"),
        ("another install name", dict(app(), **{PLAIN + "smg_game_plain": macho("@rpath/smg_game.framework/smg_game_plain")}), ["has the install name"], "--mods"),
        ("an Intel program", dict(app(), **{"Nebula": macho(cpu=X86)}), ["Nebula has a x86_64 half"], "--mods"),
        ("no plain module", without(app(), PLAIN), ["no Frameworks/smg_game_plain.framework"], "--mods"),
        ("no rows module with mod support", app(False), ["no Frameworks/smg_game.framework"], "--mods"),
        ("a rows module without mod support", app(), ["no mod support was asked"], "--no-mods")):
    code, out = run(files, "folder", mode)
    if code != 1 or any(w not in out for w in words):
        failures.append("%s is refused: %d %s" % (what, code, out))
code, out = run({"readme.txt": b"no app"}, "folder")
if code == 0:
    failures.append("a folder with no program is refused: %s" % out)

if failures:
    print("ios_app_check_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("ios_app_check_test.py: pass")
