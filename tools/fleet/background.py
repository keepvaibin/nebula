#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""background.py: test runs that nobody at this PC sees or hears.

    background.py on --why TEXT | off | status      for every run through fleet.py, route.py and ctest.ps1 until it is turned off
    background.py run -- COMMAND ...                one command in the background mode, whatever the switch says

What a run in this mode gets:
  a Windows desktop of its own (NebulaTests). What opens there is never on the screen, and takes neither the focus nor the pointer. A crash
  message of Windows is off. Everything the run starts is there too.
  NEBULA_BACKGROUND=1, and GALAXY_AUDIO_WAV_DUMP_ONLY=1, by which the test extension opens no sound device. A tool that starts the game without
  that extension starts it with game(): no sound device, and a hidden start, by which the game leaves the keyboard, the mouse, the controllers'
  motors and the display's HDR alone.
  a watcher over every process of the run, also one whose parent has ended. A window of the run on the player's desktop, or a sound session of
  the run with any level on it, ends the whole run with exit code 96: never a pass. So does a watcher that cannot look. Volumes are read and
  never set, nobody else's session is looked at.
A test that needs a window on the screen (`visible` in its test.json) or a real sound device is put off: luma_test.py says env for it.
The switch is the file plan/background.on. Not Windows: only the two variables.
"""
import argparse
import ctypes
import json
import os
import pathlib
import re
import subprocess
import sys
import threading
import time

HERE = pathlib.Path(__file__).resolve().parent
sys.path.append(str(HERE))                      # at the end: a tool that imports this has modules of its own by the names of ours
import winproc  # noqa: E402

SWITCH = pathlib.Path(os.environ.get("NEBULA_BACKGROUND_SWITCH") or "D:/NebulaWork/plan/background.on")
QUIET = "nebula_quiet.dll"
DESKTOP = "NebulaTests"
SEEN = 96                                       # the exit code of a run that could be seen or heard
LEFT, SETTLE, BLIND = 72, 15.0, 10              # as fleet.py says them: what outlives the run; and the looks in a row that may fail
WINDOWS = os.name == "nt"


def on(env=os.environ):
    """Whether this run must stay in the background: its own variable or the switch, and no variable says no while the switch is there. A self-test
    plays with made programs and must come out the same on any day: it has the mode only when it asks for it."""
    return env.get("NEBULA_BACKGROUND") == "1" or SWITCH.is_file() and not (env.get("NEBULA_SELF_TEST") and not env.get("NEBULA_BACKGROUND_SWITCH"))


def variables():
    return {"NEBULA_BACKGROUND": "1", "GALAXY_AUDIO_WAV_DUMP_ONLY": "1"}


def wrap(command, env=None):
    """`command` as it is started: through `run` when the mode is on and this process is not in it already."""
    env = os.environ if env is None else env
    return [sys.executable, "-X", "utf8", "-I", str(pathlib.Path(__file__).resolve()), "run", "--", *map(str, command)] if WINDOWS and on(env) and not inside() else list(command)


def again():
    """For a tool's `if __name__ == "__main__"`: None when it may go on as it is, else the exit code of the same command played in the mode.
    Never in a main() that others call: it would start their program again."""
    if not WINDOWS or not on() or inside():
        return None
    return run([sys.executable, *subprocess._args_from_interpreter_flags(), *sys.argv])


# Tools that start the game themselves, without the test extension. A copy of one that does not ask direct() would play its sound.
DIRECT = ("wave7_perf_matrix.py", "run_overhaul_gpu_verify.py")


# The game at the place of a command in the one text a shell gets (cmd /c, bash -c, powershell -Command).
IN_A_TEXT = re.compile(r'(?:^|[;&|(\n]|\b(?:start|exec|call|nohup|time)\s)\s*(?:"[^"]*[\\/]|\'[^\']*[\\/]|[^\s"\';&|]*[\\/])?["\']?(nebula(?:d11|vk|test|w8)?\.exe)\b', re.I)


def loud(command, env=os.environ):
    """Why this command may not start in the background mode ("" for nothing). The switch of the PC counts here also in a shell that still holds
    a self-test's variable: that test's own programs are none of the game's."""
    command = list(map(str, command)) if on(env) or SWITCH.is_file() else []
    for part in command:
        if re.search(r"\s", part) and IN_A_TEXT.search(part) and "--extension" not in part and not pathlib.Path(part).is_file():
            return "%s is started by a shell, and would open the sound device: start it with background.game()" % IN_A_TEXT.search(part).group(1)
        name = pathlib.PurePath(part).name.lower()
        if re.fullmatch(r"nebula(d11|vk|test|w8)?\.exe", name) and "--extension" not in command:
            return "%s is started by itself, and would open the sound device: start it with background.game()" % part
        if re.fullmatch(r"lumalink[\w.-]*", name) and "run" in command and (part == command[0] or name.endswith(".exe")):
            return "lumalink run starts the game with its sound on: put off"
        if pathlib.PurePath(part).name in DIRECT:
            try:
                text = pathlib.Path(part).read_text(encoding="utf-8", errors="replace")
            except OSError:
                text = ""
            if "background.game(" not in text:
                return "%s starts the game as a player's start, with its sound, the controllers and the display's HDR. It must start it with background.game()" % part
    return ""


