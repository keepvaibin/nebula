"""check_ios_app.py: whether each program in Nebula.app for iPhone and iPad (or in an .ipa or zip of it) can be signed again at its install.

    python -X utf8 -I tools/check_ios_app.py <Nebula.app | Nebula.ipa | Nebula-iPad.zip> [--mods | --no-mods]

Reads the files only (no Mac is needed; build_ios.sh runs it on every app it makes). What installs an .ipa (AltStore, SideStore,
Sideloadly, an Apple developer's own codesign) signs one program of each framework, the CFBundleExecutable of its Info.plist, and
the app's own. iOS refuses to load a program left with another signature ("code signature invalid", NEB-S03), so:
  - a folder in Frameworks is a .framework with exactly one Mach-O file, at its top, named by its Info.plist's CFBundleExecutable
    and by the framework's own name; a .dylib may lie in Frameworks itself (it is signed as a file of its own);
  - no Mach-O file is anywhere else but the app's own program;
  - each framework's identifier is a valid one (letters, digits, "-" and ".") and no other's;
  - every Mach-O file is for arm64, has a code signature and an install name that is its place (@rpath/<name>.framework/<name>).
The app holds smg_game_plain.framework and, with --mods, smg_game.framework; with --no-mods that one is not there.

Prints what it found, one line each; exit 0 when the app is as asked, 1 when not, 2 when it cannot be read.
"""
import importlib.util
import pathlib
import plistlib
import re
import struct
import sys
import zipfile

spec = importlib.util.spec_from_file_location("check_macos_app", pathlib.Path(__file__).resolve().parent / "check_macos_app.py")
macho = importlib.util.module_from_spec(spec)
spec.loader.exec_module(macho)


def app_files(path):
    """{name below Nebula.app: loader of its bytes} of a folder, an .ipa or a zip."""
    if path.is_dir():
        return macho.app_files(path)[0]
    archive = zipfile.ZipFile(path)
    names = [n for n in archive.namelist() if not n.endswith("/")]
    apps = sorted({n.split("Nebula.app/")[0] + "Nebula.app/" for n in names if "Nebula.app/" in n and not n.startswith("__MACOSX/")})
    if len(apps) != 1:
        raise macho.Unreadable("the archive holds %d Nebula.app (it should hold one)" % len(apps))
    return {n[len(apps[0]):]: (lambda n=n: archive.read(n)) for n in names if n.startswith(apps[0])}


def plist_of(files, name):
    try:
        found = plistlib.loads(files[name]())
    except Exception:  # not there, or no property list
        return {}
    return found if isinstance(found, dict) else {}


def check(path, mods):
    """(lines, number of faults)."""
    files, lines, faults = app_files(path), [], []
    programs = sorted(n for n in files if macho.is_macho(files[n]()))
    app_program = plist_of(files, "Info.plist").get("CFBundleExecutable")
    if app_program not in programs:
        faults.append("the app's own program (CFBundleExecutable %r) is not there" % app_program)
    folders = sorted({n.split("/")[1] for n in files if n.startswith("Frameworks/") and n.count("/") > 1})
    allowed, identifiers = {app_program: None}, {}
    for folder in folders:
        inside = [n for n in programs if n.startswith("Frameworks/%s/" % folder)]
        if not folder.endswith(".framework"):
            faults.append("Frameworks/%s is no .framework" % folder)
            continue
        name = folder[:-len(".framework")]
        info = plist_of(files, "Frameworks/%s/Info.plist" % folder)
        if len(inside) != 1:
            faults.append("%s holds %d programs (%s): only its CFBundleExecutable is signed at an install"
                          % (folder, len(inside), ", ".join(n.rsplit("/", 1)[1] for n in inside) or "none"))
        if info.get("CFBundleExecutable") != name or "Frameworks/%s/%s" % (folder, name) not in inside:
            faults.append("%s: its CFBundleExecutable is %r, not its program %s" % (folder, info.get("CFBundleExecutable"), name))
        identifier = info.get("CFBundleIdentifier")
        if not isinstance(identifier, str) or not re.fullmatch(r"[A-Za-z0-9.-]+", identifier):
            faults.append("%s: the identifier %r is none iOS takes" % (folder, identifier))
        elif identifier in identifiers:
            faults.append("%s has the identifier of %s, %s" % (folder, identifiers[identifier], identifier))
        else:
            identifiers[identifier] = folder
        allowed["Frameworks/%s/%s" % (folder, name)] = "@rpath/%s/%s" % (folder, name)
    for name in programs:
        if name not in allowed and re.fullmatch(r"Frameworks/[^/]+\.dylib", name):
            allowed[name] = "@rpath/" + name.split("/", 1)[1]
        if name not in allowed and not name.startswith("Frameworks/"):
            faults.append("%s is a program outside Frameworks: nothing signs it at an install" % name)
        for cpu, piece in macho.slices(files[name]()):
            _filetype, commands = macho.commands(piece)
            if cpu != "arm64":
                faults.append("%s has a %s half" % (name, cpu))
            if macho.signature_of(piece, commands) is None:
                faults.append("%s has no code signature" % name)
            named = [macho.c_string(body, struct.unpack("<I", body[8:12])[0]) for cmd, body in commands if cmd == macho.LC_ID_DYLIB]
            if allowed.get(name) is not None and named != [allowed[name]]:
                faults.append("%s has the install name %s, not %s" % (name, ", ".join(named) or "(none)", allowed[name]))
        lines.append(name)
    if "smg_game_plain.framework" not in folders:
        faults.append("the app has no Frameworks/smg_game_plain.framework (the game module)")
    if mods is True and "smg_game.framework" not in folders:
        faults.append("the app has no Frameworks/smg_game.framework (the game module with the mod rows)")
    if mods is False and "smg_game.framework" in folders:
        faults.append("the app has Frameworks/smg_game.framework (the game module with the mod rows): no mod support was asked")
    return lines + ["FAULT: " + f for f in faults], len(faults)


def main(argv):
    mods = True if "--mods" in argv else False if "--no-mods" in argv else None
    paths = [a for a in argv if not a.startswith("--")]
    if len(paths) != 1 or any(a.startswith("--") and a not in ("--mods", "--no-mods") for a in argv):
        print(__doc__)
        return 2
    try:
        lines, faults = check(pathlib.Path(paths[0]), mods)
    except (macho.Unreadable, OSError, zipfile.BadZipFile, struct.error) as why:
        print("check_ios_app.py: cannot read %s: %s" % (paths[0], why))
        return 2
    print("\n".join(lines))
    print("check_ios_app.py: %s" % ("%d faults" % faults if faults else "every program is one an install signs"))
    return 1 if faults else 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
