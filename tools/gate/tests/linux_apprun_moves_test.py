"""linux_apprun_moves_test.py: the AppImage's start script loses no prepared game, and gives its libraries to Nebula alone.

    python -X utf8 -I tools/gate/tests/linux_apprun_moves_test.py

installer/linux/AppRun runs in a planted image folder with stand-ins for the game, the importer and the desktop's tools.
  one_move_fails      the new game cannot be put in place: the game that was there is back, and the person is told
  ended_between       a start that ended between the two moves (content.old alone is there): the next one puts the game back and starts
                      it, with no import
  prepared_again      a game of an older form is prepared again, and no content.old is left
  the_image's_libraries  the game and the importer see the image's folder in LD_LIBRARY_PATH; zenity sees what the desktop had
The old script's two lines, planted back one at a time, are refused. Exit 0 when every case holds.
"""
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
SHARED = (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8").replace("\r\n", "\n")
SCRIPT = (TREE / "installer" / "linux" / "AppRun").read_text(encoding="utf-8").replace("\r\n", "\n")


def shell():
    for path in (r"C:\Program Files\Git\bin\bash.exe", "/bin/bash", "/usr/bin/bash"):
        if pathlib.Path(path).is_file():
            return path
    return shutil.which("bash")


def script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    os.chmod(path, 0o755)


def store(form, word):
    return b"NEBSTORE" + form.to_bytes(4, "little") + b"\0" * 4 + word


class Image:
    def __init__(self, root, text, move_fails=False, shared=SHARED):
        self.app, self.home, self.tools = root / "app", root / "share", root / "tools"
        self.data = self.home / "Nebula"
        self.seen = root / "seen.log"
        say = 'printf \'%%s %%s\\n\' %s "${LD_LIBRARY_PATH-none}" >> "' + self.seen.as_posix() + '"\n'
        script(self.app / "AppRun", text)
        script(self.app / "nebula", "#!/bin/sh\n" + say % "game")
        script(self.app / "nebula-game.sh", shared)
        script(self.app / "nebula-import", "#!/bin/sh\n" + say % "import" + 'mkdir -p "$4" && cp "' +
               (root / "new.pak").as_posix() + '" "$4/game.pak"\n')
        (root / "new.pak").write_bytes(store(61, b"new"))
        (self.app / "STORE_VERSION").write_text("61\n", encoding="utf-8")
        self.disc = root / "galaxy.iso"
        self.disc.write_bytes(b"disc")
        script(self.tools / "zenity", "#!/bin/sh\n" + say % "zenity" + 'case $1 in --file-selection) printf %s "' + self.disc.as_posix() + '" ;; esac\n')
        for name in ("kdialog", "notify-send", "xmessage"):
            script(self.tools / name, "#!/bin/sh\nexit 5\n")
        if move_fails:
            # mv as the system has it, but the new game's move into its place fails.
            script(self.tools / "mv", '#!/bin/sh\ncase $1 in *content.new) exit 1 ;; esac\nexec /usr/bin/mv "$@"\n')

    def game(self, folder, form, word):
        (self.data / folder).mkdir(parents=True)
        (self.data / folder / "game.pak").write_bytes(store(form, word))

    def run(self):
        env = {k: v for k, v in os.environ.items() if k not in ("APPDIR", "WAYLAND_DISPLAY", "NEBULA_TERMINAL")}
        env.update(APPDIR=self.app.as_posix(), XDG_DATA_HOME=self.home.as_posix(), DISPLAY=":9", LD_LIBRARY_PATH="/desktop")
        inner = 'export PATH="$(cd "$1" && pwd):/usr/bin:/bin:$PATH"; shift; exec sh "$@"'
        done = subprocess.run([shell(), "-c", inner, "run", self.tools.as_posix(), (self.app / "AppRun").as_posix()], env=env,
                              stdin=subprocess.DEVNULL, capture_output=True, text=True, timeout=120)
        return done.returncode

    def word(self, folder="content"):
        path = self.data / folder / "game.pak"
        return path.read_bytes()[16:] if path.is_file() else None

    def saw(self, who):
        lines = self.seen.read_text(encoding="utf-8").splitlines() if self.seen.is_file() else []
        return [line.split(" ", 1)[1] for line in lines if line.startswith(who + " ")]


def cases(text, shared=SHARED):
    """The cases that do not hold for the script `text` and its shared part."""
    wrong = []
    with tempfile.TemporaryDirectory() as tmp:
        tmp = pathlib.Path(tmp)
        i = Image(tmp / "a", text, move_fails=True, shared=shared)
        i.game("content", 60, b"old")
        code = i.run()
        if code != 1 or i.word() != b"old" or i.saw("game"):
            wrong.append("one_move_fails: exit %s, the game there is %r" % (code, i.word()))
        i = Image(tmp / "b", text, shared=shared)
        i.game("content.old", 61, b"old")
        code = i.run()
        if code != 0 or i.word() != b"old" or i.saw("import") or not i.saw("game"):
            wrong.append("ended_between: exit %s, the game there is %r, %d imports" % (code, i.word(), len(i.saw("import"))))
        i = Image(tmp / "c", text, shared=shared)
        i.game("content", 60, b"old")
        code = i.run()
        if code != 0 or i.word() != b"new" or (i.data / "content.old").exists():
            wrong.append("prepared_again: exit %s, the game there is %r" % (code, i.word()))
        app = i.app.as_posix()
        own = [seen.startswith(app) and "/desktop" in seen for who in ("game", "import") for seen in i.saw(who)]
        if len(own) != 2 or not all(own) or not i.saw("zenity") or any(seen != "/desktop" for seen in i.saw("zenity")):
            wrong.append("the_image's_libraries: game %s, import %s, zenity %s" % (i.saw("game"), i.saw("import"), i.saw("zenity")))
    return wrong


def planted(old, new, shared=True):
    """(AppRun, its shared part) with one fault planted."""
    if (SHARED if shared else SCRIPT).count(old) != 1:
        sys.exit("linux_apprun_moves_test.py: FAILED: the planted fault's place is not in the script: %r" % old)
    return (SCRIPT, SHARED.replace(old, new)) if shared else (SCRIPT.replace(old, new), SHARED)


FAULTS = (
    ("the old game removed before the move", planted('mv "$1/content" "$1/content.old" || return', 'rm -rf "$1/content" || return'), "one_move_fails"),
    ("content.old never put back", planted('    game_clear "$1/content" && mv "$1/content.old" "$1/content"\n}', "    true\n}"), "ended_between"),
    ("the libraries given to every program", planted("libraries=$appdir", "export LD_LIBRARY_PATH=$appdir; libraries=$appdir", shared=False), "the_image's_libraries"),
)

failures = cases(SCRIPT)
for what, text, name in FAULTS:
    if not any(line.startswith(name) for line in cases(*text)):
        failures.append("not refused: %s" % what)
if failures:
    print("linux_apprun_moves_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("linux_apprun_moves_test.py: pass (4 cases, %d planted faults refused)" % len(FAULTS))