def direct(env=os.environ):
    """The game's arguments for a silent start without the test extension. FileNotFoundError when the quiet extension is not here: no start then."""
    if not on(env):
        return []
    for place in (HERE / QUIET, pathlib.Path("D:/NebulaWork/v2-overhaul/builds/w8-fleet/bin") / QUIET):
        if place.is_file():
            return ["--extension", str(place)]
    raise FileNotFoundError("%s is not here, so this start would open the sound device: not started" % QUIET)


def game(command, env=None, **options):
    """subprocess.Popen of a game that has no test extension. In the mode: silent, and a hidden start."""
    if on():
        command = [*command, *direct()]
        if WINDOWS:
            info = subprocess.STARTUPINFO()
            info.dwFlags, info.wShowWindow = subprocess.STARTF_USESHOWWINDOW, subprocess.SW_HIDE
            options["startupinfo"] = info
        else:
            command += ["--hidden", "1"]
    return subprocess.Popen(command, env=env, **options)


# --- Windows ---------------------------------------------------------------------------------------------------------------------------------

EACH = ctypes.WINFUNCTYPE(ctypes.c_int, ctypes.c_void_p, ctypes.c_void_p) if WINDOWS else None


def api():
    from ctypes import wintypes as wt
    u, k = ctypes.WinDLL("user32", use_last_error=True), ctypes.WinDLL("kernel32", use_last_error=True)
    u.CreateDesktopW.restype = u.GetThreadDesktop.restype = u.OpenInputDesktop.restype = u.OpenDesktopW.restype = u.GetForegroundWindow.restype = wt.HANDLE
    u.CreateDesktopW.argtypes = [wt.LPCWSTR, wt.LPCWSTR, ctypes.c_void_p, wt.DWORD, wt.DWORD, ctypes.c_void_p]
    u.OpenDesktopW.argtypes = [wt.LPCWSTR, wt.DWORD, wt.BOOL, wt.DWORD]
    u.GetThreadDesktop.argtypes = [wt.DWORD]
    u.GetUserObjectInformationW.argtypes = [wt.HANDLE, ctypes.c_int, ctypes.c_void_p, wt.DWORD, ctypes.c_void_p]
    u.EnumDesktopWindows.argtypes = [wt.HANDLE, EACH, ctypes.c_void_p]
    u.GetWindowThreadProcessId.argtypes = [wt.HANDLE, ctypes.c_void_p]
    u.IsWindowVisible.argtypes = u.CloseDesktop.argtypes = [wt.HANDLE]
    k.GetStdHandle.restype = wt.HANDLE
    k.GetStdHandle.argtypes = [wt.DWORD]
    k.WaitForSingleObject.argtypes = [wt.HANDLE, wt.DWORD]
    k.GetExitCodeProcess.argtypes = [wt.HANDLE, ctypes.c_void_p]
    k.CloseHandle.argtypes = [wt.HANDLE]
    return u, k, wt


