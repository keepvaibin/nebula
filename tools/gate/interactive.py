"""interactive.py: a person playing Nebula on this PC has its graphics card before any scheduled job (Revision 3, P0).

    python -X utf8 -I tools/gate/interactive.py [--plan D:/NebulaWork/plan]      says whether a session holds the card now (exit 0: free,
                                                                                  3: held), and what holds it

On 18 December a scheduled 4K tracer run (fleet, agent 2) shared the RTX 5090 with the owner's own play of a candidate for two minutes:
the owner's game started by double-click held no lock, so no scheduled job could see it. A session holds the card on either sign:

  the owner's reservation   D:/NebulaWork/plan/owner-gpu.lock, made by tools/fleet/owner_play.py before the game starts and renewed
                            (holder.json "renewed") every RENEW seconds until the game ends. It holds while its launcher runs (the same
                            process: its start time is in the file) and was renewed within STALE seconds.
  a game nobody scheduled   a running Nebula game with a visible window on the player's desktop that no lock holder started. A game is
                            known by its program's version resource (OriginalFilename Nebula.exe, NebulaVk.exe, NebulaD11.exe or
                            NebulaTest.exe), so a renamed copy counts; scheduled games run on a desktop of their own (fleet/background.py)
                            or below the holder of gate.lock, measure.lock, measure-phase.lock or build.lock, and do not.

While a session holds the card, leases.py grants no `gpu` lock, gate.py takes no gate lock, fleet.py suspends a running `gpu` job's
processes and the harness (luma_test.py) suspends its game; all go on when the session ends. Nothing here ends any process, the
owner's least of all. The CPU and the other machines are not held.

The scan of running games is made for the live plan folder only (a test names its own, where the reservation alone counts), never
inside a self-test (NEBULA_SELF_TEST=1), and only on Windows.
"""
import argparse
import json
import os
import pathlib
import sys
import time

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parent))
import lockholder  # noqa: E402

PLAN = "D:/NebulaWork/plan"
RESERVATION = "owner-gpu.lock"
RENEW = 5.0          # seconds between the launcher's renewals
STALE = 30.0         # a reservation not renewed for this long holds nothing (its launcher is stuck or gone)
GAMES = ("nebula.exe", "nebulavk.exe", "nebulad11.exe", "nebulatest.exe")
SCHEDULED = ("gate.lock", "measure.lock", "measure-phase.lock", "build.lock")
LOOK_EVERY = 1.0     # owner_session's answer is kept this long (a process scan costs some milliseconds)


def process_alive(pid):
    if os.name != "nt":
        try:
            os.kill(pid, 0)
        except ProcessLookupError:
            return False
        except OSError:
            return True
        return True
    import ctypes
    from ctypes import wintypes as wt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = wt.HANDLE
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.POINTER(wt.DWORD)]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    handle = k32.OpenProcess(0x1000, False, pid)
    if not handle:
        return ctypes.get_last_error() != 87  # ERROR_INVALID_PARAMETER: no such process; a refusal is a running process
    try:
        code = wt.DWORD(0)
        return not k32.GetExitCodeProcess(handle, ctypes.byref(code)) or code.value == 259
    finally:
        k32.CloseHandle(handle)


# The owner's reservation ---------------------------------------------------------------------------------------------------------


def reservation_path(plan):
    return pathlib.Path(plan) / RESERVATION


def read_reservation(plan):
    """holder.json of the reservation folder, or None when there is none (or it cannot be read yet: it appears whole, see write)."""
    try:
        return json.loads(lockholder.read_shared(reservation_path(plan) / "holder.json").decode("utf-8"))
    except (OSError, ValueError):
        return None


def reservation(plan, now=None, alive=process_alive, started=lockholder.process_started):
    """The reservation's words while it holds (its launcher runs, from the start it wrote, and renewed it within STALE), else None. A
    folder with no readable holder.json holds (a launcher that is writing it), for STALE seconds after the folder was made."""
    lock = reservation_path(plan)
    if not lock.is_dir():
        return None
    now = time.time() if now is None else now
    facts = read_reservation(plan)
    if facts is None:
        try:
            made = lock.stat().st_mtime
        except OSError:
            return None
        return "the owner's reservation being made" if now - made <= STALE else None
    pid, since = facts.get("launcher_pid"), facts.get("launcher_since")
    if not isinstance(pid, int) or not alive(pid):
        return None
    if since is not None and started(pid) not in (None, since):
        return None             # the number was given again to another process
    if now - float(facts.get("renewed", 0)) > STALE:
        return None
    game = facts.get("game_pid")
    return "the owner's session%s (%s)" % (" with game pid %s" % game if game else "", facts.get("program", "?"))


