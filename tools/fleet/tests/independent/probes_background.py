"""The background mode (tools/fleet/background.py): nothing of a run is seen or heard, and a run that could be is no pass.

Nothing here can disturb who sits at the PC, also when the mode is broken. The one window ever made is a single pixel, fully transparent, outside every
screen, and it never takes the focus; Windows still calls it visible, which is what the watcher asks. No sound device is opened: where a sound is
needed, the reader of the sound sessions is stood in for. The switch of the PC is never read: each run has a switch file of its own."""
import os
import subprocess
import sys

from prove import Absent, probe

WINDOW = r'''
import ctypes, sys, time
from ctypes import wintypes as wt
u = ctypes.WinDLL("user32", use_last_error=True)
u.OpenDesktopW.restype = u.CreateWindowExW.restype = wt.HANDLE
u.SetThreadDesktop.argtypes = [wt.HANDLE]
u.CreateWindowExW.argtypes = [wt.DWORD, wt.LPCWSTR, wt.LPCWSTR, wt.DWORD] + [ctypes.c_int] * 4 + [wt.HANDLE] * 3 + [ctypes.c_void_p]
u.SetLayeredWindowAttributes.argtypes = [wt.HANDLE, wt.DWORD, ctypes.c_ubyte, wt.DWORD]
u.ShowWindow.argtypes = [wt.HANDLE, ctypes.c_int]
def window(desktop=None, seconds=0.3):
    if desktop and not u.SetThreadDesktop(u.OpenDesktopW(desktop, 0, False, 0x1FF)):
        sys.exit("no desktop %s: error %d" % (desktop, ctypes.get_last_error()))
    made = u.CreateWindowExW(0x08080080, "STATIC", "probe", 0x80000000, -32000, -32000, 1, 1, None, None, None, None)   # NOACTIVATE | LAYERED | TOOLWINDOW, POPUP
    if not made or not u.SetLayeredWindowAttributes(made, 0, 0, 2):
        sys.exit("no window: error %d" % ctypes.get_last_error())
    u.ShowWindow(made, 4)                                                                                                 # SHOWNOACTIVATE
    end = time.time() + seconds
    while time.time() < end:
        time.sleep(0.02)
'''
DRIVER = '''
import sys
sys.path.insert(0, %(fleet)r)
import background
class Silent:
    def __init__(self): pass
    def sessions(self, pids): return []
background.Sound = Silent
%(change)s
sys.exit(background.run([sys.executable, "-X", "utf8", "-I", "-c", %(code)r]))
'''


def run(t, code, change="", env=None):
    """(exit code, what it said) of `code`, a Python text, played in the background mode."""
    if os.name != "nt":
        raise Absent("the background mode is of Windows")
    tool = t.tree / "tools" / "fleet" / "background.py"
    if not tool.is_file():
        raise Absent("tools/fleet/background.py")
    driver = t.work / "driver.py"
    driver.write_text(DRIVER % {"fleet": str(tool.parent), "change": change, "code": code}, encoding="utf-8")
    keep = {k: v for k, v in os.environ.items() if not k.startswith(("NEBULA_", "GALAXY_"))}
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(driver)], capture_output=True, text=True, errors="replace", timeout=60, stdin=subprocess.DEVNULL,
                       env={**keep, "NEBULA_BACKGROUND_SWITCH": str(t.work / "background.on"), **(env or {})}, creationflags=subprocess.CREATE_NO_WINDOW)
    return r.returncode, "exit %d: %s" % (r.returncode, " ".join((r.stdout + r.stderr).split())[-230:])


def broken(name, what, code, **how):
    @probe("background." + name, "broken", "background.run", what)
    def play(t):
        exit_code, said = run(t, code, **how)
        return exit_code == 0, said
    return play


def good(name, what, code, **how):
    @probe("background." + name, "good", "background.run", what)
    def play(t):
        exit_code, said = run(t, code, **how)
        return exit_code == 0, said
    return play


LOUD = "background.Sound.sessions = lambda self, pids: [(p, 1, 0.2) for p in pids]"
good("own-desktop", "a program opens a window in the ordinary way: it opens on the run's own desktop, and the run goes on", WINDOW + "window()")
good("no-window", "a program without any window", "print('done')")
good("silent-session", "a program holds a sound session open and plays nothing (level 0)", "import time; time.sleep(0.6)", change=LOUD.replace("0.2)", "0.0)"))
good("variables", "the run and what it starts know of the mode, and the test extension is told to open no sound device",
     "import os, subprocess, sys; sys.exit(subprocess.run([sys.executable, '-c', \"import os, sys; sys.exit(not (os.environ.get('NEBULA_BACKGROUND') == '1' and "
     "os.environ.get('GALAXY_AUDIO_WAV_DUMP_ONLY') == '1'))\"]).returncode)")
broken("window-on-the-screen", "a program goes to the player's desktop itself and shows a window there", WINDOW + "window('Default', 5)")
broken("window-of-a-grandchild", "the same from a program that the run's program started",
       "import subprocess, sys; subprocess.run([sys.executable, '-c', %r])" % (WINDOW + "window('Default', 5)"))