def desktop_name():
    u, k, wt = api()
    name = ctypes.create_unicode_buffer(128)
    u.GetUserObjectInformationW(u.GetThreadDesktop(k.GetCurrentThreadId()), 2, name, ctypes.sizeof(name), None)
    return name.value


def inside():
    return WINDOWS and desktop_name() == DESKTOP


def start(command, desktop, job):
    """The command's process on that desktop and in that job, with this process's own output: its handle."""
    u, k, wt = api()

    class Startup(ctypes.Structure):
        _fields_ = [("cb", wt.DWORD), ("r", wt.LPWSTR), ("desktop", wt.LPWSTR), ("title", wt.LPWSTR), ("sizes", wt.DWORD * 7), ("flags", wt.DWORD),
                    ("show", wt.WORD), ("cb2", wt.WORD), ("r2", ctypes.c_void_p), ("std", wt.HANDLE * 3)]

    class Process(ctypes.Structure):
        _fields_ = [("process", wt.HANDLE), ("thread", wt.HANDLE), ("pid", wt.DWORD), ("tid", wt.DWORD)]
    info, made = Startup(), Process()
    info.cb, info.desktop, info.flags, info.show = ctypes.sizeof(info), "WinSta0\\" + desktop, 0x101, 0         # STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW, SW_HIDE
    info.std = (wt.HANDLE * 3)(*(k.GetStdHandle(n & 0xFFFFFFFF) for n in (-10, -11, -12)))
    for handle in info.std:
        k.SetHandleInformation(wt.HANDLE(handle), 1, 1)
    line = ctypes.create_unicode_buffer(subprocess.list2cmdline(command))
    if not k.CreateProcessW(None, line, None, None, True, 0x4, None, None, ctypes.byref(info), ctypes.byref(made)):
        raise ctypes.WinError(ctypes.get_last_error())
    if not k.AssignProcessToJobObject(wt.HANDLE(job.handle), wt.HANDLE(made.process)):          # it has not run one instruction yet (CREATE_SUSPENDED)
        k.TerminateProcess(wt.HANDLE(made.process), SEEN)
        raise ctypes.WinError(ctypes.get_last_error())
    k.ResumeThread(wt.HANDLE(made.thread))
    k.CloseHandle(made.thread)
    return made.process


def windows_on_screen(pids):
    """[(pid, title)] of the visible windows of these processes on the desktop the player has. OSError when Windows lets nobody look: nothing
    is known of what is seen there. While the PC is locked, or asks for an administrator, the input is on another desktop that no program may
    open; the player's own is then asked for by its name, as a window on it would be there at the unlock."""
    u, k, wt = api()
    found, screen = [], u.OpenInputDesktop(0, False, 0x41) or u.OpenDesktopW("Default", 0, False, 0x41)     # DESKTOP_READOBJECTS | DESKTOP_ENUMERATE
    if not screen:
        raise OSError("the player's desktop cannot be looked at (error %d)" % ctypes.get_last_error())

    @EACH
    def each(window, _):
        pid = wt.DWORD()
        u.GetWindowThreadProcessId(window, ctypes.byref(pid))
        if pid.value in pids and u.IsWindowVisible(window):
            title = ctypes.create_unicode_buffer(200)
            u.InternalGetWindowText(wt.HWND(window), title, 200)
            found.append((pid.value, title.value))
        return True
    u.EnumDesktopWindows(screen, each, 0)
    u.CloseDesktop(screen)
    return found


