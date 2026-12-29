"""linux_install_test.py: the Linux package's install.sh answers on every route and never ends without a word.

python -X utf8 -I tools/gate/tests/linux_install_test.py

A package is planted as installer/package-linux.sh lays it out (install.sh and README.txt at the top, files/ and support/ below; the
program and the importer are shell scripts that stand in for the real ones). install.sh is run by sh with no terminal (stdin is
nothing; NEBULA_TERMINAL=1 stands for a terminal), with stand-ins of the dialog tools first on the PATH that record how they are
called, and the game's folder is a planted one. The cases:
  - no terminal, no screen: the answer is in nebula-message.txt beside install.sh, for a success and for each way to fail;
  - no terminal, a screen and zenity: it asks for the disc image through zenity (--file-selection), installs, and answers in a
    window; a cancelled chooser ends it with a word;
  - a terminal: the answer is printed;
  - the installed folder starts (nebula-launch from support/ lies in the install folder) and a package missing its support folder
    says so;
  - portable goes only into an empty folder, and the player's own files there stay through an update and uninstall.sh --all;
  - the ray tracing denoiser comes from a server on 127.0.0.1 in the release's place: whole beside the saves, or not at all and
    said, and Nebula is installed either way;
  - an older download over a newer Nebula is refused without --allow-older; every update keeps a copy of the saves, three of them.
Exit 0 when every case holds.
"""
import hashlib
import http.server
import io
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import threading
import zipfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
LINUX = TREE / "installer" / "linux"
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


def plant(root, *names):
    """A file of the player's at each of `names` under `root`."""
    for name in names:
        (root / name).parent.mkdir(parents=True, exist_ok=True)
        (root / name).write_text("mine", encoding="utf-8")


def tree(root):
    return {str(p.relative_to(root)): p.read_bytes() for p in root.rglob("*") if p.is_file()}


# The package's name for this computer's processor family (install.sh's uname -m mapping).
MACHINE = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())


