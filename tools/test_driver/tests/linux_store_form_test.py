"""linux_store_form_test.py: after a Linux update, a prepared game of another form than the new version's importer writes is
prepared again before the game starts (N-1094).

python -X utf8 -I tools/test_driver/tests/linux_store_form_test.py

The game reads only a game.pak of its own form (galaxy/asset_store.h kStoreVersion, bytes 8 to 11 of the file); the form changes
with releases, and an update (in the game, or install.sh run again) keeps the prepared game. Each package's files/STORE_VERSION
names the form its importer writes. Planted here: an install folder as install.sh makes it (current.json, versions/<version> with
the game, the importer and STORE_VERSION, content/game.pak, game-source.txt) and a package as package-linux.sh lays it out; the
game prints what it was given, the importer writes a store of form 61 and records its call; dialog tools are stand-ins first on
the PATH. The cases, for nebula-launch: a game of form 60 under a version of 61 is prepared again from the noted disc image with
no question, then the game starts with it; one of form 61 is left alone; a noted disc image that is not as it was (moved, another
size) makes it tell why and ask in a window, then note the chosen one; with nobody to ask it ends with 1 and words naming
install.sh --disc; a version with no STORE_VERSION (one made before it) leaves the game alone. For install.sh: an install notes the
disc image it prepared the game from (path and size); run again without --disc over a game of another form, it prepares it again
from the noted image; with the noted image gone and nobody to ask it ends with 1 and words naming --disc. Exit 0 when every case
holds.
"""
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
LINUX = TREE / "installer" / "linux"
MACHINE = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())
failures = []
IMPORTER = ('#!/bin/sh\n[ "$1" = room ] && { echo 1; exit 0; }\nprintf \'%%s\\n\' "$*" >> "%s"\n[ "$1" = import ] || exit 9\n[ -e "$2" ] || exit 8\n'
            'mkdir -p "$4" && printf \'NEBSTORE\\075\\000\\000\\000\\000\\000\\000\\000\' > "$4/game.pak"\n')


def check(ok, what):
    if not ok:
        failures.append(what)


def bash():
    for candidate in (r"C:\Program Files\Git\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if pathlib.Path(candidate).is_file():
            return candidate
    return shutil.which("bash")


def write_script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text.replace("\r\n", "\n"), encoding="utf-8", newline="\n")
    os.chmod(path, 0o755)


def read(path):
    return path.read_text(encoding="utf-8") if path.is_file() else ""


def store(version):
    return b"NEBSTORE" + version.to_bytes(4, "little") + b"\0" * 4


def form_of(path):
    data = path.read_bytes() if path.is_file() else b""
    return int.from_bytes(data[8:12], "little") if len(data) >= 12 else None


def plant_install(root, disc, form=60, store_version=61):
    version = root / "versions" / "2.1.0"
    write_script(version / "nebula", '#!/bin/sh\necho "game: $*"\n')
    write_script(version / "nebula-game.sh", (LINUX / "nebula-game.sh").read_text(encoding="utf-8"))
    write_script(version / "nebula-import", IMPORTER % (root / "imports.log").as_posix())
    if store_version is not None:
        (version / "STORE_VERSION").write_text("%d\n" % store_version, encoding="utf-8")
    (root / "content").mkdir(parents=True)
    (root / "content" / "game.pak").write_bytes(store(form))
    (root / "current.json").write_text('{\n  "version": "2.1.0",\n  "previous": "2.0.0"\n}\n', encoding="utf-8")
    (root / "game-source.txt").write_text("%s\n%d\n" % (disc.as_posix(), disc.stat().st_size), encoding="utf-8")
    write_script(root / "nebula-launch", (LINUX / "nebula-launch").read_text(encoding="utf-8"))


def zenity(folder, disc):
    calls = (folder / "calls.log").as_posix()
    write_script(folder / "zenity", '#!/bin/sh\nprintf \'%%s\\n\' "zenity $*" >> "%s"\n'
                 'case " $* " in *" --file-selection "*) printf \'%%s\\n\' "%s" ;; esac\nexit 0\n' % (calls, disc))
    for name in ("kdialog", "notify-send", "xmessage"):
        write_script(folder / name, '#!/bin/sh\nexit 5\n')
    return folder / "calls.log"


def environment(home, display=False, tools=None, terminal=False):
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "NEBULA_TERMINAL")}
    env["HOME"] = home.as_posix()
    home.mkdir(parents=True, exist_ok=True)
    if display:
        env["DISPLAY"] = ":99"
    if tools is not None:
        env["PATH"] = str(tools) + os.pathsep + env.get("PATH", "")
    if terminal:
        env["NEBULA_TERMINAL"] = "1"
    return env