class Sound:
    """The sound sessions of this PC: whose they are and how loud they are now. Nothing is set."""

    def __init__(self):
        self.ole = ctypes.OleDLL("ole32")
        self.ole.CoInitializeEx(None, 0)
        self.blind = 0                                                  # looks in a row at which a device did not answer
        self.devices = self.make("{BCDE0395-E52F-467C-8E3D-C4579291692E}", "{A95664D2-9614-4F35-A746-DE8DB63617E6}")

    def guid(self, text):
        out = (ctypes.c_byte * 16)()
        self.ole.CLSIDFromString(ctypes.c_wchar_p(text), ctypes.byref(out))
        return out

    def make(self, kind, face):
        out = ctypes.c_void_p()
        self.ole.CoCreateInstance(ctypes.byref(self.guid(kind)), None, 1, ctypes.byref(self.guid(face)), ctypes.byref(out))
        return out

    @staticmethod
    def call(it, slot, *args, types=()):
        table = ctypes.cast(it, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p)))[0]
        return ctypes.WINFUNCTYPE(ctypes.HRESULT, ctypes.c_void_p, *types)(table[slot])(it, *args)

    def ask(self, it, face):
        out = ctypes.c_void_p()
        self.call(it, 0, ctypes.byref(self.guid(face)), ctypes.byref(out), types=(ctypes.c_void_p, ctypes.c_void_p))
        return out

    def drop(self, it):
        if it:
            table = ctypes.cast(it, ctypes.POINTER(ctypes.POINTER(ctypes.c_void_p)))[0]
            ctypes.WINFUNCTYPE(ctypes.c_ulong, ctypes.c_void_p)(table[2])(it)

    def sessions(self, pids):
        """[(pid, state, level)]: state 1 plays, 0 does not; the level is the session's peak since the last look."""
        P, out, all_of, failed = ctypes.c_void_p, [], ctypes.c_void_p(), False
        self.call(self.devices, 3, 0, 1, ctypes.byref(all_of), types=(ctypes.c_int, ctypes.c_uint, P))                  # EnumAudioEndpoints(eRender, ACTIVE)
        count = ctypes.c_uint()
        self.call(all_of, 3, ctypes.byref(count), types=(P,))
        for n in range(count.value):
            device, manager, every = P(), P(), P()
            try:
                self.call(all_of, 4, n, ctypes.byref(device), types=(ctypes.c_uint, P))
                self.call(device, 3, ctypes.byref(self.guid("{77AA99A0-1BD6-484F-8BC7-2C654C9A9B6F}")), 1, None, ctypes.byref(manager), types=(P, ctypes.c_uint, P, P))
                self.call(manager, 5, ctypes.byref(every), types=(P,))
                many = ctypes.c_int()
                self.call(every, 3, ctypes.byref(many), types=(P,))
                for m in range(many.value):
                    one, two, meter = P(), P(), P()
                    try:
                        self.call(every, 4, m, ctypes.byref(one), types=(ctypes.c_int, P))
                        two = self.ask(one, "{BFB7FF88-7239-4FC9-8FA2-07C950BE9C6D}")
                        pid, state, level = ctypes.c_uint(), ctypes.c_int(), ctypes.c_float()
                        self.call(two, 14, ctypes.byref(pid), types=(P,))
                        if pid.value not in pids:
                            continue
                        self.call(one, 3, ctypes.byref(state), types=(P,))
                        meter = self.ask(one, "{C02216F6-8C67-4B5B-9D00-D008E73E0064}")
                        self.call(meter, 3, ctypes.byref(level), types=(P,))
                        out.append((pid.value, state.value, level.value))
                    except OSError:
                        pass                    # the session went while it was looked at
                    finally:
                        for it in (meter, two, one):
                            self.drop(it)
            except OSError:
                failed = True                   # the device went, or does not answer
            finally:
                for it in (every, manager, device):
                    self.drop(it)
        self.drop(all_of)
        self.blind = self.blind + 1 if failed else 0
        if self.blind >= BLIND:
            raise RuntimeError("a sound device does not say who plays on it")
        return out


def sound_devices():
    return ctypes.WinDLL("winmm").waveOutGetNumDevs()


