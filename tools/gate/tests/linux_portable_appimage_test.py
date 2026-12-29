"""linux_portable_appimage_test.py: what lies beside the AppImage makes its data portable, by one rule for every start.

    python -X utf8 -I tools/gate/tests/linux_portable_appimage_test.py

installer/linux/AppRun runs, under every shell this system has of dash, bash and sh, in a planted image folder with stand-ins for the
game and the importer. $APPIMAGE names a planted image file in a folder of its own, with a space in its name.
  usual          nothing beside it (or only files named like the folders): ${XDG_DATA_HOME:-~/.local/share}/Nebula, and the game's
                 arguments are exactly those of 2.0.0
  data_folder    <name>.data: the game, the saves, the log and the settings (--data) are in it, and nothing is written in the home folder
  portable_txt   portable.txt: the same in the folder data beside it
  home_folder    <name>.home: the same in .local/share/Nebula in it, with $XDG_DATA_HOME set too
  unpacked       an unpacked image with portable.txt in its own folder: data in it, where the game itself looks
  order          all three: <name>.data; portable.txt and <name>.home: portable.txt
  once           a second start prepares nothing, and a game of 2.0.0's form is not prepared again
  started_again  the game's own restart, which hands back the folders, names each once and keeps them
  named          a start that names its own --data keeps it; a start check and another pak get the portable folder's settings
  not_writable   a folder that cannot be written is said, with its name and the marker's, and the usual folder is left alone
  updated        the image replaced under its own name (update_install_linux.cpp): the same folder
  launcher       RECOMPLAUNCHER_DATA wins over portable.txt, and --prepare imports the disc it is given: progress, no window, once per disc, a wrong disc named
Planted faults are refused. Exit 0 when every case holds.
"""
import concurrent.futures
import os
import pathlib
import shutil
import subprocess
import sys
import tempfile

