"""linux_appimage_test.py: the AppImage's start script (installer/linux/AppRun) prepares the game once, starts it with the data
folder install.sh uses, keeps a log and never ends without a word (P-353).

python -X utf8 -I tools/test_driver/tests/linux_appimage_test.py

The script is run by sh with $APPDIR a planted image folder whose "nebula" prints what it was given on its two outputs and whose
"nebula-import" records its call and makes <output>/game.pak, a store header of form 61 (or fails, for a disc image named bad.iso);
an image may hold STORE_VERSION, the form its importer writes; $XDG_DATA_HOME is a planted
folder, so the data folder is <it>/Nebula. Dialog tools are stand-ins put first on the PATH that record their calls; zenity's file
chooser answers with the disc image the case gives.

The cases: the first start asks for the disc image, prepares the game into <data>/content and starts the game with it and
<data>/saves, its outputs in <data>/logs/game.log; a second start prepares nothing; a bare --import is dropped and --import <file>
reaches the game; an import that went well leaves no import.log; no disc image chosen, an import that fails (no content left, the
words name import.log) and a damaged image each
end with 1 and the words; a start check or a start that names its pak (the game starting itself again after an update) reaches the
game as given, with nothing prepared; a game ending with an error is told with the log's place, the system's terminate signal is
not. A prepared game of another form than the image's STORE_VERSION (an update) is prepared again: from the disc image it was last
prepared from (<data>/game-source.txt) without a question while that is there as it was, else from one the player chooses after
being told why; one of the image's own form is left alone. Exit 0 when every case holds.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
SCRIPT = TREE / "installer" / "linux" / "AppRun"
failures = []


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
    """A game.pak's first bytes: a store header whose bytes 8 to 11 are its form, little-endian (galaxy/asset_store.h)."""
    return b"NEBSTORE" + version.to_bytes(4, "little") + b"\0" * 4


