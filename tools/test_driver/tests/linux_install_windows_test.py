"""linux_install_windows_test.py: the Linux package's install.sh and uninstall.sh started from the desktop, with no terminal, ask
and show in windows (P-354).

python -X utf8 -I tools/test_driver/tests/linux_install_windows_test.py

A package is planted as installer/package-linux.sh lays it out (as tools/gate/tests/linux_install_test.py plants it); its importer is
a shell script that prints the real one's STEP and PROGRESS lines a second apart (the last, all done, two seconds before it
ends), then writes <output>/game.pak and a mark that it finished (a disc image named bad.iso fails). install.sh runs with no terminal, a screen, and a zenity stand-in first on the PATH that records its calls and
answers as the case says: the choice of install or portable (--list), the portable folder (--file-selection --directory), the disc
image (--file-selection), and the import's window (--progress), which reads what it is shown to the end or is closed after its
first line. The cases: the choice installs for the account, with the import's window shown the step and the part done up to 100
and the menu entry's "Uninstall Nebula" action; portable goes to <chosen folder>/Nebula with no menu entry; a closed choice, no
portable folder, a closed import window (the import stopped, nothing of it left) and a failed import (the words name import.log)
each end with 1 and the words; uninstall.sh from the menu asks in a window: keep the game files, remove them all, or a closed window
that removes nothing. Exit 0 when every case holds.
"""
import os
import pathlib
import platform
import shutil
import subprocess
import sys
import tempfile
import time

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
LINUX = TREE / "installer" / "linux"
failures = []
MACHINE = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())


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