TREE = pathlib.Path(__file__).resolve().parents[3]
SCRIPT = (TREE / "installer" / "linux" / "AppRun").read_text(encoding="utf-8").replace("\r\n", "\n")
SHARED = (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8").replace("\r\n", "\n")
# 2.0.0's game.pak is of this form, and so is this version's: its players import nothing again.
FORM = next(int(line.split()[-1]) for line in (TREE / "runtime" / "include" / "galaxy" / "store_version.inc").read_text(
    encoding="utf-8").splitlines() if line.strip() and not line.lstrip().startswith("//"))


def shells():
    found = {}
    for name in ("dash", "bash", "sh"):
        for path in (r"C:\Program Files\Git\usr\bin\%s.exe" % name, "/bin/" + name, "/usr/bin/" + name):
            if pathlib.Path(path).is_file():
                found.setdefault(name, path)
    return found


def script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    os.chmod(path, 0o755)


class Image:
    """An image, the folder it lies in and a home folder; `text` is its AppRun."""

    def __init__(self, root, shell, text):
        self.shell, self.root = shell, root
        self.app, self.beside, self.home = root / "mount", root / "my games", root / "home"
        self.image = self.beside / "Nebula-Linux-x86_64.AppImage"
        self.beside.mkdir(parents=True)
        self.home.mkdir()
        self.image.write_bytes(b"image")
        script(self.app / "AppRun", text)
        script(self.app / "nebula-game.sh", SHARED)
        script(self.app / "nebula", "#!/bin/sh\nfor a in \"$@\"; do printf '%s\\n' \"$a\"; done > \"" + (root / "given.txt").as_posix() + '"\necho a line\n')
        script(self.app / "nebula-import", '#!/bin/sh\ncase $1:$2 in\n'
               'identify:*wrong.iso) printf %s \'{"supported":false,"message":"This is \\"Another Game\\"."}\'; exit 2 ;;\nidentify:*) echo "{}"; exit 0 ;;\n'
               'import:*broken.iso) echo "Error: a bad block" >&2; exit 1 ;;\nesac\necho PROGRESS 1 4\n[ ! -f "' + (root / "slow").as_posix() + '" ] || sleep 2\necho import >> "' +
               (root / "imports.txt").as_posix() + '"\nmkdir -p "$4" && cp "' + (root / "new.pak").as_posix() + '" "$4/game.pak" && printf new > "$4/game.pak.rahash"\n')
        (root / "new.pak").write_bytes(b"NBSTORE\0" + FORM.to_bytes(4, "little") + b"\0" * 4)
        (self.app / "STORE_VERSION").write_text("%d\n" % FORM, encoding="utf-8")
        (root / "galaxy.iso").write_bytes(b"disc")
        script(root / "tools" / "zenity", '#!/bin/sh\ncase $1 in --file-selection) printf %%s "%s" ;; *) printf \'%%s\\n\' "$*" >> "%s" ;; esac\n' % (
            (root / "galaxy.iso").as_posix(), (root / "said.txt").as_posix()))
        script(root / "tools" / "notify-send", "#!/bin/sh\n")  # never the desktop's own: without one it waits for minutes

    def run(self, *arguments, image=True, xdg=None, launcher=None):
        env = {k: v for k, v in os.environ.items() if k not in ("APPIMAGE", "XDG_DATA_HOME", "WAYLAND_DISPLAY", "NEBULA_TERMINAL",
                                                                "RECOMPLAUNCHER_DATA")}
        env.update(launcher or {})
        env.update(APPDIR=self.app.as_posix(), HOME=self.home.as_posix(), DISPLAY=":9")
        if image:
            env["APPIMAGE"] = self.image.as_posix()
        if xdg:
            env["XDG_DATA_HOME"] = xdg.as_posix()
        env["PATH"] = str(self.root / "tools") + os.pathsep + (r"C:\Program Files\Git\usr\bin" + os.pathsep if os.name == "nt" else "") + env["PATH"]
        for name in ("given.txt", "said.txt"):
            (self.root / name).unlink(missing_ok=True)
        done = subprocess.run([self.shell, (self.app / "AppRun").as_posix(), *arguments], env=env, stdin=subprocess.DEVNULL,
                              capture_output=True, text=True, timeout=120)
        self.out, self.err = done.stdout, done.stderr
        return done.returncode

    def read(self, name):
        path = self.root / name
        return path.read_text(encoding="utf-8") if path.is_file() else ""

    def given(self):
        # Git Bash writes the machine's temporary folder, in $HOME, as /tmp: the gate gives this test another below it.
        there, mark = self.root.parent.resolve(), "/%s/" % self.root.parent.name
        return [there.as_posix() + "/" + line.split(mark, 1)[1] if line.startswith("/tmp/") and mark in line else line
                for line in self.read("given.txt").splitlines()]

    def imports(self):
        return self.read("imports.txt").count("import")

    def written(self, folder):
        return sorted(p.relative_to(folder).as_posix() for p in folder.rglob("*") if p.is_file()) if folder.is_dir() else []


def folders(data):
    return ["--pak", (data / "content/game.pak").as_posix(), "--saves", (data / "saves").as_posix()]


def cases(shell, text):
    """The cases that do not hold for the script `text` under `shell`."""
    wrong = []

    def check(case, ok, *what):
        if not ok and not any(line.startswith(case) for line in wrong):
            wrong.append(case + ": " + " ".join(repr(w) for w in what))

    with tempfile.TemporaryDirectory(prefix="portable-") as tmp:
        tmp = pathlib.Path(tmp).resolve()
        count = iter(range(99))

        def new():
            return Image(tmp / str(next(count)), shell, text)

        def lies_in(case, i, data, *arguments, portable=True, **how):
            code = i.run(*arguments, **how)
            want = folders(data) + (["--data", data.as_posix()] if portable else []) + list(arguments)
            check(case, code == 0 and i.given() == want, code, i.given(), want, i.read("said.txt"))
            check(case, {"content/game.pak", "game-source.txt", "logs/game.log"} <= set(i.written(data)), i.written(data))
            if portable:
                check(case, not i.written(i.home), "written in the home folder", i.written(i.home))

        i = new()
        lies_in("usual", i, i.home / ".local/share/Nebula", "--import", "a mod.luma", portable=False)
        i = new()
        lies_in("usual", i, i.root / "xdg/Nebula", portable=False, xdg=i.root / "xdg")
        i = new()
        for name in (".data", ".home"):
            pathlib.Path(str(i.image) + name).write_text("a file", encoding="utf-8")
        (i.beside / "portable.txt").mkdir()
        lies_in("usual", i, i.home / ".local/share/Nebula", portable=False)

        i = new()
        data = pathlib.Path(str(i.image) + ".data")
        data.mkdir()
        lies_in("data_folder", i, data, "--import", "a mod.luma")
        check("data_folder", ".write-test" not in i.written(data), i.written(data))
        i.run()
        check("once", i.imports() == 1, i.imports())
        i.run("--import")
        check("data_folder", "--import" not in i.given(), "a bare --import", i.given())
        again = folders(data) + ["--data", data.as_posix(), "--started-again", "1"]
        i.run(*again)
        check("started_again", i.given() == again and i.imports() == 1, i.given())
        i.run(*again, "--started-again", "2")
        check("started_again", i.given() == again + ["--started-again", "2"], i.given())
        own = (i.root / "own").as_posix()
        i.run("--data", own)
        check("named", i.given() == folders(data) + ["--data", own], i.given())
        i.run("--start-check", "300")
        check("named", i.given() == ["--data", data.as_posix(), "--start-check", "300"], i.given())
        i.run("--start-check", "300", "--data", own)
        check("named", i.given() == ["--start-check", "300", "--data", own], i.given())
        i.run("--pak", "/other/game.pak", "--started-again", "1")
        check("named", i.given() == ["--pak", "/other/game.pak", "--started-again", "1"], i.given())
        # The update: the new image is renamed over the old one, which stays as <name>.previous.
        i.image.rename(str(i.image) + ".previous")
        i.image.write_bytes(b"newer image")
        i.run()
        check("updated", i.given() == folders(data) + ["--data", data.as_posix()] and i.imports() == 1, i.given(), i.imports())
        # A game of an older form is prepared again: the new hash takes the old one's place and no old folder stays.
        (data / "content/game.pak").write_bytes(b"NBSTORE\0" + (FORM - 1).to_bytes(4, "little") + b"\0" * 4)
        (data / "content/game.pak.rahash").write_text("old", encoding="utf-8")
        i.run()
        aside = sorted(p.name for p in data.glob("content.*"))
        check("updated", i.imports() == 2 and (data / "content/game.pak.rahash").read_text() == "new" and not aside, i.imports(), aside)

        i = new()
        (i.beside / "portable.txt").write_text("", encoding="utf-8")
        lies_in("portable_txt", i, i.beside / "data")
        pathlib.Path(str(i.image) + ".home").mkdir()
        i.run()
        check("order", i.given()[1:2] == [(i.beside / "data/content/game.pak").as_posix()], "before .home", i.given())
        data.mkdir(exist_ok=True)
        pathlib.Path(str(i.image) + ".data").mkdir()
        i.run()
        check("order", i.given()[1:2] == [str(i.image).replace("\\", "/") + ".data/content/game.pak"], ".data first", i.given())

        i = new()
        (i.beside / "portable.txt").write_text("", encoding="utf-8")
        data = i.root / "library" / "recompdata"
        (i.root / "picked.iso").write_bytes(b"disc")
        (i.root / "slow").write_text("", encoding="utf-8")
        given = {"RECOMPLAUNCHER_DATA": data.as_posix()}
        disc = (i.root / "picked.iso").as_posix()
        pak = (data / "content/game.pak").as_posix()

        def step(where, picked, **how):
            code = where.run("--prepare", "--game", picked, "--data", data.as_posix(), "--pak", pak, **how)
            return code, where.out.splitlines(), where.read("said.txt")

        code, out, said = step(i, disc, launcher=given)
        source = data / "game-source.txt"
        check("launcher", code == 0 and out[:1] == ["progress 0 Checking the disc image"] and out[-1:] == ["progress 1 The game is ready"] and not said,
              code, out, said, i.err)
        check("launcher", i.imports() == 1 and not i.given() and source.is_file() and "picked.iso" in source.read_text(encoding="utf-8"), i.written(data))
        check("progress", any(line.startswith("progress 0.") and "Preparing the game files" in line for line in out), out)
        code, out, said = step(i, disc, launcher=given)
        check("again", code == 0 and i.imports() == 1 and out == ["progress 1 The game is already prepared"], code, out, i.imports())
        code = i.run("--data", data.as_posix(), "--pak", pak, launcher=given)
        check("launcher", code == 0 and i.given() == folders(data) + ["--data", data.as_posix()] and i.imports() == 1 and not i.read("said.txt"), code, i.given())
        (i.root / "other.iso").write_bytes(b"another disc")
        code, out, said = step(i, (i.root / "other.iso").as_posix(), launcher=given)
        check("again", code == 0 and i.imports() == 2, code, out, i.imports())
        code, out, said = step(i, (i.root / "wrong.iso").as_posix(), launcher=given)
        check("wrong_disc", code == 1 and out[-1:] == ["wrong-input game There is no disc image or folder at %s." % (i.root / "wrong.iso").as_posix()] and not said, code, out)
        (i.root / "wrong.iso").write_bytes(b"wrong")
        code, out, said = step(i, (i.root / "wrong.iso").as_posix(), launcher=given)
        check("wrong_disc", code == 1 and out[-1:] == ['wrong-input game This is "Another Game".'] and i.imports() == 2 and not said, code, out, said)
        (i.root / "broken.iso").write_bytes(b"broken")
        code, out, said = step(i, (i.root / "broken.iso").as_posix(), launcher=given)
        check("wrong_disc", code == 1 and "The disc image could not be read" in i.err and not said and (data / "content/game.pak").is_file(), code, out, i.err)

        i = new()
        home = pathlib.Path(str(i.image) + ".home")
        home.mkdir()
        lies_in("home_folder", i, home / ".local/share/Nebula", xdg=i.root / "xdg")

        i = new()
        (i.app / "portable.txt").write_text("", encoding="utf-8")
        lies_in("unpacked", i, i.app / "data", image=False)

        # No folder can be made in a file's place: refused for every user, root too.
        i = new()
        (i.beside / "portable.txt").write_text("", encoding="utf-8")
        (i.beside / "data").write_text("a file", encoding="utf-8")
        code, said = i.run(), i.read("said.txt")
        check("not_writable", code == 1 and not i.given() and "cannot write" in said and "my games/data" in said and "portable.txt" in said and
              not i.written(i.home), code, said, i.written(i.home))
        if os.name != "nt" and os.geteuid() != 0:
            i = new()
            data = pathlib.Path(str(i.image) + ".data")
            data.mkdir()
            data.chmod(0o555)
            code, said = i.run(), i.read("said.txt")
            data.chmod(0o755)
            check("not_writable", code == 1 and not i.given() and "cannot write" in said and ".AppImage.data" in said and not i.written(i.home), code, said)
    return wrong


def planted(old, new):
    if SCRIPT.count(old) != 1:
        sys.exit("linux_portable_appimage_test.py: FAILED: the planted fault's place is not in the script: %r" % old)
    return SCRIPT.replace(old, new)


FAULTS = (
    ("the game is not told the folder", planted('|| [ "$named" = 1 ] || set -- --data "$data" "$@"\n# Started', '|| true\n# Started'), "data_folder"),
    ("the home folder follows XDG_DATA_HOME", planted("data=$marker/.local/share/Nebula", "data=${XDG_DATA_HOME:-$marker/.local/share}/Nebula"), "home_folder"),
    ("the usual start names --data too", planted('[ -z "$marker" ] || [ "$named" = 1 ] || set -- --data "$data" "$@"\n# Started', 'set -- --data "$data" "$@"\n# Started'), "usual"),
    ("a restart keeps the --data it was given", planted('{ [ -n "$marker" ] && [ "$argument" = --data ] && [ "$1" = "$data" ]; }', "false"), "started_again"),
    ("a folder that cannot be written goes unsaid", planted('if [ -n "$marker" ] && ! (', 'if false && ! ('), "not_writable"),
    ("portable.txt before the folder of the image's name", planted('if [ -n "$image" ] && [ -d "$image.data" ]; then', 'if [ -n "$image" ] && [ ! -f "$(dirname "$image")/portable.txt" ] && [ -d "$image.data" ]; then'), "order"),
    ("the launcher's folder is not taken", planted('launcher=${RECOMPLAUNCHER_DATA:-}', 'launcher='), "launcher"),
    ("the setup step says nothing on the way", planted('while sleep 1; do', 'while false; do'), "progress"),
    ("the setup step imports the same disc again", planted('= "$(game_path "$picked")" ]', '= "" ]'), "again"),
    ("a wrong disc is not named to the launcher", planted("printf 'wrong-input game %s\\n' \"${why", "printf '%s\\n' \"${why"), "wrong_disc"),
)

failures = []
found = shells()
fault_shell = found.get("dash") or next(iter(found.values()), None)
with concurrent.futures.ThreadPoolExecutor(6) as pool:  # each in a folder of its own
    right = {name: pool.submit(cases, path, SCRIPT) for name, path in found.items()}
    refused = [(what, case, pool.submit(cases, fault_shell, text)) for what, text, case in FAULTS if found]
for name, run in right.items():
    failures += ["%s: %s" % (name, line) for line in run.result()]
if not found:
    failures.append("no shell to run the script with")
for what, case, run in refused:
    if not any(line.startswith(case) for line in run.result()):
        failures.append("not refused: %s" % what)
if failures:
    print("linux_portable_appimage_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("linux_portable_appimage_test.py: pass (15 cases under %s, %d planted faults refused)" % (", ".join(found), len(FAULTS)))
