"""linux_install_paths_test.py: the Linux package's install.sh, nebula-launch and uninstall.sh in folders whose names hold what a
shell or a desktop entry reads as its own: spaces, &, #, quotes, $, %, a backslash, a backtick and Unicode (P-353).

python -X utf8 -I tools/test_driver/tests/linux_install_paths_test.py

A package is planted as installer/package-linux.sh lays it out (as linux_install_windows_test.py plants it), its game a script
that prints its arguments and its importer one that writes <output>/game.pak. With a terminal (NEBULA_TERMINAL=1), install.sh
installs for the account into XDG_DATA_HOME, and into a portable folder, both under such a name. The menu entry's Exec and its
"Uninstall Nebula" action are read by the Desktop Entry Specification's rules (the string's backslash escapes, then the Exec
key's quoting; %u a field code): each must name the install folder's own script, which must be there; the entry's Exec run as
a launcher would starts the game with the installed game.pak; uninstall.sh --all then takes the entry, the link on PATH and the
folder away, the game's log (logs/game.log) and all. install.sh wrote the Exec line with sed and the folder in its replacement: a & put the matched text in the path,
a # ended the sed command, and a quote, $ or backslash went unescaped. Where GLib's Python binding is there, Gio reads the entry
too. Exit 0 when every case holds.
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
failures = []
MACHINE = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())
# The names: each a landmine of its own for sed, the shell or the desktop entry.
STRANGE = "Nebula Test 山田_🎮 & #1 \"q\" 'x' $HOME `id` \\n back\\slash"
# A % is a field code to KDE's and GLib's launchers even as %% (they look for the program first): there the entry names the
# link on PATH and has no Uninstall action.
PERCENT = "Nebula 100% %u"


def check(ok, what):
    if not ok:
        failures.append(what)


def write_script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text.replace("\r\n", "\n"), encoding="utf-8", newline="\n")
    os.chmod(path, 0o755)


def plant_package(top):
    write_script(top / "install.sh", (LINUX / "install.sh").read_text(encoding="utf-8"))
    write_script(top / "files" / "nebula", '#!/bin/sh\nfor a in "$@"; do printf "arg:%s\\n" "$a"; done\n')
    write_script(top / "files" / "nebula-game.sh", (TREE / "installer" / "linux" / "nebula-game.sh").read_text(encoding="utf-8"))
    write_script(top / "files" / "nebula-import",
                 '#!/bin/sh\n[ "$1" != room ] || { echo "${NEBULA_TEST_ROOM:-1048576}"; exit 0; }\n[ "$1" = import ] || exit 9\n[ -f "$2" ] || [ -d "$2" ] || exit 8\n'
                 'mkdir -p "$4" && printf pak > "$4/game.pak"\n')
    write_script(top / "support" / "nebula-launch", (LINUX / "nebula-launch").read_text(encoding="utf-8"))
    write_script(top / "support" / "uninstall.sh", (LINUX / "uninstall.sh").read_text(encoding="utf-8"))
    (top / "support" / "VERSION").write_text("2.0.0\n", encoding="utf-8")
    (top / "support" / "ARCH").write_text(MACHINE, encoding="utf-8")
    (top / "support" / "dev.nebula.galaxy.desktop").write_bytes(
        (TREE / "platform" / "linux" / "dev.nebula.galaxy.desktop").read_bytes())
    (top / "support" / "dev.nebula.galaxy.png").write_bytes(b"png")


def unescape_string(value):
    """A desktop entry's string value: \\s, \\n, \\t, \\r and \\\\ (the specification's "Possible value types")."""
    out, i = [], 0
    while i < len(value):
        c = value[i]
        if c == "\\" and i + 1 < len(value):
            out.append({"s": " ", "n": "\n", "t": "\t", "r": "\r", "\\": "\\"}.get(value[i + 1], "\\" + value[i + 1]))
            i += 2
            continue
        out.append(c)
        i += 1
    return "".join(out)


def exec_arguments(value):
    """The Exec key's arguments ("The Exec key"): after the string's escapes, arguments split at spaces; one in double quotes
    keeps its spaces, and in it a backslash quotes ", `, $ and \\. A field code (%u) stays as written; %% is a %. None: the
    value breaks the rules (an unclosed quote, a reserved character outside quotes)."""
    text, args, i = unescape_string(value), [], 0
    while i < len(text):
        if text[i] == " ":
            i += 1
            continue
        arg = []
        if text[i] == '"':
            i += 1
            while i < len(text) and text[i] != '"':
                if text[i] == "\\" and i + 1 < len(text) and text[i + 1] in '"`$\\':
                    arg.append(text[i + 1])
                    i += 2
                    continue
                if text[i] in "`$":
                    return None
                arg.append(text[i])
                i += 1
            if i >= len(text):
                return None
            i += 1
        else:
            while i < len(text) and text[i] != " ":
                if text[i] in '"\'\\><~|&;$*?#()`':
                    return None
                arg.append(text[i])
                i += 1
        word = "".join(arg)
        if word.startswith("%") and len(word) == 2 and word != "%%":
            args.append(word)  # a field code
        else:
            args.append(word.replace("%%", "%"))
    return args


def desktop_keys(path):
    """{group: {key: value}} of a desktop entry."""
    groups, group = {}, None
    for line in path.read_text(encoding="utf-8").splitlines():
        if line.startswith("[") and line.endswith("]"):
            group = groups.setdefault(line[1:-1], {})
        elif group is not None and "=" in line and not line.startswith("#"):
            key, value = line.split("=", 1)
            group[key] = value
    return groups


def launched(data):
    """What the stand-in game printed: nebula-launch keeps it in <data>/logs/game.log when no terminal takes it."""
    log = data / "logs" / "game.log"
    return log.read_text(encoding="utf-8") if log.is_file() else ""


def run(argv, env, cwd=None):
    return subprocess.run(argv, capture_output=True, text=True, stdin=subprocess.DEVNULL, env=env, cwd=cwd, timeout=120)


def environment(home, xdg):
    env = {k: v for k, v in os.environ.items() if k not in ("DISPLAY", "WAYLAND_DISPLAY", "XDG_DATA_HOME", "LD_LIBRARY_PATH")}
    env.update(HOME=str(home), XDG_DATA_HOME=str(xdg), NEBULA_TERMINAL="1")
    return env


def gio_commandline(path):
    """Gio's reading of the entry's Exec, where GLib's binding is there (None: it is not)."""
    try:
        import gi  # noqa: F401
        from gi.repository import Gio
    except Exception:
        return None
    from gi.repository import GLib
    try:
        info = Gio.DesktopAppInfo.new_from_filename(str(path))
    except TypeError:
        return []  # Gio refuses the entry
    if info is None or info.get_commandline() is None:
        return []
    ok, argv = GLib.shell_parse_argv(info.get_commandline())
    return list(argv) if ok else []