def plant(appdir, exit_code=0, store_version=None):
    """The image's folder: AppRun, the game and the importer as stand-ins (the importer writes a store of form 61), and
    STORE_VERSION when `store_version` is given. The importer's calls go to <appdir>/imports.log."""
    write_script(appdir / "AppRun", SCRIPT.read_text(encoding="utf-8"))
    write_script(appdir / "nebula", '#!/bin/sh\necho "out: $*"\necho "err: the log line" >&2\nexit %d\n' % exit_code)
    write_script(appdir / "nebula-game.sh", (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8"))
    write_script(appdir / "nebula-import",
                 '#!/bin/sh\nprintf \'%%s\\n\' "$*" >> "%s"\n'
                 'case $2 in *bad.iso) echo "not a Super Mario Galaxy disc" >&2; mkdir -p "$4"; exit 1 ;; esac\n'
                 'mkdir -p "$4" && printf \'NEBSTORE\\075\\000\\000\\000\\000\\000\\000\\000\' > "$4/game.pak"\n'
                 % (appdir / "imports.log").as_posix())
    if store_version is not None:
        (appdir / "STORE_VERSION").write_text("%d\n" % store_version, encoding="utf-8")


def stand_ins(folder, works=(), disc=None):
    """zenity, kdialog, notify-send and xmessage recording their calls in <folder>/calls.log: those in `works` show their window
    (exit 0), the others fail as a tool with no display would (exit 5). zenity's file chooser prints `disc` (exit 0) when one is
    given, else nothing (exit 1, as when the person closes it)."""
    for name in ("zenity", "kdialog", "notify-send", "xmessage"):
        status = 0 if name in works else 5
        chooser = ""
        if name == "zenity":
            chooser = ('[ "$1" = --file-selection ] && { printf \'%%s\' "%s"; exit 0; }\n' % disc) if disc else \
                '[ "$1" = --file-selection ] && exit 1\n'
        write_script(folder / name, '#!/bin/sh\nprintf \'%%s %%s\\n\' "%s" "$*" >> "%s"\n%sexit %d\n' % (
            name, (folder / "calls.log").as_posix(), chooser, status))
    return folder / "calls.log"


def run(appdir, data_home, *args, terminal=False, display=False, tools=None):
    env = dict(os.environ)
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "NEBULA_TERMINAL", "APPIMAGE"):
        env.pop(name, None)
    if terminal:
        env["NEBULA_TERMINAL"] = "1"
    if display:
        env["DISPLAY"] = ":99"
    if tools is not None:
        env["PATH"] = str(tools) + os.pathsep + env.get("PATH", "")
    env["APPDIR"] = appdir.as_posix()
    env["XDG_DATA_HOME"] = data_home.as_posix()
    env["HOME"] = (data_home.parent / "home").as_posix()
    return subprocess.run([bash(), str(appdir / "AppRun"), *args], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env=env)


check(SCRIPT.is_file() and bash() is not None, "the script and a shell are there")
with tempfile.TemporaryDirectory(prefix="linux-appimage-") as folder:
    tmp = pathlib.Path(folder)
    disc = tmp / "galaxy.iso"
    disc.write_bytes(b"disc")
    appdir = tmp / "image"
    plant(appdir)
    home = tmp / "share"
    data = home / "Nebula"
    tools = tmp / "tools-first"
    calls = stand_ins(tools, works=("zenity", "notify-send"), disc=disc.as_posix())

    # ---- The first start: the disc image chosen in a window, the game prepared, then started with it.
    done = run(appdir, home, display=True, tools=tools)
    log = data / "logs" / "game.log"
    imports = read(appdir / "imports.log")
    check(done.returncode == 0, "the first start ends as the game ends: %s" % done.stderr)
    check("zenity --file-selection" in read(calls), "the disc image is asked for in a window: %r" % read(calls))
    check(imports.count("import ") == 1 and disc.as_posix() in imports and (data / "content.new").as_posix() in imports,
          "the image's importer reads the chosen disc into <data>/content.new: %r" % imports)
    check((data / "content" / "game.pak").is_file() and not (data / "content.new").exists(),
          "the prepared game is <data>/content/game.pak, put in place whole")
    check("notify-send" in read(calls) and "few minutes" in read(calls), "the person is told it takes a while: %r" % read(calls))
    game = read(log)
    check(("out: --pak %s --saves %s" % ((data / "content" / "game.pak").as_posix(), (data / "saves").as_posix())) in game
          and "err: the log line" in game, "the game is given the prepared game and <data>/saves; both outputs are in the log: %r" % game)
    check(done.stdout == "" and done.stderr == "", "nothing goes to the outputs the desktop gives it")
    check(not (data / "nebula-message.txt").exists(), "a start that went well leaves no message file")
    check(not (data / "import.log").exists(), "an import that went well leaves no import.log (nebula-launch keeps none either)")

    # ---- A second start: nothing to prepare; the arguments reach the game; the run before is game.previous.log.
    done = run(appdir, home, "--import", "mod.luma", display=True, tools=tools)
    check(read(appdir / "imports.log").count("import ") == 1, "a second start prepares nothing")
    check("--import mod.luma" in read(log) and "out: --pak" in read(data / "logs" / "game.previous.log"),
          "--import <file> reaches the game, the run before is game.previous.log: %r" % read(log))
    run(appdir, home, "--import", display=True, tools=tools)
    check("--saves" in read(log) and "--import" not in read(log), "a bare --import (the menu with no file) is dropped: %r" % read(log))

    # ---- A start check, and the game starting itself again after an update: the arguments as given, nothing prepared.
    fresh = tmp / "share-fresh"
    done = run(appdir, fresh, "--start-check", "300", "--data", "d", terminal=True)
    check(done.returncode == 0 and done.stdout.strip().splitlines()[:1] == ["out: --start-check 300 --data d"],
          "a start check reaches the game as given: %r" % done.stdout)
    done = run(appdir, fresh, "--pak", "/x/game.pak", "--saves", "/x/saves", terminal=True)
    check(done.returncode == 0 and done.stdout.startswith("out: --pak /x/game.pak --saves /x/saves\n"),
          "a start naming its pak reaches the game as given: %r" % done.stdout)
    check(read(appdir / "imports.log").count("import ") == 1 and not (fresh / "Nebula" / "content").exists(),
          "and neither prepares the game")

    # ---- No disc image chosen: the words, 1, and no game.
    tools = tmp / "tools-closed"
    calls = stand_ins(tools, works=("zenity",))
    none_home = tmp / "share-none"
    done = run(appdir, none_home, display=True, tools=tools)
    shown = read(calls)
    check(done.returncode == 1, "no disc image chosen: the end is 1 (got %d)" % done.returncode)
    check("zenity --error" in shown and "disc image" in shown, "and the words ask for it in a window: %r" % shown)
    check(not (none_home / "Nebula" / "logs").exists(), "and the game was not started")
    done = run(appdir, none_home, terminal=True)
    check(done.returncode == 1 and "disc image" in done.stderr, "in a terminal with no answer: the words there: %r" % done.stderr)
    tools = tmp / "tools-none"
    stand_ins(tools)
    done = run(appdir, none_home, tools=tools)
    message = read(none_home / "Nebula" / "nebula-message.txt")
    check(done.returncode == 1 and "disc image" in message, "no terminal, no screen: the words in <data>/nebula-message.txt: %r" % message)

    # ---- An import that fails: nothing left of it, the words name its log.
    bad = tmp / "bad.iso"
    bad.write_bytes(b"not a disc")
    tools = tmp / "tools-bad"
    calls = stand_ins(tools, works=("zenity",), disc=bad.as_posix())
    bad_home = tmp / "share-bad"
    done = run(appdir, bad_home, display=True, tools=tools)
    shown = read(calls)
    check(done.returncode == 1 and "could not be read" in shown and "import.log" in shown,
          "a failed import ends with 1 and the words name import.log: %r" % shown)
    check(not (bad_home / "Nebula" / "content.new").exists() and not (bad_home / "Nebula" / "content").exists(),
          "a failed import leaves no game, whole or half")
    check("not a Super Mario Galaxy disc" in read(bad_home / "Nebula" / "import.log"), "import.log holds what the importer wrote")

    # ---- A damaged image: no program.
    broken = tmp / "broken"
    plant(broken)
    (broken / "nebula").unlink()
    done = run(broken, home, terminal=True)
    check(done.returncode == 1 and "damaged" in done.stderr, "an image with no program: the words, and 1: %r" % done.stderr)

    # ---- The game ends with an error: the words name the log. The system's terminate signal is no error.
    failing = tmp / "failing"
    plant(failing, exit_code=3)
    tools = tmp / "tools-error"
    calls = stand_ins(tools, works=("zenity",))
    done = run(failing, home, display=True, tools=tools)
    shown = read(calls)
    check(done.returncode == 3 and "zenity --error" in shown and "code 3" in shown and "game.log" in shown,
          "an error ends the game: its code, and the words name the log: %r" % shown)
    quiet = tmp / "quiet"
    plant(quiet, exit_code=143)
    tools = tmp / "tools-quiet"
    calls = stand_ins(tools, works=("zenity",))
    done = run(quiet, home, display=True, tools=tools)
    check(done.returncode == 143 and read(calls) == "", "the system's terminate signal ends it with no window: %r" % read(calls))

    # ---- An update: the prepared game is of another form than the image's importer writes.
    updated = tmp / "updated"
    plant(updated, store_version=61)
    up_home = tmp / "share-updated"
    up_data = up_home / "Nebula"
    tools = tmp / "tools-updated"
    calls = stand_ins(tools, works=("zenity",), disc=disc.as_posix())
    done = run(updated, up_home, display=True, tools=tools)
    source = read(up_data / "game-source.txt").splitlines()
    check(done.returncode == 0 and source[:1] and source[0].endswith("/galaxy.iso") and source[1:2] == ["4"],
          "a first start notes the disc image it prepared the game from, with its size: %r" % source)
    check((up_data / "content" / "game.pak").read_bytes()[8:12] == (61).to_bytes(4, "little"), "the prepared game is of form 61")
    (up_data / "content" / "game.pak").write_bytes(store(60))
    (tools / "calls.log").unlink()
    done = run(updated, up_home, display=True, tools=tools)
    check(done.returncode == 0 and read(updated / "imports.log").count("import ") == 2 and "--file-selection" not in read(calls) and
          (up_data / "content" / "game.pak").read_bytes()[8:12] == (61).to_bytes(4, "little") and "out: --pak" in read(up_data / "logs" / "game.log"),
          "a game of form 60 under an image of 61: prepared again from the noted disc image, with no question, then started: %r %r" % (
              read(calls), read(updated / "imports.log")))
    done = run(updated, up_home, display=True, tools=tools)
    check(read(updated / "imports.log").count("import ") == 2, "a game of the image's own form is left alone")

    # The noted disc image is gone (or another file of another size): the player is told why and asked.
    (up_data / "content" / "game.pak").write_bytes(store(60))
    moved = tmp / "moved.iso"
    moved.write_bytes(b"disc, larger")
    (up_data / "game-source.txt").write_text("%s\n4\n" % moved.as_posix(), encoding="utf-8")
    (tools / "calls.log").unlink()
    done = run(updated, up_home, display=True, tools=tools)
    shown = read(calls)
    check(done.returncode == 0 and "newer form" in shown and "--file-selection" in shown and
          read(updated / "imports.log").count("import ") == 3 and read(up_data / "game-source.txt").startswith("/") and read(up_data / "game-source.txt").splitlines()[0].endswith("/galaxy.iso"),
          "a noted disc image that is not as it was: told why, asked, prepared from the chosen one, which is noted: %r" % shown)
    # An image with no STORE_VERSION (one made before it) leaves any game alone.
    (up_data / "content" / "game.pak").write_bytes(store(60))
    (updated / "STORE_VERSION").unlink()
    run(updated, up_home, display=True, tools=tools)
    check(read(updated / "imports.log").count("import ") == 3, "an image without STORE_VERSION prepares nothing again")

    # ---- The game starting itself again after an update inside an AppImage: it hands back what this script gave it, with the
    # new image in place. That start checks the game files like any other, and passes --pak and --saves once.
    (updated / "STORE_VERSION").write_text("61\n", encoding="utf-8")
    (up_data / "content" / "game.pak").write_bytes(store(60))
    (up_data / "game-source.txt").write_text("%s\n4\n" % disc.as_posix(), encoding="utf-8")
    pak, saves = (up_data / "content" / "game.pak").as_posix(), (up_data / "saves").as_posix()
    before = read(up_data / "logs" / "game.previous.log")
    done = run(updated, up_home, "--pak", pak, "--saves", saves, "--started-again", "1", display=True, tools=tools)
    check(done.returncode == 0 and read(updated / "imports.log").count("import ") == 4 and
          (up_data / "content" / "game.pak").read_bytes()[8:12] == (61).to_bytes(4, "little"),
          "a restart after an update prepares a game of the old form again before it starts: %r %r" % (done.returncode, read(updated / "imports.log")))
    check(done.stdout.splitlines()[:1] == ["out: --pak %s --saves %s --started-again 1" % (pak, saves)] and
          read(up_data / "logs" / "game.previous.log") == before,
          "the restart names the game and the saves once, and writes where the start before it sent it: %r" % done.stdout)
    # A second restart, and a restart that names another game (a tool's): the first is checked, the second passed on.
    done = run(updated, up_home, "--pak", pak, "--saves", saves, "--started-again", "1", "--started-again", "2", display=True, tools=tools)
    check(done.stdout.splitlines()[:1] == ["out: --pak %s --saves %s --started-again 1 --started-again 2" % (pak, saves)],
          "a second restart: %r" % done.stdout)

if failures:
    print("linux_appimage_test.py: FAILED:\n  " + "\n  ".join(f for f in failures if f))
    sys.exit(1)
print("linux_appimage_test.py: pass")