def write_reservation(plan, facts):
    """Writes holder.json whole (aside, then renamed over the old one; again while a reader that does not share has it open)."""
    lock = reservation_path(plan)
    aside = lock / ("holder.json.%d.part" % os.getpid())
    with open(aside, "w", encoding="utf-8", newline="\n") as f:
        f.write(json.dumps(facts, indent=1) + "\n")
        f.flush()
        os.fsync(f.fileno())
    lockholder.again(lambda: os.replace(aside, lock / "holder.json"))


# Games nobody scheduled ------------------------------------------------------------------------------------------------------------

_names = {}     # (pid, start) -> whether the program is a Nebula game


def _image(pid):
    """The full path of process `pid`'s program, or None."""
    import ctypes
    from ctypes import wintypes as wt
    k32 = ctypes.WinDLL("kernel32", use_last_error=True)
    k32.OpenProcess.restype = wt.HANDLE
    k32.OpenProcess.argtypes = [wt.DWORD, wt.BOOL, wt.DWORD]
    k32.QueryFullProcessImageNameW.argtypes = [wt.HANDLE, wt.DWORD, wt.LPWSTR, ctypes.POINTER(wt.DWORD)]
    k32.CloseHandle.argtypes = [wt.HANDLE]
    handle = k32.OpenProcess(0x1000, False, pid)
    if not handle:
        return None
    try:
        size = wt.DWORD(1024)
        out = ctypes.create_unicode_buffer(size.value)
        return out.value if k32.QueryFullProcessImageNameW(handle, 0, out, ctypes.byref(size)) else None
    finally:
        k32.CloseHandle(handle)