# The folders' cases need Linux's folder names: Windows refuses a " or a backslash in one (WinError 123), and Git's sh there
# hands paths back in the code page. They run where the package runs (Linux; Icarus's WSL); the reader's checks run everywhere.
LINUX_NAMES = os.name == "posix"
shell = shutil.which("sh")
if LINUX_NAMES:
    check(shell is not None and (LINUX / "install.sh").is_file(), "install.sh and a shell are there")


def case(base, name):
    """install.sh for the account, the entry read and started, uninstall.sh --all, then portable: all under `name`."""
    tmp = base / name
    top = tmp / "download"
    plant_package(top)
    disc = tmp / "disc & #1.iso"
    disc.write_bytes(b"disc")
    home, xdg = base / ("home of " + name), tmp / "xdg data"
    home.mkdir(parents=True)
    env = environment(home, xdg)
    percent = "%" in name
    where = " (%r)" % name

    # The room is the importer's number and the programs': more than the drive has is refused before anything is copied.
    tight = dict(env, NEBULA_TEST_ROOM=str(1 << 60))
    done = run([shell, str(top / "install.sh"), "--disc", str(disc), "--yes"], tight, cwd=str(top))
    check(done.returncode != 0 and "MB free; Nebula needs" in done.stderr + done.stdout and not (xdg / "Nebula" / "versions").exists(),
          "too little room is said before anything is written%s (%d: %s)" % (where, done.returncode, done.stderr.strip()[-300:]))

    done = run([shell, str(top / "install.sh"), "--disc", str(disc), "--yes"], env, cwd=str(top))
    check(done.returncode == 0, "install.sh for the account ends with 0%s (%d: %s)" % (where, done.returncode, done.stderr.strip()[-300:]))
    root = xdg / "Nebula"
    entry = xdg / "applications" / "dev.nebula.galaxy.desktop"
    link = home / ".local" / "bin" / "nebula-launch"
    check((root / "content" / "game.pak").is_file(), "the game is prepared in " + str(root))
    check(entry.is_file(), "the menu entry is written" + where)
    if entry.is_file():
        keys = desktop_keys(entry)
        main, action = keys.get("Desktop Entry", {}), keys.get("Desktop Action uninstall", {})
        args = exec_arguments(main.get("Exec", ""))
        script = link if percent else root / "nebula-launch"
        check(args is not None, "the entry's Exec keeps the Desktop Entry rules%s: %r" % (where, main.get("Exec")))
        if args:
            check(args[0] == str(script), "the entry's Exec names %s%s: %r" % (script, where, args[0]))
            check(args[1:] == ["--import", "%u"], "the entry's Exec keeps --import %%u after the script: %r" % args[1:])
            check(os.access(args[0], os.X_OK), "the script the entry names is there" + where)
            # As a launcher starts it: the field code %u with no file is dropped.
            started = run([a for a in args if a != "%u"], env)
            check(started.returncode == 0, "the entry's command starts the game%s (%d: %s)" % (where, started.returncode, started.stderr.strip()[-300:]))
            output = started.stdout + launched(root)
            check("arg:" + str(root / "content" / "game.pak") in output.splitlines(),
                  "the game is given the installed game.pak, whole%s: %r" % (where, output[:300]))
        if percent:
            check(not action and "Actions=" not in entry.read_text(encoding="utf-8"), "a % in the path: no Uninstall action")
            check("uninstall.sh" in done.stdout, "a % in the path: install.sh says how to uninstall")
        else:
            uninstall_args = exec_arguments(action.get("Exec", ""))
            check(uninstall_args == [str(root / "uninstall.sh")],
                  "the Uninstall Nebula action names the install folder's uninstall.sh%s: %r" % (where, action.get("Exec")))
            gio = gio_commandline(entry)
            if gio is not None:
                check(gio and gio[0] == str(root / "nebula-launch"), "Gio reads the entry's Exec as the install's nebula-launch: %r" % gio)
    check(link.is_symlink() and link.resolve() == (root / "nebula-launch").resolve(), "nebula-launch on PATH links to the install" + where)

    gone = run([shell, str(root / "uninstall.sh"), "--all"], env)
    check(gone.returncode == 0, "uninstall.sh --all ends with 0%s (%d: %s)" % (where, gone.returncode, gone.stderr.strip()[-300:]))
    check(not entry.exists(), "uninstall.sh takes the menu entry away" + where)
    check(not link.exists() and not link.is_symlink(), "uninstall.sh takes nebula-launch off PATH" + where)
    check(not root.exists(), "uninstall.sh --all takes the install folder away" + where)

    portable = tmp / "portable folder"
    done = run([shell, str(top / "install.sh"), "--disc", str(disc), "--portable", str(portable), "--yes"], env, cwd=str(top))
    check(done.returncode == 0, "install.sh --portable ends with 0%s (%d: %s)" % (where, done.returncode, done.stderr.strip()[-300:]))
    check((portable / "portable.txt").is_file() and (portable / "content" / "game.pak").is_file(), "the portable folder holds the game" + where)
    started = run([str(portable / "nebula-launch")], env)
    output = started.stdout + launched(portable / "data")
    check(started.returncode == 0 and "arg:" + str(portable / "content" / "game.pak") in output.splitlines(),
          "the portable nebula-launch starts the game with its game.pak%s: %r" % (where, output[:300]))
    gone = run([shell, str(portable / "uninstall.sh"), "--all"], env)
    check(gone.returncode == 0 and not portable.exists(),
          "uninstall.sh --all takes the portable folder away after a game was started%s (%d)" % (where, gone.returncode))
    check(not (xdg / "applications" / "dev.nebula.galaxy.desktop").exists(), "a portable install writes no menu entry" + where)


if LINUX_NAMES:
    with tempfile.TemporaryDirectory(prefix="linux-install-paths-") as folder:
        for name in (STRANGE, PERCENT):
            case(pathlib.Path(folder), name)
else:
    print("linux_install_paths_test.py: the folders' cases need Linux's folder names; only the reader's checks run here")

# The rules read as they should (the test's own reader).
check(exec_arguments('"/a b/c\\\\"d" --import %u') == ['/a b/c"d', "--import", "%u"], "the reader takes a quote escaped by the rules")
check(exec_arguments('"/a\\\\\\\\b"') == ["/a\\b"], "the reader takes a backslash as four")
check(exec_arguments("/a&b/nebula-launch") is None, "the reader refuses a & outside quotes")
check(exec_arguments('"/a$b"') is None, "the reader refuses a $ unescaped in quotes")

if failures:
    print("linux_install_paths_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("linux_install_paths_test.py: pass")