broken("window-of-an-orphan", "the same, and the program between the two has ended before anybody looked",
       "import subprocess, sys, time; subprocess.run([sys.executable, '-c', %r]); time.sleep(4)" %
       ("import subprocess, sys; subprocess.Popen([sys.executable, '-c', %r])" % (WINDOW + "window('Default', 3)")))
broken("sound", "a session of the run has a level on it", "import time; time.sleep(5)", change=LOUD)
broken("watcher-dies", "the watcher itself fails: nobody looks any more", "import time; time.sleep(5)",
       change="def fails(self, pids): raise ValueError('a fault of the watcher')\nbackground.Sound.sessions = fails")
broken("no-sound-reader", "the sound sessions cannot be read (the service refuses): nobody can say that it is silent", "import time; time.sleep(0.6)",
       change="def fails(self): raise OSError('access denied')\nbackground.Sound.__init__ = fails")
broken("red-run", "the program ends with 3: the mode must hand that on", "import sys; sys.exit(3)")
broken("crashed-run", "the program ends with an access violation", "import os; os._exit(-1073741819)")


@probe("background.direct-without-its-library", "broken", "background.direct", "a tool starts the game itself, and the library that keeps it silent is missing: no start, not a loud one")
def direct(t):
    if not (t.tree / "tools" / "fleet" / "background.py").is_file():
        raise Absent("tools/fleet/background.py")
    background = t.module("tools/fleet/background.py")
    background.QUIET = "a-name-nobody-has.dll"
    try:
        said = background.direct({"NEBULA_BACKGROUND": "1"})
    except FileNotFoundError as refused:
        return False, "refused: %s" % refused
    return True, "started with %s" % said


@probe("background.switched-off-by-a-variable", "broken", "background.on", "the PC's switch is on, and a shell still holds NEBULA_BACKGROUND=0 from earlier: one caller alone is loud")
def opted_out(t):
    if not (t.tree / "tools" / "fleet" / "background.py").is_file():
        raise Absent("tools/fleet/background.py")
    background = t.module("tools/fleet/background.py")
    background.SWITCH = t.work / "background.on"
    background.SWITCH.write_text("{}")
    return not background.on({"NEBULA_BACKGROUND": "0"}), "the run is %s" % ("in the mode" if background.on({"NEBULA_BACKGROUND": "0"}) else "outside it")


@probe("background.switch", "good", "background.on", "the PC's switch is on and nothing else is said")
def switched(t):
    if not (t.tree / "tools" / "fleet" / "background.py").is_file():
        raise Absent("tools/fleet/background.py")
    background = t.module("tools/fleet/background.py")
    background.SWITCH = t.work / "background.on"
    before = background.on({})
    background.SWITCH.write_text("{}")
    return background.on({}) and not before, "before %s, after %s" % (before, background.on({}))


@probe("background.direct-start-hidden", "broken", "wave7_perf_matrix.run_cell", "the speed matrix starts the game itself: without a hidden start the game may switch the display's HDR and drive the "
       "controllers' motors, from any desktop (renderer_d3d12.cpp reconcile_hdr_output, controller_hid.cpp rumble_output_disabled)")
def direct_hidden(t):
    if not (t.tree / "tools" / "fleet" / "background.py").is_file():
        raise Absent("tools/fleet/background.py")
    matrix = t.module("tools/measure/wave7_perf_matrix.py")
    asked = {}

    class Game:
        returncode = 0

        def __init__(self, command, **how):
            asked.update(how, command=command)

        def wait(self, timeout=None):
            return 0
    real = matrix.subprocess
    matrix.subprocess = type("S", (), {"Popen": Game, "run": staticmethod(lambda *a, **k: None), "STDOUT": real.STDOUT, "TimeoutExpired": real.TimeoutExpired,
                                       "STARTUPINFO": getattr(real, "STARTUPINFO", None), "STARTF_USESHOWWINDOW": 1, "SW_HIDE": 0, "DEVNULL": real.DEVNULL, "PIPE": real.PIPE})
    if hasattr(matrix, "background"):
        matrix.background.direct = lambda *a, **k: ["--extension", "quiet"]
    os.environ["NEBULA_BACKGROUND"] = "1"
    try:
        matrix.run_cell(t.work, t.work / "pak", t.work / "out", matrix.CONFIGS[0] if isinstance(matrix.CONFIGS, (list, tuple)) else next(iter(matrix.CONFIGS.values())), "d3d12", t.work / "none", 1.0,
                        say=lambda line: None)
    except Exception as error:  # noqa: BLE001 - what comes after the start is not asked here
        if not asked:
            return False, "no start: %s: %s" % (type(error).__name__, error)
    finally:
        os.environ.pop("NEBULA_BACKGROUND", None)
        matrix.subprocess = real
    info = asked.get("startupinfo")
    hidden = bool(info and info.dwFlags & 1 and info.wShowWindow == 0) or "--hidden" in asked["command"]
    return not hidden, "started %s, %s" % ("hidden" if hidden else "NOT hidden", "silent" if "quiet" in asked["command"] else "with its sound")