def original_filename(path):
    """The program's version resource's OriginalFilename (any of its languages), lower case; "" when it has none."""
    import ctypes
    from ctypes import wintypes as wt
    ver = ctypes.WinDLL("version", use_last_error=True)
    ver.GetFileVersionInfoSizeW.argtypes = [wt.LPCWSTR, ctypes.POINTER(wt.DWORD)]
    ver.GetFileVersionInfoW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.DWORD, ctypes.c_void_p]
    ver.VerQueryValueW.argtypes = [ctypes.c_void_p, wt.LPCWSTR, ctypes.POINTER(ctypes.c_void_p), ctypes.POINTER(wt.UINT)]
    size = ver.GetFileVersionInfoSizeW(path, None)
    if not size:
        return ""
    block = ctypes.create_string_buffer(size)
    if not ver.GetFileVersionInfoW(path, 0, size, block):
        return ""
    at, length = ctypes.c_void_p(), wt.UINT()
    languages = []
    if ver.VerQueryValueW(block, "\\VarFileInfo\\Translation", ctypes.byref(at), ctypes.byref(length)) and length.value >= 4:
        words = ctypes.cast(at, ctypes.POINTER(wt.WORD))
        languages = ["%04x%04x" % (words[2 * i], words[2 * i + 1]) for i in range(length.value // 4)]
    for language in languages + ["040904b0", "040904e4"]:
        if ver.VerQueryValueW(block, "\\StringFileInfo\\%s\\OriginalFilename" % language, ctypes.byref(at), ctypes.byref(length)) \
                and length.value:
            return ctypes.wstring_at(at, length.value).rstrip("\0").strip().lower()
    return ""


def is_game(pid, name, started=lockholder.process_started, image=_image, original=original_filename):
    """Whether process `pid` (program file `name`) runs a Nebula game: its program's OriginalFilename is a game's, whatever the file is
    called now. A program that cannot be read is judged by its file name."""
    key = (pid, started(pid))
    if key not in _names:
        path = image(pid)
        found = original(path) if path else ""
        _names[key] = (found or (name or "").lower()) in GAMES
        if len(_names) > 4096:
            _names.clear()
    return _names[key]


def visible_windows():
    """The process ids with a visible top-level window on the player's desktop, or None when it cannot be looked at (a locked PC still
    has its player's desktop, asked for by its name)."""
    import ctypes
    from ctypes import wintypes as wt
    u = ctypes.WinDLL("user32", use_last_error=True)
    u.OpenInputDesktop.restype = wt.HANDLE
    u.OpenDesktopW.restype = wt.HANDLE
    u.OpenDesktopW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.BOOL, wt.DWORD]
    u.GetWindowThreadProcessId.argtypes = [wt.HWND, ctypes.POINTER(wt.DWORD)]
    u.IsWindowVisible.argtypes = [wt.HWND]
    u.CloseDesktop.argtypes = [wt.HANDLE]
    each_type = ctypes.WINFUNCTYPE(wt.BOOL, wt.HWND, wt.LPARAM)
    u.EnumDesktopWindows.argtypes = [wt.HANDLE, each_type, wt.LPARAM]
    screen = u.OpenInputDesktop(0, False, 0x41) or u.OpenDesktopW("Default", 0, False, 0x41)
    if not screen:
        return None
    found = set()

    def each(window, _):
        pid = wt.DWORD()
        u.GetWindowThreadProcessId(window, ctypes.byref(pid))
        if u.IsWindowVisible(window):
            found.add(pid.value)
        return True
    callback = each_type(each)
    try:
        u.EnumDesktopWindows(screen, callback, 0)
    finally:
        u.CloseDesktop(screen)
    return found


def scheduled_pids(plan, tree):
    """The processes below the holders of the scheduled locks (SCHEDULED) in `plan`: their games are scheduled work."""
    out = set()
    for name in SCHEDULED:
        text = lockholder.line(pathlib.Path(plan) / name) if (pathlib.Path(plan) / name).is_dir() else ""
        pid = lockholder.parse(text)[0] if text else None
        if pid is not None:
            out.update(tree([pid]))
    return out


def unscheduled_games(plan, exclude=(), processes=None, windows=visible_windows, tree=None, game=is_game):
    """[(pid, name)] of running Nebula games with a visible window on the player's desktop that no scheduled lock holder started and
    that are not in `exclude`. None when the processes or the desktop cannot be read (then nothing is known: the caller says so)."""
    if processes is None or tree is None:
        import yielding
        if processes is None:
            rows = yielding._snapshot(2, yielding._process_fields)
            processes = None if rows is None else [(r["th32ProcessID"], r["szExeFile"]) for r in rows]
        tree = tree or yielding.tree_pids
    if processes is None:
        return None
    shown = windows()
    if shown is None:
        return None
    candidates = [(pid, name) for pid, name in processes if pid in shown and pid not in exclude and game(pid, name)]
    if not candidates:
        return []
    ours = scheduled_pids(plan, tree)
    return [(pid, name) for pid, name in candidates if pid not in ours]


def live_plan(plan):
    try:
        return pathlib.Path(plan).resolve() == pathlib.Path(PLAN).resolve()
    except OSError:
        return False


_kept = {}


def owner_session(plan=PLAN, exclude=(), scan=None, now=None, games=unscheduled_games, clock=time.monotonic):
    """Why the card is the interactive session's now, or "" when no session holds it. `exclude`: processes of the caller's own run (a visible
    test's own game), or a function giving them, called only when games are looked at. `scan`: whether running games are looked at
    (default: the live plan folder, on Windows, outside a self-test)."""
    key = (str(plan), id(exclude) if callable(exclude) else tuple(sorted(exclude)), scan)
    at = clock()
    kept = _kept.get(key)
    if kept is not None and at - kept[0] < LOOK_EVERY and now is None:
        return kept[1]
    why = reservation(plan, now=now) or ""
    if not why:
        if scan is None:
            scan = os.name == "nt" and os.environ.get("NEBULA_SELF_TEST") != "1" and live_plan(plan)
        if scan:
            found = games(plan, tuple(exclude()) if callable(exclude) else exclude)
            if found:
                pid, name = found[0]
                why = "an interactive Nebula game nobody scheduled (%s pid %d%s)" % (name, pid, ", and %d more" % (len(found) - 1)
                                                                                    if len(found) > 1 else "")
    _kept[key] = (at, why)
    return why


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    p.add_argument("--plan", default=PLAN)
    args = p.parse_args(argv)
    why = owner_session(args.plan)
    print("held: " + why if why else "free: no interactive session holds the graphics card")
    return 3 if why else 0


if __name__ == "__main__":
    sys.exit(main())