def run(command, every=0.2, say=lambda text: print(text, file=sys.stderr, flush=True)):
    """The command's exit code, or SEEN."""
    if not WINDOWS:
        return subprocess.run(command, env={**os.environ, **variables()}).returncode
    u, k, wt = api()
    os.environ.update(variables())
    k.SetErrorMode(0x8003)                                              # what it starts takes this over: no message box of Windows at a crash
    desk = u.CreateDesktopW(DESKTOP, None, None, 0, 0x10000000, None)   # GENERIC_ALL; the same one when it is there already
    if not desk:
        say("background: no desktop of its own (error %d): not started" % ctypes.get_last_error())
        return SEEN
    job = winproc.Job()
    try:
        process = start(command, DESKTOP, job)
    except OSError as error:
        say("background: %s could not be started: %s" % (command[0], error))
        return 127
    trouble, done, looks = [], threading.Event(), [0, 0]

    def guard():
        try:
            look()
        except Exception as error:                                      # nobody watches any more: the run may not go on
            trouble.append("the watcher failed: %s: %s" % (type(error).__name__, error))
            job.stop()

    def look():
        try:
            sound = Sound()
        except OSError:
            if sound_devices():
                raise RuntimeError("the sound sessions cannot be read")
            sound = None                                                # a PC without sound
        unseen = 0
        while not done.wait(every):
            mine = {p for p, _ in job.running()}
            try:
                seen, unseen = windows_on_screen(mine), 0
            except OSError:
                seen, unseen = [], unseen + 1                           # a moment's refusal is none; a lasting one is a watcher that cannot look
                if unseen >= BLIND:
                    raise
            heard = [s for s in sound.sessions(mine)] if sound else []
            looks[0] += 1
            looks[1] = max(looks[1], len(heard))
            loud = [s for s in heard if s[1] == 1 and s[2] > 0.0]
            if seen or loud:
                trouble.append("a window on the player's desktop: %s" % seen if seen else "sound from %s" % ["pid %d, level %.4f" % (p, v) for p, _, v in loud])
                job.stop()
                return
    watcher = threading.Thread(target=guard, daemon=True)
    watcher.start()
    while k.WaitForSingleObject(process, 200) == 0x102:
        pass
    code = wt.DWORD()
    k.GetExitCodeProcess(process, ctypes.byref(code))
    until = time.monotonic() + SETTLE                                   # what it started is watched to its end too
    while not trouble and job.running() and time.monotonic() < until:
        time.sleep(0.05)
    done.set()
    watcher.join(5)
    left = job.stop()
    job.close()
    k.CloseHandle(process)
    if trouble:
        say("background: ENDED, it could be seen or heard: " + trouble[0])
        return SEEN
    if looks[1]:
        say("background: %d silent sound session(s) were open" % looks[1])
    if left:
        say("background: ended what the run left behind: %s" % ", ".join("%s %d" % (n, p) for p, n in left))
    return ctypes.c_int32(code.value).value or (LEFT if left else 0)    # signed: sys.exit keeps a crash's number so


def main(argv=None):
    p = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = p.add_subparsers(dest="what", required=True)
    sub.add_parser("on").add_argument("--why", default="")
    sub.add_parser("off").add_argument("--why", default="")
    sub.add_parser("status")
    sub.add_parser("prefix", help="what stands before a command line in the mode, for a script; nothing when it is off")
    sub.add_parser("run").add_argument("command", nargs=argparse.REMAINDER)
    args = p.parse_args(argv)
    if args.what == "run":
        command = args.command[1:] if args.command[:1] == ["--"] else args.command
        if not command:
            p.error("no command after --")
        return run(command)
    if args.what == "prefix":
        print(subprocess.list2cmdline(wrap([])))
        return 0
    if args.what == "on":
        aside = SWITCH.with_suffix(".part%d" % os.getpid())
        aside.write_text(json.dumps({"since": time.strftime("%Y-%m-%d %H:%M"), "why": args.why}) + "\n", encoding="utf-8")
        os.replace(aside, SWITCH)
    elif args.what == "off":
        SWITCH.unlink(missing_ok=True)
    print("background: %s" % ("ON: " + SWITCH.read_text(encoding="utf-8").strip() if SWITCH.is_file() else "off"))
    return 0


if __name__ == "__main__":
    sys.exit(main())
