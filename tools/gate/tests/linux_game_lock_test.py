# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""linux_game_lock_test.py: one program at a time works on the prepared game of a Linux install, and an update can be gone back from.

    python3 -X utf8 -I tools/gate/tests/linux_game_lock_test.py [--need-lock]

nebula-launch, AppRun and install.sh run in planted folders, with stand-ins for the game and a slow importer that writes eight parts.
  two_starts          a second start while the first prepares the game: it says so and ends with 0, there is one import, the game holds the
                      parts of one, and the game starts once (D-41); for install.sh, a start during an install is told the same
  after_a_kill        a first start that was killed holds nothing: the next one prepares the game
  half_a_swap         content.old alone (a power cut between the two moves): each script puts it back (D-07, D-41)
  rollback            nebula-launch --rollback: to an older version only with a yes (or --yes), the version before starts, and the
                      same again goes forward; with none there it says so
  kept_before         install.sh over an older version keeps that version and copies its saves and settings; each update and going
                      back makes a copy, and none writes over another
The locks need flock(1): without one that works (Git for Windows) the first two are not played and the last line says so, which --need-lock
makes a failure. The scripts with the lock taken out, and with the put-back taken out, are refused. Exit 0 when every case holds."""
import os
import pathlib
import platform
import shutil
import signal
import subprocess
import sys
import tempfile
import time

LINUX = pathlib.Path(__file__).resolve().parents[3] / "installer" / "linux"
TEXT = {n: (LINUX / n).read_text(encoding="utf-8").replace("\r\n", "\n") for n in ("nebula-launch", "AppRun", "install.sh", "uninstall.sh", "nebula-game.sh")}
MACHINE = {"x86_64": "x64", "amd64": "x64", "aarch64": "arm64", "arm64": "arm64"}.get(platform.machine().lower(), platform.machine().lower())
SHELL = next((p for p in (r"C:\Program Files\Git\bin\bash.exe", "/bin/sh") if pathlib.Path(p).is_file()), None)
BUSY = "are being prepared"


def script(path, text):
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(text, encoding="utf-8", newline="\n")
    os.chmod(path, 0o755)


def store(form, word=b""):
    return b"NEBSTORE" + form.to_bytes(4, "little") + b"\0" * 4 + word


def version_files(folder, seen, name, form, slow, shared):
    script(folder / "nebula", '#!/bin/sh\necho "game %s" >> "%s"\n' % (name, seen.as_posix()))
    script(folder / "nebula-game.sh", shared)
    script(folder / "nebula-import", '#!/bin/sh\n[ "$1" = room ] && { echo 1; exit 0; }\necho "import $$" >> "%s"\nmkdir "$4" || exit 7\nfor n in 1 2 3 4 5 6 7 8; do\n    printf "%%s\\n" "$$" > "$4/part$n" || exit 6\n'
           '    sleep %s\ndone\nprintf "NEBSTORE\\%03o\\000\\000\\000\\000\\000\\000\\000" > "$4/game.pak"\n' % (seen.as_posix(), "0.25" if slow else "0", form))
    (folder / "STORE_VERSION").write_text("%d\n" % form, encoding="utf-8")


class Place:
    """One install: kind "launch" (versions 2.0.0, and 2.1.0 that current.json names), "image" (an AppImage's folder) or "install" (2.0.0
    installed and the package of 2.1.0 beside it). The prepared game is of form 60, the new version reads 61."""

    def __init__(self, root, kind, shared=TEXT["nebula-game.sh"], slow=False, form=61):
        self.kind, self.home, self.seen = kind, root / "share", root / "seen.log"
        self.data = self.home / "Nebula"
        self.data.mkdir(parents=True)
        (root / "galaxy.iso").write_bytes(b"disc")
        self.disc = root / "galaxy.iso"
        (self.data / "game-source.txt").write_text("%s\n4\n" % self.disc.as_posix(), encoding="utf-8")
        (self.data / "saves").mkdir()
        (self.data / "saves" / "GameData.bin").write_bytes(b"a save")
        (self.data / "stats.ini").write_bytes(b"time=1")
        if kind != "image":
            for name, its in (("2.0.0", 60), ("2.1.0", form))[:1 if kind == "install" else 2]:
                version_files(self.data / "versions" / name, self.seen, name, its, slow, shared)
            now, before = ("2.0.0", "null") if kind == "install" else ("2.1.0", '"2.0.0"')
            (self.data / "current.json").write_text('{\n  "version": "%s",\n  "previous": %s\n}\n' % (now, before), encoding="utf-8")
            script(self.data / "nebula-launch", TEXT["nebula-launch"])
        if kind == "image":
            version_files(root / "app", self.seen, "image", form, slow, shared)
            script(root / "app" / "AppRun", TEXT["AppRun"])
        if kind == "install":
            top = root / "package"
            version_files(top / "files", self.seen, "2.1.0", form, slow, shared)
            for name, where in (("install.sh", top), ("nebula-launch", top / "support"), ("uninstall.sh", top / "support")):
                script(where / name, TEXT[name])
            for name, text in (("VERSION", "2.1.0\n"), ("ARCH", MACHINE), ("dev.nebula.galaxy.desktop", "[Desktop Entry]\nExec=nebula-launch\n"), ("dev.nebula.galaxy.png", "png")):
                (top / "support" / name).write_text(text, encoding="utf-8")
        self.program = {"launch": self.data / "nebula-launch", "image": root / "app" / "AppRun", "install": root / "package" / "install.sh"}[kind]

    def game(self, folder="content", form=60):
        (self.data / folder).mkdir()
        (self.data / folder / "game.pak").write_bytes(store(form, b"old"))

    def start(self, *args, program=None):
        env = {k: v for k, v in os.environ.items() if k not in ("APPDIR", "DISPLAY", "WAYLAND_DISPLAY")}
        env.update(XDG_DATA_HOME=self.home.as_posix(), HOME=self.home.as_posix(), NEBULA_TERMINAL="1", **({"APPDIR": self.program.parent.as_posix()} if self.kind == "image" else {}))
        return subprocess.Popen([SHELL, (program or self.program).as_posix(), *args], env=env, stdin=subprocess.DEVNULL, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                text=True, errors="replace", start_new_session=os.name == "posix")

    def run(self, *args, program=None):
        p = self.start(*args, program=program)
        said = p.communicate(timeout=120)[0]
        return p.returncode, said

    def lines(self, word):
        return [l for l in self.seen.read_text(encoding="utf-8").splitlines() if l.startswith(word)] if self.seen.is_file() else []

    def parts(self):
        return {p.read_text(encoding="utf-8").strip() for p in (self.data / "content").glob("part*")}


def lock_works():
    probe = 'f=$(mktemp) && exec 9>"$f" && flock -n 9 && (flock -n "$f" true; [ $? = 1 ]); s=$?; rm -f "$f"; exit $s'
    return SHELL is not None and subprocess.run([SHELL, "-c", probe], capture_output=True, stdin=subprocess.DEVNULL).returncode == 0


def locked_cases(tmp, shared):
    wrong = []
    for kind in ("launch", "image", "install"):
        p = Place(tmp / ("two-" + kind), kind, shared, slow=True)
        p.game()
        first = p.start()
        until = time.monotonic() + 30
        while not p.lines("import") and time.monotonic() < until:
            time.sleep(0.02)
        code, said = p.run(program=p.data / "nebula-launch" if kind == "install" else None)
        first_said = first.communicate(timeout=120)[0]
        starts = 0 if kind == "install" else 1
        if code != 0 or BUSY not in said or first.returncode != 0 or len(p.lines("import")) != 1 or len(p.lines("game")) != starts or len(p.parts()) != 1:
            wrong.append("two_starts %s: the second ended with %s and said %r; the first with %s %r; %d imports, %d games, parts of %d" % (
                kind, code, said[-200:], first.returncode, first_said[-200:], len(p.lines("import")), len(p.lines("game")), len(p.parts())))
    p = Place(tmp / "killed", "launch", shared, slow=True)
    p.game()
    first = p.start()
    while not p.lines("import"):
        time.sleep(0.02)
    os.killpg(first.pid, signal.SIGKILL)
    first.communicate()
    code, said = p.run()
    if code != 0 or len(p.lines("import")) != 2 or len(p.parts()) != 1 or not p.lines("game"):
        wrong.append("after_a_kill: exit %s, %d imports: %r" % (code, len(p.lines("import")), said[-200:]))
    return wrong


def swap_cases(tmp, shared):
    wrong = []
    for kind in ("launch", "image", "install"):
        p = Place(tmp / ("half-" + kind), kind, shared)
        p.game("content.old", 61)
        code, said = p.run()
        pak = p.data / "content" / "game.pak"
        if code != 0 or p.lines("import") or not pak.is_file() or pak.read_bytes()[16:] != b"old" or (p.data / "content.old").exists():
            wrong.append("half_a_swap %s: exit %s, %d imports: %r" % (kind, code, len(p.lines("import")), said[-200:]))
    return wrong


def version_cases(tmp):
    wrong = []
    p = Place(tmp / "back", "launch", form=60)
    p.game()
    before = (p.data / "current.json").read_bytes()
    code, said = p.run("--rollback")  # nobody answers: nothing changes
    if code != 0 or "may not be able to read" not in said or "Nothing was changed" not in said or (p.data / "current.json").read_bytes() != before:
        wrong.append("rollback to an older version with no yes: exit %s: %r" % (code, said[-300:]))
    for now in ("2.0.0", "2.1.0"):
        code, said = p.run("--rollback", "--yes") if now == "2.0.0" else p.run("--rollback")
        again, _ = p.run()
        if code != 0 or again != 0 or p.lines("game")[-1:] != ["game " + now] or "Nebula %s starts" % now not in said:
            wrong.append("rollback to %s: exit %s %s, %s: %r" % (now, code, again, p.lines("game"), said[-200:]))
    shutil.rmtree(p.data / "versions" / "2.0.0")
    before = (p.data / "current.json").read_bytes()
    code, said = p.run("--rollback")
    if code != 1 or "no earlier version" not in said or (p.data / "current.json").read_bytes() != before:
        wrong.append("rollback with nothing there: exit %s: %r" % (code, said[-200:]))
    p = Place(tmp / "kept", "install", form=60)
    p.game()
    for name in ("nebula", "nebula-import"):  # a version installed before there were lists of files
        script(p.data / "versions" / "1.9.0" / name, "#!/bin/sh\n")
    code, said = p.run()
    copies = sorted((p.data / "update-backup").glob("2.0.0_*"))
    kept = copies[0] if copies else p.data / "update-backup" / "none"
    there = sorted(v.name for v in (p.data / "versions").iterdir())
    if code != 0 or there != ["2.0.0", "2.1.0"] or not (kept / "saves" / "GameData.bin").is_file() or not (kept / "stats.ini").is_file() or (kept / "content").exists():
        wrong.append("kept_before: exit %s, versions %s, copied %s: %r" % (code, there, kept.is_dir(), said[-300:]))
    else:
        (p.data / "saves" / "GameData.bin").write_bytes(b"later")
        p.run("--yes", program=p.data / "nebula-launch")
        (p.data / "current.json").write_text('{"version": "2.0.0"}', encoding="utf-8")
        p.run()
        later = sorted((p.data / "update-backup").glob("2.0.0_*"))
        if (kept / "saves" / "GameData.bin").read_bytes() != b"a save" or len(later) != 2 or later[1].name == kept.name or \
                (later[1] / "saves" / "GameData.bin").read_bytes() != b"later":
            wrong.append("kept_before: each update has its own copy of the saves as they were: %s" % [c.name for c in later])
        (p.data / "saves" / "GameData.bin").write_bytes(b"of the newer one")
        code, said = p.run("--rollback", "--yes", program=p.data / "nebula-launch")
        newer = sorted((p.data / "update-backup").glob("2.1.0_*"))
        if not newer or (newer[-1] / "saves" / "GameData.bin").read_bytes() != b"of the newer one" or newer[-1].name not in said:
            wrong.append("kept_before: going back copies the saves of now first, and says where: %r" % said[-300:])
        if code != 0 or "update-backup/2.0.0_" not in said:
            wrong.append("kept_before: going back does not say where the copy is: %s %r" % (code, said[-300:]))
    return wrong


def main():
    shared, works, failures = TEXT["nebula-game.sh"], lock_works(), []
    no_lock = shared.replace('    flock -n 9 2>/dev/null || held=$?\n', "")
    no_back = shared.replace('    game_clear "$1/content" && mv "$1/content.old" "$1/content"\n}', "    true\n}")
    if shared in (no_lock, no_back):
        failures.append("a planted fault's place is not in nebula-game.sh")
    with tempfile.TemporaryDirectory(ignore_cleanup_errors=True) as tmp:
        tmp = pathlib.Path(tmp)
        failures += swap_cases(tmp, shared) + version_cases(tmp)
        if len(swap_cases(tmp / "planted", no_back)) != 3:
            failures.append("not refused: content.old never put back")
        if works:
            failures += locked_cases(tmp, shared)
            if not locked_cases(tmp / "planted", no_lock):
                failures.append("not refused: no lock")
        elif "--need-lock" in sys.argv:
            failures.append("there is no flock that works here")
    for line in failures:
        print("linux_game_lock_test: " + line)
    print("linux_game_lock_test: %s%s" % ("FAIL" if failures else "pass", "" if works else " (no flock here: two_starts and after_a_kill were not played)"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