def launch(root, **options):
    return subprocess.run([bash(), str(root / "nebula-launch")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env=environment(root.parent / "home", **options), timeout=60)


check(bash() is not None and (LINUX / "nebula-launch").is_file(), "the scripts and a shell are there")
with tempfile.TemporaryDirectory(prefix="linux-store-form-") as folder:
    tmp = pathlib.Path(folder)
    disc = tmp / "galaxy.iso"
    disc.write_bytes(b"disc")

    # ---- nebula-launch: prepared again from the noted disc image, no question.
    root = tmp / "a" / "Nebula"
    plant_install(root, disc)
    tools = tmp / "a" / "tools"
    calls = zenity(tools, disc.as_posix())
    done = launch(root, display=True, tools=tools)
    check(done.returncode == 0 and read(root / "imports.log").count("import ") == 1 and form_of(root / "content" / "game.pak") == 61,
          "a game of form 60 under a version of 61 is prepared again: %r %r %r" % (done.returncode, done.stderr, read(root / "imports.log")))
    check(read(calls) == "" and "game: --pak" in read(root / "logs" / "game.log"), "with no question, and the game starts: %r" % read(calls))
    check(not (root / "content.new").exists() and not (root / "content.old").exists() and not (root / "import.log").exists(),
          "nothing of the import is left beside the game")
    launch(root, display=True, tools=tools)
    check(read(root / "imports.log").count("import ") == 1, "a game of the version's own form is left alone")

    # ---- The noted disc image is not as it was: told why, asked in a window, the chosen one noted.
    root = tmp / "b" / "Nebula"
    plant_install(root, disc)
    (root / "game-source.txt").write_text("%s\n99\n" % disc.as_posix(), encoding="utf-8")
    tools = tmp / "b" / "tools"
    calls = zenity(tools, disc.as_posix())
    done = launch(root, display=True, tools=tools)
    shown = read(calls)
    check(done.returncode == 0 and "newer form" in shown and "--file-selection" in shown and form_of(root / "content" / "game.pak") == 61,
          "a noted image of another size: told why, asked, prepared again: %r %r" % (done.returncode, shown))
    noted = read(root / "game-source.txt").splitlines()
    check(noted[1:2] == ["4"] and noted[0].endswith("/galaxy.iso"), "the chosen image is noted with its size: %r" % noted)

    # ---- Nobody to ask: the words, 1, the game not started.
    root = tmp / "c" / "Nebula"
    plant_install(root, disc)
    (root / "game-source.txt").unlink()
    done = launch(root)
    message = read(root / "nebula-message.txt")
    check(done.returncode == 1 and "newer form" in message and "--disc" in message and not (root / "logs" / "game.log").exists(),
          "no noted image and nobody to ask: 1, and the words name install.sh --disc: %r %r" % (done.returncode, message))
    check(form_of(root / "content" / "game.pak") == 60, "and the game before stays")

    # ---- A version made before STORE_VERSION leaves the game alone.
    root = tmp / "d" / "Nebula"
    plant_install(root, disc, store_version=None)
    done = launch(root)
    check(done.returncode == 0 and not (root / "imports.log").exists() and form_of(root / "content" / "game.pak") == 60,
          "no STORE_VERSION: nothing prepared again: %r" % read(root / "imports.log"))

    # ---- install.sh: the install notes its disc image; run again over a game of another form, it prepares it again.
    top = tmp / "e" / "Nebula-2.1.0-linux-x64"
    write_script(top / "install.sh", (LINUX / "install.sh").read_text(encoding="utf-8"))
    write_script(top / "files" / "nebula", '#!/bin/sh\necho "game: $*"\n')
    write_script(top / "files" / "nebula-game.sh", (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8"))
    write_script(top / "files" / "nebula-import", IMPORTER % (tmp / "e" / "imports.log").as_posix())
    (top / "files" / "STORE_VERSION").write_text("61\n", encoding="utf-8")
    write_script(top / "support" / "nebula-launch", (LINUX / "nebula-launch").read_text(encoding="utf-8"))
    write_script(top / "support" / "uninstall.sh", (LINUX / "uninstall.sh").read_text(encoding="utf-8"))
    (top / "support" / "VERSION").write_text("2.1.0\n", encoding="utf-8")
    (top / "support" / "ARCH").write_text(MACHINE, encoding="utf-8")
    (top / "support" / "dev.nebula.galaxy.desktop").write_text("[Desktop Entry]\nExec=nebula-launch\n", encoding="utf-8")
    (top / "support" / "dev.nebula.galaxy.png").write_bytes(b"png")
    xdg = tmp / "e" / "data"
    env = environment(tmp / "e" / "home", terminal=True)
    env["XDG_DATA_HOME"] = xdg.as_posix()
    run = lambda *args: subprocess.run([bash(), str(top / "install.sh"), *args], capture_output=True, text=True,
                                       stdin=subprocess.DEVNULL, env=env, cwd=str(top), timeout=60)
    done = run("--disc", str(disc))
    root = xdg / "Nebula"
    noted = read(root / "game-source.txt").splitlines()
    check(done.returncode == 0 and noted[1:2] == ["4"] and noted[0].endswith("/galaxy.iso"),
          "install.sh notes the disc image it prepared the game from: %r %r" % (done.returncode, noted))
    (root / "content" / "game.pak").write_bytes(store(60))
    done = run()
    check(done.returncode == 0 and read(tmp / "e" / "imports.log").count("import ") == 2 and form_of(root / "content" / "game.pak") == 61
          and "newer form" in done.stdout,
          "run again without --disc over a game of form 60: prepared again from the noted image: %r %r" % (done.returncode, done.stdout))
    run()
    check(read(tmp / "e" / "imports.log").count("import ") == 2, "a game of the package's own form is kept as before")
    (root / "content" / "game.pak").write_bytes(store(60))
    disc.rename(tmp / "moved.iso")
    done = run()
    check(done.returncode == 1 and "--disc" in done.stderr and form_of(root / "content" / "game.pak") == 60,
          "the noted image gone, nobody to ask: 1, the words name --disc, the game before stays: %r %r" % (done.returncode, done.stderr))

if failures:
    print("linux_store_form_test.py: FAILED:\n  " + "\n  ".join(f for f in failures if f))
    sys.exit(1)
print("linux_store_form_test.py: pass")