def plant_package(top):
    write_script(top / "install.sh", (LINUX / "install.sh").read_text(encoding="utf-8"))
    (top / "README.txt").write_text("START HERE\n", encoding="utf-8")
    write_script(top / "files" / "nebula", '#!/bin/sh\necho "game: $*"\n')
    write_script(top / "files" / "nebula-game.sh", (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8"))
    write_script(top / "files" / "nebula-import",
                 '#!/bin/sh\n[ "$1" = room ] && { echo 1; exit 0; }\n[ "$1" = import ] || exit 9\n'
                 'echo "STEP 1/2 Validating the game"\n'
                 'case $2 in *bad.iso) echo "Error: not a Super Mario Galaxy disc" >&2; exit 1 ;; esac\n'
                 'echo "STEP 2/2 Packing the game files"\n'
                 'for done in 0 1 2 3 4; do echo "PROGRESS $done 4"; sleep 1; done\n'
                 'sleep 1\nmkdir -p "$4" && printf pak > "$4/game.pak"\necho "game.pak: 3 bytes"\n'
                 'printf done > "$(dirname "$4")/importer-finished"\n')
    write_script(top / "support" / "nebula-launch", (LINUX / "nebula-launch").read_text(encoding="utf-8"))
    write_script(top / "support" / "uninstall.sh", (LINUX / "uninstall.sh").read_text(encoding="utf-8"))
    (top / "support" / "VERSION").write_text("2.0.0\n", encoding="utf-8")
    (top / "support" / "ARCH").write_text(MACHINE, encoding="utf-8")
    (top / "support" / "dev.nebula.galaxy.desktop").write_text("[Desktop Entry]\nExec=nebula-launch\n", encoding="utf-8")
    (top / "support" / "dev.nebula.galaxy.png").write_bytes(b"png")


def zenity(folder, mode="install", portable_folder=None, disc=None, progress="read", remove=None):
    """The zenity stand-in: records each call in <folder>/calls.log; --list prints `mode` (install, portable, or for uninstall.sh's
    question `remove`: keep or all; None: the window is closed, exit 1); --file-selection --directory prints `portable_folder`;
    --file-selection prints `disc`; --progress copies what it is shown to <folder>/progress.log, to the end ("read") or only its
    first line before it is closed ("close", exit 1); anything else shows its window (exit 0)."""
    calls, shown = (folder / "calls.log").as_posix(), (folder / "progress.log").as_posix()
    answer = lambda value: ('printf \'%%s\\n\' "%s"; exit 0' % value) if value else "exit 1"
    lines = ['#!/bin/sh', 'printf \'%%s\\n\' "zenity $*" >> "%s"' % calls,
             'case " $* " in',
             '    *" --progress "*) %s ;;' % ('cat > "%s"; exit 0' % shown if progress == "read" else
                                              'head -n 1 > "%s"; exit 1' % shown),
             '    *" --list "*Remove*) %s ;;' % answer(remove),
             '    *" --list "*) %s ;;' % answer(mode),
             '    *" --directory "*) %s ;;' % answer(portable_folder),
             '    *" --file-selection "*) %s ;;' % answer(disc),
             'esac', 'exit 0']
    write_script(folder / "zenity", "\n".join(lines) + "\n")
    for name in ("kdialog", "notify-send", "xmessage"):
        write_script(folder / name, '#!/bin/sh\nprintf \'%%s\\n\' "%s $*" >> "%s"\nexit 5\n' % (name, calls))
    return folder / "calls.log"


def kde(folder, mode="install", disc=None, cancel=False):
    """A desktop with kdialog and qdbus (qdbus6 too) and no zenity: kdialog records its calls in <folder>/calls.log; --radiolist prints `mode`,
    --getopenfilename `disc`, --progressbar the window's D-Bus name; qdbus records what the window is set to in <folder>/bus.log,
    and wasCancelled answers true once two lines are recorded when `cancel`."""
    calls, bus = (folder / "calls.log").as_posix(), (folder / "bus.log").as_posix()
    write_script(folder / "kdialog", "\n".join([
        '#!/bin/sh', 'printf \'%%s\\n\' "kdialog $*" >> "%s"' % calls,
        'case " $* " in',
        '    *" --radiolist "*) printf \'%%s\\n\' "%s"; exit 0 ;;' % mode,
        '    *" --getopenfilename "*) printf \'%%s\\n\' "%s"; exit 0 ;;' % disc,
        '    *" --progressbar "*) echo "org.kde.kdialog-77 /ProgressDialog"; exit 0 ;;',
        'esac', 'exit 0']) + "\n")
    # As qdbus6 too: install.sh takes qdbus6 first, and a Plasma 6 desktop has the real one on PATH (it found no dialog, and
    # the progress cases failed there).
    bus_script = "\n".join([
        '#!/bin/sh', '[ "$1 $2" = "org.kde.kdialog-77 /ProgressDialog" ] || exit 4', 'shift 2',
        'if [ "$1" = wasCancelled ]; then',
        '    if [ "%s" = yes ] && [ "$(wc -l < "%s")" -ge 2 ]; then echo true; else echo false; fi' % ("yes" if cancel else "no", bus),
        '    exit 0', 'fi',
        'printf \'%%s\\n\' "$*" >> "%s"' % bus, 'exit 0']) + "\n"
    for name in ("qdbus6", "qdbus"):
        write_script(folder / name, bus_script)
    for name in ("notify-send", "xmessage"):
        write_script(folder / name, '#!/bin/sh\nprintf \'%%s\\n\' "%s $*" >> "%s"\nexit 0\n' % (name, calls))
    return folder / "calls.log"


def environment(tools, xdg):
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "NEBULA_TERMINAL")}
    env.update(DISPLAY=":99", PATH=str(tools) + os.pathsep + os.environ.get("PATH", ""), HOME=(xdg.parent / "home").as_posix(),
               XDG_DATA_HOME=xdg.as_posix())
    (xdg.parent / "home").mkdir(parents=True, exist_ok=True)
    return env