def plant_package(top, support=True):
    write_script(top / "install.sh", (LINUX / "install.sh").read_text(encoding="utf-8"))
    (top / "README.txt").write_text("START HERE\n", encoding="utf-8")
    write_script(top / "files" / "nebula", '#!/bin/sh\necho "game: $*"\n')
    # The importer writes the game as the real one does: <output>/game.pak.
    write_script(top / "files" / "nebula-game.sh", (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8"))
    write_script(top / "files" / "nebula-import",
                 '#!/bin/sh\n[ "$1" = room ] && { echo 1; exit 0; }\n[ "$1" = import ] || exit 9\n[ -e "$2" ] || exit 8\nmkdir -p "$4" && printf pak > "$4/game.pak" && printf hash > "$4/game.pak.rahash"\n')
    if support:
        write_script(top / "support" / "nebula-launch", (LINUX / "nebula-launch").read_text(encoding="utf-8"))
        write_script(top / "support" / "uninstall.sh", (LINUX / "uninstall.sh").read_text(encoding="utf-8"))
        (top / "support" / "VERSION").write_text("2.0.0-beta.1\n", encoding="utf-8")
        (top / "support" / "ARCH").write_text(MACHINE, encoding="utf-8")
        (top / "support" / "dev.nebula.galaxy.desktop").write_text("[Desktop Entry]\nExec=nebula-launch\n", encoding="utf-8")
        (top / "support" / "dev.nebula.galaxy.png").write_bytes(b"png")


def plant_strict_importer(top):
    """The importer as the re-import cases need it: it writes the disc's name as the game and as its RetroAchievements hash (none
    for a disc named nohash.iso), into an output that is not there (it refuses one that is, lib.rs write_content); a disc named bad.iso fails half way: the output half written, then removed, as
    the real one does."""
    write_script(top / "files" / "nebula-import",
                 '#!/bin/sh\n[ "$1" = room ] && { echo 1; exit 0; }\n[ "$1" = import ] || exit 9\n[ -e "$2" ] || exit 8\n[ -e "$4" ] && exit 7\n'
                 'mkdir -p "$4" && printf "%s" "$(basename "$2")" > "$4/game.pak"\n'
                 'case $2 in *nohash.iso) ;; *) printf "%s" "$(basename "$2")" > "$4/game.pak.rahash" ;; esac\n'
                 'case $2 in *bad.iso) rm -rf "$4"; exit 3 ;; esac\n')


def plant_arch(top, arch):
    """The package made for `arch`: its support/ARCH."""
    (top / "support" / "ARCH").write_text(arch, encoding="utf-8")


class Release:
    """The denoiser's archive on 127.0.0.1, and the package's support/denoiser that names it."""
    FILES = (("libnebula_nrd.so", b"library" * 40000), ("NRD-LICENSE.txt", b"NVIDIA's terms"), ("NOTICE-NVIDIA.txt", b"the notice"))

    def __init__(self):
        made = io.BytesIO()
        with zipfile.ZipFile(made, "w", zipfile.ZIP_DEFLATED) as archive:
            for name, data in self.FILES:
                archive.writestr(name, data)
        self.whole = self.bytes = made.getvalue()
        self.asked = 0
        release = self

        class Answer(http.server.BaseHTTPRequestHandler):
            def do_GET(self):
                release.asked += 1
                self.send_response(200 if release.bytes else 404)
                self.send_header("Content-Length", str(len(release.bytes)))
                self.end_headers()
                self.wfile.write(release.bytes)

            def log_message(self, *_):
                pass

        self.server = http.server.ThreadingHTTPServer(("127.0.0.1", 0), Answer)
        threading.Thread(target=self.server.serve_forever, daemon=True).start()

    def stop(self):
        self.server.shutdown()
        self.server.server_close()

    def name_in(self, top):
        rows = [("http://127.0.0.1:%d/nebula-nrd-linux64.zip" % self.server.server_address[1], self.whole)] + list(self.FILES)
        (top / "support" / "denoiser").write_text("".join("%s %s %d\n" % (name, hashlib.sha256(data).hexdigest(), len(data)) for name, data in rows),
                                                  encoding="utf-8", newline="\n")

    def holds(self, saved):
        """The whole plug-in under `saved`, some of it (False), or nothing (None)."""
        folder = saved / "plugins" / "nrd"
        if not folder.exists():
            return None
        return {p.name: p.read_bytes() for p in folder.iterdir()} == dict(self.FILES)


def stand_ins(folder, chosen_disc=None, names=("zenity", "kdialog", "notify-send", "xmessage"), works=("zenity",)):
    """Stand-ins that record their calls in <folder>/calls.log. zenity, when it works, answers a file chooser with `chosen_disc` (none:
    the chooser is cancelled); the others in `works` show a window; those not in `works` fail as with no display (exit 5)."""
    calls = (folder / "calls.log").as_posix()
    for name in names:
        lines = ['#!/bin/sh', 'printf \'%%s %%s\\n\' "%s" "$*" >> "%s"' % (name, calls)]
        if name not in works:
            lines.append("exit 5")
        elif name == "zenity":
            lines.append('for a in "$@"; do [ "$a" = --file-selection ] && {')
            lines.append('    if [ -n "%s" ]; then printf \'%%s\\n\' "%s"; exit 0; else exit 1; fi; }; done' % (chosen_disc or "", chosen_disc or ""))
            lines.append("exit 0")
        else:
            lines.append("exit 0")
        write_script(folder / name, "\n".join(lines) + "\n")
    return folder / "calls.log"


def run(top, *args, terminal=False, display=False, tools=None, xdg):
    env = dict(os.environ)
    for name in ("DISPLAY", "WAYLAND_DISPLAY", "NEBULA_TERMINAL"):
        env.pop(name, None)
    if terminal:
        env["NEBULA_TERMINAL"] = "1"
    if display:
        env["DISPLAY"] = ":99"
    if tools is not None:
        env["PATH"] = str(tools) + os.pathsep + env.get("PATH", "")
    env["HOME"] = (xdg.parent / "home").as_posix()
    env["XDG_DATA_HOME"] = xdg.as_posix()
    (xdg.parent / "home").mkdir(exist_ok=True)
    return subprocess.run([bash(), str(top / "install.sh"), *args], capture_output=True, text=True, stdin=subprocess.DEVNULL, env=env,
                          cwd=str(top))


check(bash() is not None and (LINUX / "install.sh").is_file(), "install.sh and a shell are there")
with tempfile.TemporaryDirectory(prefix="linux-install-") as folder:
    tmp = pathlib.Path(folder)
    disc = tmp / "game.iso"
    disc.write_bytes(b"disc")

    def fresh(name, **options):
        top = tmp / name / "Nebula-2.0.0-beta.1-linux-x64"
        plant_package(top, **options)
        return top, tmp / name / "data"

    # No terminal, no screen, no disc image: the words are in the file.
    top, xdg = fresh("a")
    done = run(top, xdg=xdg)
    message = read(top / "nebula-message.txt")
    check(done.returncode == 1 and "was not installed" in message and "--disc" in message,
          "no terminal, no screen, no disc: the end is 1 and nebula-message.txt says why: %r %r" % (done.returncode, message))
    check(not (xdg / "Nebula" / "current.json").exists(), "nothing is installed then")

    # No terminal, no screen, the disc given: it installs and the file says so.
    top, xdg = fresh("b")
    done = run(top, "--disc", str(disc), xdg=xdg)
    message = read(top / "nebula-message.txt")
    check(done.returncode == 0 and "is installed" in message and "nebula-launch" in message,
          "no terminal, no screen, --disc: installed, and the file says it: %r %r" % (done.returncode, message))
    root = xdg / "Nebula"
    check((root / "current.json").is_file() and (root / "content" / "game.pak").is_file() and (root / "nebula-launch").is_file() and
          (root / "uninstall.sh").is_file() and (root / "versions" / "2.0.0-beta.1" / "nebula").is_file() and
          (xdg / "applications" / "dev.nebula.galaxy.desktop").is_file(),
          "the install folder holds the program, the game, nebula-launch, uninstall.sh and the menu entry")
    check('Exec="' in read(xdg / "applications" / "dev.nebula.galaxy.desktop"), "the menu entry names the installed nebula-launch")
    # The installed layout starts: nebula-launch from support/ lies in the install folder.
    launched = subprocess.run([bash(), str(root / "nebula-launch")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                              env={**os.environ, "HOME": str(xdg.parent / "home")})
    check(launched.returncode == 0 and "game: --pak" in read(root / "logs" / "game.log"),
          "the installed folder starts the game and keeps its log: %r %r" % (launched.returncode, read(root / "logs" / "game.log")))

    # A terminal: the words are printed, no file.
    top, xdg = fresh("c")
    done = run(top, "--disc", str(disc), terminal=True, xdg=xdg)
    check(done.returncode == 0 and "is installed" in done.stdout and not (top / "nebula-message.txt").exists(),
          "a terminal: the answer is printed, no file: %r %r %r" % (done.returncode, done.stdout, done.stderr))

    # Portable.
    top, xdg = fresh("d")
    portable = xdg.parent / "portable"
    done = run(top, "--disc", str(disc), "--portable", str(portable), xdg=xdg)
    check(done.returncode == 0 and (portable / "portable.txt").is_file() and "Portable Nebula" in read(top / "nebula-message.txt"),
          "portable: installed, and the file says so: %r" % read(top / "nebula-message.txt"))
    # Its whole life (GitHub 20, 100): played, moved to another folder, played, updated there, removed; nothing outside its folder.
    def play(where):
        return subprocess.run([bash(), str(where / "nebula-launch")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                              env={**os.environ, "HOME": (xdg.parent / "home").as_posix(), "XDG_DATA_HOME": xdg.as_posix()})
    played = play(portable)
    (portable / "data" / "saves").mkdir(parents=True, exist_ok=True)
    (portable / "data" / "saves" / "GameData.bin").write_bytes(b"one star")
    (portable / "my notes.txt").write_text("mine", encoding="utf-8")
    moved = xdg.parent / "another drive" / "Nebula"
    moved.parent.mkdir()
    portable.rename(moved)
    again = play(moved)
    logs = [read(p) for p in moved.rglob("game.log")]
    check(played.returncode == 0 and again.returncode == 0 and any(("/%s/content/" % moved.relative_to(tmp).as_posix()) in log for log in logs) and
          not any(("/%s/" % portable.relative_to(tmp).as_posix()) in log for log in logs),
          "portable: it starts from the folder it was moved to, with that folder's game: %r %r %r" % (played.returncode, again.returncode, logs))
    (top / "support" / "VERSION").write_text("2.0.1\n", encoding="utf-8")
    done = run(top, "--portable", str(moved), xdg=xdg)
    check(done.returncode == 0 and '2.0.1' in read(moved / "current.json") and (moved / "versions" / "2.0.1" / "nebula").is_file() and
          read(moved / "content" / "game.pak") == "pak" and play(moved).returncode == 0,
          "portable: updated where it was moved to, the game kept, no disc asked: %r %r" % (done.returncode, read(top / "nebula-message.txt")))
    check(read(moved / "data" / "saves" / "GameData.bin") == "one star", "portable: the saves are as they were after the move and the update")
    gone = subprocess.run([bash(), str(moved / "uninstall.sh")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env={**os.environ, "HOME": (xdg.parent / "home").as_posix(), "XDG_DATA_HOME": xdg.as_posix(), "NEBULA_TERMINAL": "1"})
    check(gone.returncode == 0 and not (moved / "versions").exists() and not (moved / "nebula-launch").exists() and
          read(moved / "data" / "saves" / "GameData.bin") == "one star" and read(moved / "my notes.txt") == "mine",
          "portable: removed, the saves and the player's own file kept: %r" % gone.stdout)
    check(not xdg.exists() and [p.name for p in (xdg.parent / "home").iterdir()] == [], "portable: nothing was written outside its folder: %r" % (
        [str(p) for p in xdg.parent.rglob("*") if moved not in p.parents][:8],))

    # Portable into a folder that is in use: refused, and everything there is as it was.
    top, xdg = fresh("p")
    used = xdg.parent / "used"
    plant(used, "versions/mine.txt", "saves/slot.txt", "data/notes.txt", "content/list.txt")
    before = tree(used)
    done = run(top, "--disc", str(disc), "--portable", str(used), xdg=xdg)
    check(done.returncode == 1 and "is not empty" in read(top / "nebula-message.txt") and tree(used) == before,
          "portable into a folder in use is refused and nothing there changes: %r %r" % (done.returncode, sorted(tree(used))))

    # What the player puts into a portable folder stays, through an update and through removing Nebula with all its data.
    top, xdg = fresh("q")
    own = xdg.parent / "own"
    run(top, "--disc", str(disc), "--portable", str(own), xdg=xdg)
    mine = ("versions/screenshots/star.png", "versions/2.0.0-beta.1/my.txt", "content/extra.txt", "update-backup/my copy/x",
            "saves/slot.txt", "settings/x", "mods/own.txt", "my notes.txt")
    plant(own, *mine)
    plant(own, "data/saves/GameData.bin")
    (top / "support" / "VERSION").write_text("2.0.1\n", encoding="utf-8")
    updated = run(top, "--portable", str(own), xdg=xdg)
    kept = [name for name in mine if read(own / name) == "mine"]
    check(updated.returncode == 0 and kept == list(mine), "an update leaves the player's files: %r" % sorted(set(mine) - set(kept)))
    gone = subprocess.run([bash(), str(own / "uninstall.sh"), "--all"], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env={**os.environ, "HOME": (xdg.parent / "home").as_posix(), "XDG_DATA_HOME": xdg.as_posix(), "NEBULA_TERMINAL": "1"})
    kept = [name for name in mine if read(own / name) == "mine"]
    check(gone.returncode == 0 and kept == list(mine), "removing with all data leaves the player's files: %r %r %r" % (
        gone.returncode, gone.stderr, sorted(set(mine) - set(kept))))
    check(not (own / "data").exists() and not (own / "content" / "game.pak").exists() and not (own / "content" / "game.pak.rahash").exists() and
          not (own / "nebula-launch").exists() and
          not (own / "versions" / "2.0.1" / "nebula").exists(),
          "and takes what is Nebula's: %r" % sorted(tree(own)))

    # The ray tracing denoiser: a first install downloads it, an update keeps what is there.
    release = Release()
    top, xdg = fresh("t")
    release.name_in(top)
    root = xdg / "Nebula"
    done = run(top, "--disc", str(disc), terminal=True, xdg=xdg)
    check(done.returncode == 0 and release.holds(root) is True and release.asked == 1 and "NVIDIA RTX SDKs License" in done.stdout and
          "was not installed" not in done.stdout, "the denoiser is downloaded with its licence named: %r %r" % (done.stdout, done.stderr))
    done = run(top, terminal=True, xdg=xdg)
    check(done.returncode == 0 and release.holds(root) is True and release.asked == 1, "an update downloads nothing that is there")
    (root / "plugins" / "nrd" / "libnebula_nrd.so").write_bytes(b"another version's")
    done = run(top, terminal=True, xdg=xdg)
    check(done.returncode == 0 and release.holds(root) is True and release.asked == 2, "an update replaces another version's")
    gone = subprocess.run([bash(), str(root / "uninstall.sh")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env={**os.environ, "HOME": (xdg.parent / "home").as_posix(), "XDG_DATA_HOME": xdg.as_posix(), "NEBULA_TERMINAL": "1"})
    check(gone.returncode == 0 and not (root / "plugins").exists() and (root / "content" / "game.pak").is_file(),
          "uninstall.sh takes it away and leaves the game's files: %r" % gone.stdout)
    top, xdg = fresh("u")
    release.name_in(top)
    portable = xdg.parent / "portable"
    done = run(top, "--disc", str(disc), "--portable", str(portable), terminal=True, xdg=xdg)
    check(done.returncode == 0 and release.holds(portable / "data") is True and release.asked == 3, "portable: it is in the data folder")
    top, xdg = fresh("v")
    release.name_in(top)
    done = run(top, "--disc", str(disc), "--no-denoiser", terminal=True, xdg=xdg)
    check(done.returncode == 0 and release.holds(xdg / "Nebula") is None and release.asked == 3, "--no-denoiser downloads nothing")
    done = run(top, terminal=True, xdg=xdg)
    check(done.returncode == 0 and release.holds(xdg / "Nebula") is None and release.asked == 3, "and an update asks for none by itself")

    def without(name, reason, terminal=True):
        top, xdg = fresh(name)
        release.name_in(top)
        done = run(top, "--disc", str(disc), terminal=terminal, xdg=xdg)
        said = done.stdout if terminal else read(top / "nebula-message.txt")
        root = xdg / "Nebula"
        check(done.returncode == 0 and (root / "current.json").is_file() and (root / "content" / "game.pak").is_file() and "is installed" in said and
              "Skipped the ray tracing denoiser download (%s)." % reason in said and release.holds(root) is None,
              "%s: Nebula is whole, nothing of the denoiser stays, and it is said: %r %r" % (reason, done.returncode, said))

    middle = len(release.whole) // 2
    release.bytes = release.whole[:middle] + bytes([release.whole[middle] ^ 1]) + release.whole[middle + 1:]
    without("w", "the download does not match its checksum")
    release.bytes = b""
    without("x", "the download failed")
    release.stop()
    without("y", "there is no internet connection")
    without("z", "there is no internet connection", terminal=False)

    # An older download over a newer Nebula: never without saying so.
    top, xdg = fresh("r")
    (top / "support" / "VERSION").write_text("2.0.1\n", encoding="utf-8")
    run(top, "--disc", str(disc), xdg=xdg)
    root = xdg / "Nebula"
    plant(root, "saves/GameData.bin")
    (top / "support" / "VERSION").write_text("2.0.0-beta.1\n", encoding="utf-8")
    before = tree(root)
    done = run(top, xdg=xdg)
    message = read(top / "nebula-message.txt")
    check(done.returncode == 1 and "older Nebula 2.0.0-beta.1" in message and "--allow-older" in message and tree(root) == before,
          "an older download is refused, says why and changes nothing: %r %r" % (done.returncode, message))
    done = run(top, "--allow-older", xdg=xdg)
    copies = sorted((root / "update-backup").glob("2.0.1_*"))
    check(done.returncode == 0 and "2.0.0-beta.1" in read(root / "current.json") and len(copies) == 1 and
          read(copies[0] / "saves" / "GameData.bin") == "mine",
          "with --allow-older it goes in, and the saves were copied first: %r %r" % (done.returncode, [c.name for c in copies]))

    # A copy of the saves before every update, the newest three kept.
    top, xdg = fresh("s")
    run(top, "--disc", str(disc), xdg=xdg)
    root = xdg / "Nebula"
    plant(root, "saves/GameData.bin")
    seen = []
    for text in ("one", "two", "three", "four"):
        (root / "saves" / "GameData.bin").write_text(text, encoding="utf-8")
        run(top, xdg=xdg)
        copies = list((root / "update-backup").glob("2.0.0-beta.1_*"))
        seen.append(sorted(read(c / "saves" / "GameData.bin") for c in copies))
    check(seen == [["one"], ["one", "two"], ["one", "three", "two"], ["four", "three", "two"]],
          "each update copies the saves as they are then, and three copies stay: %r" % seen)

    # No terminal, a screen and zenity: it asks through zenity, installs, answers in a window.
    top, xdg = fresh("e")
    tools = tmp / "tools-e"
    tools.mkdir()
    calls = stand_ins(tools, chosen_disc=disc.as_posix())
    done = run(top, display=True, tools=tools, xdg=xdg)
    shown = read(calls)
    check(done.returncode == 0 and "--file-selection" in shown, "no terminal, zenity: the disc image is asked for in a window: %r %r" % (done.returncode, shown))
    check("--info" in shown and "is installed" in shown, "and the end is a window: %r" % shown)
    check((xdg / "Nebula" / "current.json").is_file() and not (top / "nebula-message.txt").exists(), "it is installed and no file is left")

    # The chooser is cancelled: a window says so, the end is 1.
    top, xdg = fresh("f")
    tools = tmp / "tools-f"
    tools.mkdir()
    calls = stand_ins(tools, chosen_disc=None)
    done = run(top, display=True, tools=tools, xdg=xdg)
    shown = read(calls)
    check(done.returncode == 1 and "--error" in shown and "no disc image was chosen" in shown,
          "a cancelled chooser: a window says so and the end is 1: %r %r" % (done.returncode, shown))

    # A disc image that is not there: the words.
    top, xdg = fresh("g")
    done = run(top, "--disc", str(tmp / "missing.iso"), xdg=xdg)
    check(done.returncode == 1 and "is not a disc image" in read(top / "nebula-message.txt"),
          "a disc image that is not there: %r" % read(top / "nebula-message.txt"))

    # An option it does not know, and a missing value.
    top, xdg = fresh("h")
    done = run(top, "--nonsense", xdg=xdg)
    check(done.returncode == 1 and "unknown option --nonsense" in read(top / "nebula-message.txt"), "an unknown option is said: %r" % read(top / "nebula-message.txt"))
    top, xdg = fresh("i")
    done = run(top, "--disc", xdg=xdg)
    check(done.returncode == 1 and "--disc needs" in read(top / "nebula-message.txt"), "--disc with no value is said: %r" % read(top / "nebula-message.txt"))

    # A package without its support folder (the folder copied alone).
    top, xdg = fresh("j", support=False)
    done = run(top, "--disc", str(disc), xdg=xdg)
    check(done.returncode == 1 and "support" in read(top / "nebula-message.txt"), "no support folder is said: %r" % read(top / "nebula-message.txt"))

    # The game imported again over an installed one (a second --disc): the new game takes the old one's place.
    top, xdg = fresh("l")
    plant_strict_importer(top)
    other = tmp / "other.iso"
    other.write_bytes(b"disc")
    first = run(top, "--disc", str(disc), terminal=True, xdg=xdg)
    again = run(top, "--disc", str(other), terminal=True, xdg=xdg)
    pak = xdg / "Nebula" / "content" / "game.pak"
    check(first.returncode == 0 and again.returncode == 0 and read(pak) == "other.iso" and not (xdg / "Nebula" / "content.new").exists(),
          "a second import over an installed game replaces it: %r %r %r" % (again.returncode, again.stderr, read(pak)))
    rahash = pak.with_name("game.pak.rahash")
    aside = sorted(p.name for p in (xdg / "Nebula").glob("content.*"))
    check(read(rahash) == "other.iso" and not aside, "the new game brings its hash, and the old folder goes: %r %r" % (read(rahash), aside))
    nohash = tmp / "nohash.iso"
    nohash.write_bytes(b"disc")
    without = run(top, "--disc", str(nohash), terminal=True, xdg=xdg)
    aside = sorted(p.name for p in (xdg / "Nebula").glob("content.*"))
    check(without.returncode == 0 and read(pak) == "nohash.iso" and not rahash.exists() and not aside,
          "a game without a hash does not keep the earlier one's: %r %r %r" % (without.returncode, read(rahash), aside))
    run(top, "--disc", str(other), terminal=True, xdg=xdg)
    # An import that fails half way: the game before stays whole, and nothing half written is left.
    bad = tmp / "bad.iso"
    bad.write_bytes(b"disc")
    failed = run(top, "--disc", str(bad), terminal=True, xdg=xdg)
    check(failed.returncode == 1 and "could not be read" in failed.stderr and read(pak) == "other.iso" and
          not (xdg / "Nebula" / "content.new").exists() and not (xdg / "Nebula" / "content.old").exists(),
          "a failed import leaves the game before: %r %r %r" % (failed.returncode, failed.stderr, read(pak)))

    # A package for the other processor family: said, nothing installed.
    top, xdg = fresh("m")
    plant_arch(top, "arm64" if MACHINE == "x64" else "x64")
    done = run(top, "--disc", str(disc), xdg=xdg)
    message = read(top / "nebula-message.txt")
    check(done.returncode == 1 and "this computer is %s" % MACHINE in message and not (xdg / "Nebula" / "current.json").exists(),
          "a package for another processor is refused and says so: %r %r" % (done.returncode, message))

    # uninstall.sh with no terminal and no screen: its answer is in the home folder's nebula-message.txt; the game stays.
    top, xdg = fresh("n")
    run(top, "--disc", str(disc), xdg=xdg)
    home = xdg.parent / "home"
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "NEBULA_TERMINAL")}
    env.update(HOME=home.as_posix(), XDG_DATA_HOME=xdg.as_posix())
    gone = subprocess.run([bash(), str(xdg / "Nebula" / "uninstall.sh")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env=env)
    check(gone.returncode == 0 and "Nebula was removed" in read(home / "nebula-message.txt") and
          (xdg / "Nebula" / "content" / "game.pak").is_file() and not (xdg / "Nebula" / "versions").exists(),
          "uninstall.sh with no terminal: removed, the game kept, and the words in the home folder: %r %r" % (
              gone.returncode, read(home / "nebula-message.txt")))

    # A command that fails with no word of its own (the importer ends with an error after install began): the trap speaks.
    top, xdg = fresh("k")
    (top / "support" / "dev.nebula.galaxy.png").unlink()  # the copy of the icon fails with no message of its own
    done = run(top, "--disc", str(disc), xdg=xdg)
    message = read(top / "nebula-message.txt")
    check(done.returncode != 0 and "was not installed" in message and "stopped with an error" in message,
          "a command that fails with no word of its own: the end says it stopped: %r %r" % (done.returncode, message))

if failures:
    print("linux_install_test.py: FAILED:\n  " + "\n  ".join(f for f in failures if f))
    sys.exit(1)
print("linux_install_test.py: pass")