def install(top, tools, xdg):
    return subprocess.run([bash(), str(top / "install.sh")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env=environment(tools, xdg), cwd=str(top), timeout=120)


def uninstall(root, tools, xdg):
    return subprocess.run([bash(), str(root / "uninstall.sh")], capture_output=True, text=True, stdin=subprocess.DEVNULL,
                          env=environment(tools, xdg), timeout=60)


check(bash() is not None and (LINUX / "install.sh").is_file(), "install.sh and a shell are there")
with tempfile.TemporaryDirectory(prefix="linux-install-windows-") as folder:
    tmp = pathlib.Path(folder)
    disc = tmp / "game.iso"
    disc.write_bytes(b"disc")

    def fresh(name, **answers):
        top = tmp / name / "Nebula-2.0.0-linux-x64"
        plant_package(top)
        tools = tmp / name / "tools"
        calls = zenity(tools, **answers)
        return top, tools, calls, tmp / name / "data"

    # ---- Install for the account: the choice, the disc image, the import's window, the menu entry's uninstall action.
    top, tools, calls, xdg = fresh("account", mode="install", disc=disc.as_posix())
    done = install(top, tools, xdg)
    root = xdg / "Nebula"
    shown, progress = read(calls), read(tools / "progress.log")
    check(done.returncode == 0 and (root / "content" / "game.pak").is_file() and (root / "current.json").is_file(),
          "the choice 'install' installs for the account: %r %r %r" % (done.returncode, shown, read(top / "nebula-message.txt")))
    check("--list --radiolist" in shown and "--file-selection" in shown, "the choice and the disc image are asked in windows: %r" % shown)
    check("--progress" in shown and "# Packing the game files" in progress and progress.strip().endswith("100"),
          "the import's window is shown its step and ends at 100: %r" % progress)
    parts = [int(line) for line in progress.split() if line.isdigit()]
    check(any(0 < p < 100 for p in parts) and parts == sorted(parts), "and the part done in between, never going back: %r" % parts)
    check(parts.count(100) == 1, "100 (which closes the window) only once the import ended: %r" % parts)
    check(not (root / "import.log").exists(), "a finished import leaves no import.log")
    entry = read(xdg / "applications" / "dev.nebula.galaxy.desktop")
    check("Actions=uninstall;" in entry and "[Desktop Action uninstall]" in entry and
          ('Exec="%s/uninstall.sh"' % root.as_posix()) in entry.replace("\\", "/"),
          "the menu entry has the action Uninstall Nebula, which starts the installed uninstall.sh: %r" % entry)
    check("Actions=" in entry and "[Desktop Action" in entry and entry.index("Actions=") < entry.index("[Desktop Action"),
          "the Actions key is in the entry's own group")

    # ---- uninstall.sh from the menu: the question; keep the game files.
    uninstall_tools = tmp / "account" / "tools-keep"
    ucalls = zenity(uninstall_tools, remove="keep")
    gone = uninstall(root, uninstall_tools, xdg)
    check(gone.returncode == 0 and "Remove Nebula" in read(ucalls) and not (root / "versions").exists() and
          (root / "content" / "game.pak").is_file() and not (xdg / "applications" / "dev.nebula.galaxy.desktop").exists(),
          "uninstall.sh asks in a window; 'keep' removes Nebula and keeps the game files: %r %r" % (gone.returncode, read(ucalls)))

    # ---- uninstall.sh: everything; and a closed window that removes nothing.
    top, tools, calls, xdg = fresh("all", mode="install", disc=disc.as_posix())
    install(top, tools, xdg)
    root = xdg / "Nebula"
    closed_tools = tmp / "all" / "tools-closed"
    zenity(closed_tools, remove=None)
    kept = uninstall(root, closed_tools, xdg)
    check(kept.returncode == 1 and (root / "versions").is_dir() and (root / "uninstall.sh").is_file() and
          "Nothing was removed" in read(closed_tools / "calls.log"),
          "a closed question removes nothing and says so: %r %r" % (kept.returncode, read(closed_tools / "calls.log")))
    all_tools = tmp / "all" / "tools-all"
    zenity(all_tools, remove="all")
    gone = uninstall(root, all_tools, xdg)
    check(gone.returncode == 0 and not (root / "content").exists() and not (root / "versions").exists(),
          "'all' removes the game files too: %r %r" % (gone.returncode, read(all_tools / "calls.log")))

    # ---- Portable: <chosen folder>/Nebula, no menu entry.
    chosen = tmp / "portable" / "games"
    chosen.mkdir(parents=True)
    top, tools, calls, xdg = fresh("portable", mode="portable", portable_folder=chosen.as_posix(), disc=disc.as_posix())
    done = install(top, tools, xdg)
    check(done.returncode == 0 and (chosen / "Nebula" / "portable.txt").is_file() and (chosen / "Nebula" / "content" / "game.pak").is_file()
          and not (xdg / "applications").exists(),
          "the choice 'portable' installs in <chosen folder>/Nebula, with no menu entry: %r %r" % (done.returncode, read(calls)))
    check("--directory" in read(calls), "the folder is asked in a window: %r" % read(calls))

    # ---- A closed choice; no portable folder.
    top, tools, calls, xdg = fresh("closed", mode=None, disc=disc.as_posix())
    done = install(top, tools, xdg)
    check(done.returncode == 1 and "no choice was made" in read(calls) and not (xdg / "Nebula").exists(),
          "a closed choice installs nothing and says so: %r %r" % (done.returncode, read(calls)))
    top, tools, calls, xdg = fresh("nofolder", mode="portable", portable_folder=None, disc=disc.as_posix())
    done = install(top, tools, xdg)
    check(done.returncode == 1 and "no folder was chosen" in read(calls), "portable with no folder: the words: %r" % read(calls))

    # ---- The import's window closed: the import stops, nothing of it is left.
    top, tools, calls, xdg = fresh("stopped", mode="install", disc=disc.as_posix(), progress="close")
    done = install(top, tools, xdg)
    root = xdg / "Nebula"
    time.sleep(8)  # past the planted importer's own length: a stopped one never finishes
    check(done.returncode == 1 and "import was stopped" in read(calls), "a closed import window stops it and says so: %r" % read(calls))
    check(not (root / "importer-finished").exists(), "the importer was stopped, not left to finish")
    check(not (root / "content").exists() and not (root / "content.new").exists(), "and nothing of the import is left")

    # ---- KDE: kdialog asks, and its progress window, driven through qdbus, shows the step and the part done; Cancel stops it.
    top = tmp / "kde" / "Nebula-2.0.0-linux-x64"
    plant_package(top)
    tools, xdg = tmp / "kde" / "tools", tmp / "kde" / "data"
    calls = kde(tools, disc=disc.as_posix())
    done = install(top, tools, xdg)
    bus = read(tools / "bus.log")
    values = [int(line.split()[-1]) for line in bus.splitlines() if line.startswith("Set  value") or line.startswith("Set value")]
    check(done.returncode == 0 and (xdg / "Nebula" / "content" / "game.pak").is_file() and "--radiolist" in read(calls),
          "KDE: kdialog asks, and Nebula is installed: %r %r" % (done.returncode, read(calls)))
    check("--progressbar" in read(calls) and "setLabelText Packing the game files" in bus and values and values[-1] == 100 and
          any(0 < v < 100 for v in values) and bus.rstrip().endswith("close"),
          "KDE: the progress window is shown the step and the part done up to 100, then closed: %r" % bus)
    top = tmp / "kde-stopped" / "Nebula-2.0.0-linux-x64"
    plant_package(top)
    tools, xdg = tmp / "kde-stopped" / "tools", tmp / "kde-stopped" / "data"
    calls = kde(tools, disc=disc.as_posix(), cancel=True)
    done = install(top, tools, xdg)
    time.sleep(8)
    check(done.returncode == 1 and "import was stopped" in read(calls) and not (xdg / "Nebula" / "importer-finished").exists() and
          not (xdg / "Nebula" / "content").exists() and "close" in read(tools / "bus.log"),
          "KDE: Cancel stops the import, closes the window and says so: %r %r" % (done.returncode, read(calls)))

    # ---- A failed import: the words name import.log, which is kept.
    bad = tmp / "bad.iso"
    bad.write_bytes(b"not a disc")
    top, tools, calls, xdg = fresh("failed", mode="install", disc=bad.as_posix())
    done = install(top, tools, xdg)
    root = xdg / "Nebula"
    check(done.returncode == 1 and "could not be read" in read(calls) and "import.log" in read(calls) and
          "not a Super Mario Galaxy disc" in read(root / "import.log"),
          "a failed import: the words name import.log, which holds the importer's words: %r" % read(calls))

if failures:
    print("linux_install_windows_test.py: FAILED:\n  " + "\n  ".join(f for f in failures if f))
    sys.exit(1)
print("linux_install_windows_test.py: pass")
