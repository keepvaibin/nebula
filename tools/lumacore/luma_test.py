"""luma_test.py: the proof harness's runner (docs/modding/how-tos/testing-a-mod.md). Python 3, standard library.

    luma_test.py run <test folder | suite.json> --bin <folder> [--renderer r] [--work <folder>] [--who F|G]
                 [--module hooks|plain] [--gpu vendor:device:subsystem] [--extension <file>] [--half <file>]
                 [--pak <game.pak>] [--pak-for RMGP01=<game.pak> ...]
    luma_test.py refs <test folder> --run <run folder> --looked

`run` reads each test strictly, gives it a private run folder, installs the game half first and then the test's mods,
starts the game hidden and silent with the plan for the host half (tools/test_driver/extension/harness.cpp), waits,
checks the run's files against the test's `expect` and the checks every test has, and writes result.json (its "kind":
pass, fail, tool or env, kind_of below). One line per test and renderer; exit 0 only when every verdict is `pass`, 3 when
the machine is not fit to start (the run lock is held, the device does not answer) and no result is written. A test with a "disc" (RMGE01, RMGP01, RMGJ01 or RMGK01: one that
needs that release's languages or files) runs on --pak when that pak is of its disc, else on the pak --pak-for (or
LUMA_TEST_PAKS, DISC=path joined by the path separator) names for it, else its verdict is `not-run`, naming the disc.

`refs` writes a run's pictures as the references a test names, after the person running it has looked at them.

The bin folder holds Nebula.exe (and NebulaVk.exe for Vulkan), smg_game.dll (and smg_game_plain.dll, which
the game loads when no mod has code), nebula_test_extension.dll and luma-test.dll (the game half) unless --extension
and --half name them elsewhere, nebula_import.dll (a refusal's words; without it the game gives codes) and
nebula-import.exe, pak.path (or --pak), dxc/, and smg_game.luma-placement.json (the placement facts a stage patch's
arguments by name need), at its top or in its luma/ folder. An installed version folder of Nebula is such a bin folder
without the test parts: the game ships none (tools/release_check.ps1). LumaLink's `test` runs this runner from its test
kit (tools/test_driver/test_kit.py) with the kit's extension, the game half it builds from the kit's luma_test.c
against the installed game's SDK, and --pak with the installed game.pak.
Nothing outside the work folder is written but the run's own files.
On Linux (the container suite) the same with the platform's names: nebula (Vulkan only: give --renderer
vulkan), libsmg_game.so (and libsmg_game_plain.so), libnebula_test_extension.so, luma-test.so, libnebula_import.so and
nebula-import; the mods' code is code/linux-x64/mod.so, and the game runs on whatever X display DISPLAY names (a
virtual one in the container).
On macOS the same with the app's files taken out of Nebula.app: Nebula (Metal only: give --renderer metal),
libsmg_game.dylib (and libsmg_game_plain.dylib) and the three .metallib files of its Resources, which a program outside
an app reads from its own folder; libnebula_test_extension.so and luma-test.dylib; no importer library, since the
importer is linked into the program (platform/apple/metal.cmake). The mods' code is code/macos-arm64/mod.dylib.
"""
import argparse
import concurrent.futures
import datetime
import decimal
import hashlib
import json
import math
import os
import pathlib
import platform
import re
import shutil
import socket
import struct
import subprocess
import sys
import time
import traceback
import zlib

RUNNER_VERSION = "1.0"
HARNESS = 1
TREE = pathlib.Path(__file__).resolve().parents[2]
CAPABILITIES = TREE / "tools" / "lumacore" / "capabilities.json"


def gate_module(name):
    """tools/gate/<name>.py or tools/fleet/<name>.py, the source tree's own run control (the speed measure's wait, the self-test guard, the
    measurement lock), or None in the test kit Nebula ships beside the game, which has no tools/gate (MODQA-020)."""
    import importlib
    tools = pathlib.Path(__file__).resolve().parents[1]
    folder = next((f for f in (tools / "gate", tools / "fleet") if (f / (name + ".py")).is_file()), None)
    if folder is None:
        return None
    sys.path.insert(0, str(folder))
    try:
        return importlib.import_module(name)
    finally:
        sys.path.remove(str(folder))
GAME_HALF_ID = "luma-test"
# The platform the runner drives: its game by renderer, its game module, test extension, importer (library and program)
# and game half by file name, and where a mod's code lies (luma.md 6: code/<platform>/mod.<ending>).
HOSTS = {
    "Windows": {"platform": "windows-x64", "exes": {"d3d12": "Nebula.exe", "vulkan": "NebulaVk.exe", "d3d11": "NebulaD11.exe"},
                "game": "smg_game.dll", "plain": "smg_game_plain.dll", "extension": "nebula_test_extension.dll", "importer": "nebula_import.dll",
                "importer_exe": "nebula-import.exe", "half": "luma-test.dll", "ending": ".dll"},
    "Linux": {"platform": "linux-x64", "exes": {"vulkan": "nebula"}, "game": "libsmg_game.so", "plain": "libsmg_game_plain.so",
              "extension": "libnebula_test_extension.so", "importer": "libnebula_import.so",
              "importer_exe": "nebula-import", "half": "luma-test.so", "ending": ".so"},
    # The importer is in the program; the Metal libraries go beside the run's copy of it, out of the app.
    "Darwin": {"platform": "macos-arm64" if platform.machine() == "arm64" else "macos-x64", "exes": {"metal": "Nebula"},
               "game": "libsmg_game.dylib", "plain": "libsmg_game_plain.dylib", "extension": "libnebula_test_extension.so",
               "importer": None, "importer_exe": "nebula-import", "half": "luma-test.dylib", "ending": ".dylib",
               "beside": ("programs_2_4.metallib", "programs_3_0.metallib", "utility.metallib")},
}
HOST = HOSTS.get(platform.system(), HOSTS["Windows"])
HOST["code"] = "code/%s/mod%s" % (HOST["platform"], HOST["ending"])
# The system a check's "systems" names (read_expect): the platform's first part.
SYSTEMS = {"windows", "linux", "macos", "android", "ios"}
# The sanitizers a test build can have (build_windows.ps1 -Sanitize; the bin folder's sanitize.txt names them).
SANITIZERS = {"address", "undefined", "thread"}
HOST_SYSTEM = HOST["platform"].split("-")[0]


def library_in(pattern):
    """A log pattern's {library}: a mod library's file name on this system (mod.dll, mod.so, mod.dylib), as a regex."""
    return pattern.replace("{library}", re.escape("mod" + HOST["ending"]))


EXES = HOST["exes"]
# A controller's buttons by place and a mouse's, as the steps "controller" and "mouse" hold them.
PAD_BUTTONS = {"UP", "DOWN", "LEFT", "RIGHT", "START", "BACK", "LS", "RS", "LB", "RB", "HOME", "SOUTH", "EAST", "WEST", "NORTH"}
PAD_KINDS = {"xbox", "nintendo", "playstation"}
MOUSE_BUTTONS = {"LEFT", "RIGHT", "MIDDLE"}
BUTTONS = {"A", "B", "Z", "C", "PLUS", "MINUS", "ONE", "TWO", "HOME", "UP", "DOWN", "LEFT", "RIGHT"}
# "home": a controller's HOME button as the host's menus take it (it closes the HOME menu; {"hold": ["HOME"]} is the
# game's Wii remote, which opens it from the game but never reaches the host's menu).
KEYS = {"up", "down", "left", "right", "enter", "esc", "tab", "space", "backspace", "home", "f2"}
# Each of Nebula's 14 languages by its own name (runtime_settings.h kTextLanguages), never one the system's region picks.
LANGUAGES = {
    "UsEnglish": "english_us", "EuEnglish": "english_uk", "UsFrench": "french_canada", "EuFrench": "french_france",
    "UsSpanish": "spanish_latin_america", "EuSpanish": "spanish_spain", "EuGerman": "german", "EuItalian": "italian",
    "EuDutch": "dutch", "UsPortuguese": "portuguese", "JpJapanese": "japanese", "KrKorean": "korean",
    "CnSimpChinese": "simp_chinese", "TwTradChinese": "trad_chinese",
}
FORMS = {"normal", "rainbow", "fire", "ice", "bee", "spring", "boo", "flying", "tornado"}
# The parameter types the game half passes (tools/test_driver/luma_test/luma_test.c do_call).
CALL_TYPES = {"f32", "float", "f64", "double", "s32", "int", "u32", "u16", "s16", "u8", "s8", "bool", "const char *",
              "const Vec3f &", "const TVec3f &", "Vec3f *", "const Vec3f *", "Vec3f", "TVec3f", "LiveActor *",
              "const LiveActor *", "NameObj *", "const NameObj *", "MarioActor *"}
# The result types it takes (luma_test.c kResults); any other pointer is taken as "is there one". Any other type (an
# enum, s64, a struct by value) is refused: it could be wider than the game half's result or read as the wrong bytes.
RESULT_TYPES = {"void", "f32", "float", "f64", "double", "s32", "int", "u32", "u16", "s16", "u8", "s8", "bool",
                "const char *", "Vec3f *", "const Vec3f *", "TVec3f *", "const TVec3f *", "Vec3f", "TVec3f"}
# H-5: the longest line the game half takes, in bytes (its end not counted), and the most words of a line; a call's
# arguments are its tab-separated words (luma_test.c LINE_BYTES, LINE_WORDS).
LINE_BYTES = 1023
LINE_WORDS = 16
VEC_TYPES = {"const Vec3f &", "const TVec3f &", "Vec3f *", "const Vec3f *", "Vec3f", "TVec3f"}
OBJECT_TYPES = {"LiveActor *", "const LiveActor *", "NameObj *", "const NameObj *", "MarioActor *"}
READ_TYPES = {"f32", "s32", "u32", "u16", "s16", "u8", "bool", "TVec3f", "Vec3f", "const char *"}
FACT_OPS = {"is", "is_not", "less", "at_most", "more", "at_least", "near", "far", "exists", "absent", "has", "count",
            "rises_at_most"}
# rises_at_most: how much a number a run writes again and again (process.memory's bytes, a counter) grew, the lowest of
# its last writes less the lowest of its first, at most VALUE: each end is a quarter of the writes, at least RISE_WRITES
# (the lowest: a sample taken in a passing peak counts for nothing, and a quarter holds the low of a swing that lasts
# seconds, such as the renderer's lists in flight moving by a store; growth all through the run still shows, as
# about three quarters of it). A check of the whole run (expect); it needs 2 * RISE_WRITES writes.
RISE_WRITES = 3


def rise_of(numbers):
    """rises_at_most's rise: the lowest of the last quarter of `numbers` less the lowest of the first quarter (at
    least RISE_WRITES each)."""
    k = max(RISE_WRITES, len(numbers) // 4)
    return min(numbers[-k:]) - min(numbers[:k])
# Revision 6: the host's Settings pages by name, lower case, as the Settings screen's own list keeps
# them (runtime/src/ui/native_settings.cpp kNativeSettingsTabNames), and the number the host opens each by. "advanced"
# is shown in test builds and dev mode only; elsewhere the host opens "display" for it.
SETTINGS_PAGES = {"display": 0, "graphics": 1, "controls": 2, "audio": 3, "general": 4, "mods": 5, "system": 6,
                  "advanced": 7, "accessibility": 8}
# A menu step (runtime/include/galaxy/ui/menu_steps.h) has no frame: it runs after the steps before it, as soon as the menu
# shows what it needs, also while the menu holds the game's start. It waits this long of real time, or its limit_ms.
MENU_LIMIT_MS = 4000
MENU_LIMIT_MOST_MS = 10000
# Where a menu step can wait for the menu to be (menu_steps.cpp kWindows, kScreens, kPages).
MENU_SCREENS = {"leave", "joy_con", "arrange", "keep_display", "restart", "download", "mod_question", "benchmark", "calibration",
                "capture", "text", "mod_offer", "mod_install", "import_result", "mod_crash", "mod_common", "consent", "mod_log",
                "mod_page", "importing", "save_ask", "save_writing", "mod_stack", "mod_link", "mod_download"} | set(SETTINGS_PAGES)
# Nebula's own words (localization/NebulaText.tsv), where a test names a row or a button by its id.
TEXT_TABLE = pathlib.Path(__file__).resolve().parents[2] / "localization" / "NebulaText.tsv"
# Revision 6: a mod's own fact is mod.<id>.<key>; the id is luma.md's (3 to 64 of a-z 0-9 - .,
# no "..", no trailing "."), the key [a-z0-9_]+, split at the last dot.
MOD_ID = re.compile(r"[a-z0-9.-]{3,64}(\+[a-z0-9.-]{3,64})?")  # a modpack's member runs as "<pack id>+<mod id>"
MOD_KEY = re.compile(r"[a-z0-9_]+")
# Revision 6: an object by name or by class, the n-th live one.
OBJECT_REF = re.compile(r"(object:[^\s#]+|class:[^\s#]+)#\d+")


class HarnessError(Exception):
    """The runner's own problem or a malformed test: verdict `harness-error`."""


# The kind of result each verdict is (docs/plan/04-GATE-AND-MAIN.md section 9), the one place a test's kind is decided:
#   fail  the game or the change is wrong: everything seen once the game has started (a crash, a game that completed no
#         step for HANG_SECONDS while its process lived (hung), a run that reached its limit with the game in a pause
#         that ended or never stepped (timeout), a run that reached its limit and did not reach its end although the
#         game ran at 80% of full speed or more (not-reached), an exit code other than 0, a check of the test that did
#         not hold), and a game half's own stop (harness.stop) other than pass;
#   tool  the test tool broke: a test or file the runner itself must provide could not be read (harness-error), a run it
#         could not set up or start (setup-failed), an exception of the runner's own, a picture or report the game writes at
#         its exit that was not there OUTPUT_SECONDS after the game ended (output-missing), the tablet's exit record that
#         never came (no-exit-record);
#   env   the machine was not fit: the disc's game not given, the device gone, the drive full (not-run, device-lost), a run
#         that reached its time limit while the game ran at under 80% of full speed (too-slow: the gate runs it again alone,
#         tools/gate/kinds.py Settler; alone it is a flake if it passes, a fail if it is too slow again).
# No verdict depends on how long something took (docs/plan/04-GATE-AND-MAIN.md, "Time limits in the test runner").
# result.json carries it as "kind"; the gate reads it from there (tools/gate/kinds.py). The gate may change a fail to
# flake or main afterwards, and a pass whose result names a first play with a fault of the tool's ("retried", RETRIED below) to
# flake; it never changes another pass, tool or env.
KINDS = {"pass": "pass", "fail": "fail", "crashed": "fail", "timeout": "fail", "hung": "fail", "not-reached": "fail",
         "harness-error": "tool",
         "setup-failed": "tool", "output-missing": "tool", "no-exit-record": "tool", "not-run": "env", "device-lost": "env",
         "too-slow": "env"}

# The three lengths of time a verdict is judged by, all counted from the game's own step lines (Progress below):
# no step for HANG_SECONDS while the game's process lives is a hang (fail); a pause of more than STALL_SECONDS and less
# than that is written into the result as a stall line and counted, not a failure; what the game writes at its exit (the
# pictures a test asked for, the loss report) is waited for up to OUTPUT_SECONDS.
HANG_SECONDS = 120.0
STALL_SECONDS = 10.0
OUTPUT_SECONDS = 60.0
STOOD_SLACK = 5.0  # stalls_in: how far after the step read at a suspension its gap may begin
# The game takes 60 steps a second (galaxy/game_step.h kGameStepsPerSecond). A run that reaches its time limit with its end
# not reached is judged by how much game time it got: at FULL_SPEED_SHARE of full speed or more the machine was not the
# reason (not-reached, fail); under it the run is too-slow, which the gate runs again alone.
GAME_STEPS_PER_SECOND = 60.0
FULL_SPEED_SHARE = 0.8


def kind_of(verdict):
    return KINDS.get(verdict, "fail")


class EnvRefused(Exception):
    """The run could not start because the machine is not fit (the device does not answer, a lock is held): the runner
    ends with exit code ENV_EXIT and writes no result; the gate reads that as kind env."""


# Exit codes of `run`: 0 every test passed, 1 a test did not, ENV_EXIT the machine was not fit.
ENV_EXIT = 3


PLACES = "LUMA_TEST_PLACES"        # 127.0.0.1:<port>/<key>: where the gate gives out the places of the game copies
USUAL_TIMES, USUAL_LEAST = 3.0, 15.0        # a test's limit under the gate: so many times its usual time, at least so many seconds


def places_line(where):
    """(a connection to the gate's places, the key to say on it)."""
    address, _, key = where.partition("/")
    host, _, port = address.rpartition(":")
    link = socket.create_connection((host, int(port)), timeout=60)
    link.settimeout(None)
    return link, key


class Place:
    """The place of one game start among those the gate gives out (tools/gate/places.py), held from just before the start to the game's
    end. Without a gate (no LUMA_TEST_PLACES) there is none to take and nothing to wait for. The connection is the place: a runner that
    ends in any way gives it back."""

    def __init__(self, test, renderer):
        self.usual, self.link, self.line = None, None, None
        where = os.environ.get(PLACES)
        if not where:
            return
        folder = pathlib.Path(test["folder"])
        try:
            self.link, key = places_line(where)
            self.line = self.link.makefile("rwb")
            self.say({"key": key, "renderer": renderer, "build": os.environ.get("LUMA_TEST_BUILD", ""),
                      "check": os.environ.get("LUMA_TEST_CHECK", ""),
                      "test": "%s%s/%s" % (os.environ.get("LUMA_TEST_ORIGIN", ""), folder.parent.name, folder.name)})
            answer = json.loads(self.line.readline() or b"{}")
        except (OSError, ValueError) as error:
            self.close()
            raise EnvRefused("the gate's places did not answer: %s" % error) from error
        if answer.get("go") is not True:
            self.close()
            raise EnvRefused("the game was not started: %s" % answer.get("why", "the gate's places are closed"))
        self.usual = answer.get("usual")

    def say(self, what):
        self.line.write(json.dumps(what).encode("utf-8") + b"\n")
        self.line.flush()

    def started(self, pid):
        """The game runs: the gate reads what this process holds instead of guessing it."""
        if self.line is not None:
            try:
                self.say({"pid": pid})
            except OSError:
                pass        # the gate ended: it ends this runner too

    def limit(self, most):
        """The run's time limit: `most`, the test's own, or less where the gate knows the test's usual time."""
        return min(most, max(USUAL_LEAST, USUAL_TIMES * self.usual)) if isinstance(self.usual, (int, float)) else most

    def close(self):
        for part in (self.line, self.link):
            try:
                if part is not None:
                    part.close()
            except OSError:
                pass

    def __enter__(self):
        return self

    def __exit__(self, *exc):
        self.close()


def drive_full(error):
    """Whether an OSError says the drive has no room (ENOSPC, or Windows' ERROR_DISK_FULL and ERROR_HANDLE_DISK_FULL)."""
    return isinstance(error, OSError) and (error.errno == 28 or getattr(error, "winerror", None) in (39, 112))


# --- Reading a test strictly ------------------------------------------------------------------------------------------

def where(path, key):
    return "%s.%s" % (path, key) if path else key


def no_duplicates(pairs):
    seen = {}
    for key, value in pairs:
        if key in seen:
            raise HarnessError("the key %s appears twice" % key)
        seen[key] = value
    return seen


def load_json(path):
    try:
        return json.loads(pathlib.Path(path).read_text(encoding="utf-8"), object_pairs_hook=no_duplicates)
    except HarnessError:
        raise
    except (OSError, ValueError) as error:
        raise HarnessError("%s cannot be read as JSON: %s" % (path, error))


def place_saves(test, run_folder):
    """The test's own start saves (its "saves" folder) into the run's save folder, as laid out there: the host's save
    root, whose game folder is the disc's four-letter code (RMGE/Nebula.sav; runtime/src/save_files.cpp)."""
    if test.get("saves"):
        shutil.copytree(test["folder"] / test["saves"], run_folder / "saves", dirs_exist_ok=True)


def save_name_ok(name):
    """A save_file name: a path inside the save root, by forward slashes, with no empty, "." or ".." part."""
    parts = name.split("/")
    return "\\" not in name and all(p not in ("", ".", "..") and ":" not in p for p in parts)


def keys_known(obj, path, known):
    if not isinstance(obj, dict):
        raise HarnessError("%s is not an object" % (path or "the test"))
    for key in obj:
        if key not in known:
            raise HarnessError("unknown key %s" % where(path, key))


def typed(obj, key, path, kinds, what):
    value = obj[key]
    ok = any(isinstance(value, k) and not (k in (int, float) and isinstance(value, bool)) for k in kinds)
    if not ok:
        raise HarnessError("%s must be %s, not %s" % (where(path, key), what, json.dumps(value)))
    return value


def number(obj, key, path):
    return typed(obj, key, path, (int, float), "a number")


# A camera step's field of view: draw.view's (luma_draw_view.h LUMA_DRAW_VIEW_FOV_LEAST, _MOST), open at both ends.
CAMERA_FOV_LEAST, CAMERA_FOV_MOST = 1.0, 179.0


def camera_line(v, path):
    """A "camera" step's plan line: {"eye": [x, y, z], "at": [x, y, z], "fov_y": degrees, "up": [x, y, z] (default
    [0, 1, 0])} holds the picture's camera there from the next world step (the game half's draw.view main_eye), and
    false gives the game its own camera back. World units and axes. Refused, naming the step: a point that is not three
    finite numbers, an eye at the point looked at, an up along the look or zero, a field of view not above 1 and under
    179 degrees."""
    if v is False:
        return "game camera off"
    if not isinstance(v, dict):
        raise HarnessError("%s takes {\"eye\", \"at\", \"fov_y\"} (and \"up\"), or false" % path)
    keys_known(v, path, {"eye", "at", "up", "fov_y"})

    def point(key, default=None):
        p = v.get(key, default)
        if p is None:
            raise HarnessError("%s needs %s" % (path, key))
        if not (isinstance(p, list) and len(p) == 3 and all(isinstance(n, (int, float)) and not isinstance(n, bool)
                                                            and math.isfinite(n) for n in p)):
            raise HarnessError("%s.%s is three finite numbers [x, y, z]" % (path, key))
        return [float(n) for n in p]

    eye, at, up = point("eye"), point("at"), point("up", [0, 1, 0])
    if "fov_y" not in v:
        raise HarnessError("%s needs fov_y" % path)
    fov = number(v, "fov_y", path)
    if isinstance(fov, bool) or not math.isfinite(fov) or not CAMERA_FOV_LEAST < fov < CAMERA_FOV_MOST:
        raise HarnessError("%s.fov_y is degrees above %g and under %g" % (path, CAMERA_FOV_LEAST, CAMERA_FOV_MOST))
    look = [a - e for a, e in zip(at, eye)]
    look_len = math.sqrt(sum(c * c for c in look))
    up_len = math.sqrt(sum(c * c for c in up))
    if look_len < 1e-3:
        raise HarnessError("%s: the eye is at the point it looks at" % path)
    cross = [look[1] * up[2] - look[2] * up[1], look[2] * up[0] - look[0] * up[2], look[0] * up[1] - look[1] * up[0]]
    if up_len < 1e-6 or math.sqrt(sum(c * c for c in cross)) < 1e-3 * look_len * up_len:
        raise HarnessError("%s.up is zero or along the look" % path)
    return "game camera " + " ".join("%.4f" % n for n in eye + at + up + [float(fov)])


def whole(obj, key, path, low=None):
    value = typed(obj, key, path, (int,), "a whole number")
    if low is not None and value < low:
        raise HarnessError("%s must be at least %d" % (where(path, key), low))
    return value


def text(obj, key, path):
    return typed(obj, key, path, (str,), "a string")


def boolean(obj, key, path):
    return typed(obj, key, path, (bool,), "true or false")


def vec3(obj, key, path):
    value = obj[key]
    if not (isinstance(value, list) and len(value) == 3 and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in value)):
        raise HarnessError("%s must be three numbers" % where(path, key))
    return value


def plain(value, path):
    """A word that goes into a plan line as is."""
    if not isinstance(value, str) or not value or any(c in value for c in " \t\r\n"):
        raise HarnessError("%s must be a word with no spaces" % path)
    return value


def fact_key(value, path):
    """A fact key a test names: plain, and a mod's own (mod.<id>.<key>) split at its last dot."""
    key = plain(value, path)
    if key.startswith("mod."):
        mod_id, dot, own = key[4:].rpartition(".")
        if not dot or not MOD_ID.fullmatch(mod_id) or ".." in mod_id or mod_id.endswith(".") or not MOD_KEY.fullmatch(own):
            raise HarnessError("%s: %s is not mod.<id>.<key> (an id of luma-format, a key of a-z 0-9 _)" % (path, key))
    return key


def class_names(types_path):
    """The class names class_of takes (a record or an alias) from a types file (luma_types.json)."""
    data = load_json(pathlib.Path(types_path))
    names = set()
    for row in data.get("types", []) + data.get("aliases", []):
        if isinstance(row, dict) and isinstance(row.get("name"), str):
            names.add(row["name"])
    return names


# The classes class:<Class> may name (run_tests sets it from the bin folder's luma_types.json; read_test's `types`).
CLASSES = None
# The GPU every run is started on, as the settings name it (vendor:device:subsystem in lowercase hex, config.ini gpu);
# None: the game's own choice. run_tests sets it from --gpu.
GPU = None

# The test extension's hooks the host reads when it starts (tools/test_driver/extension/test_extension.cpp reads them
# from the environment): a test names them among its settings, and they go to the game's environment. Everything else a
# test does is a step of its plan. harness_settings_test.py keeps this list equal to the extension's.
TEST_HOOKS = ("GALAXY_TEST_VRAM_BUDGET_MB", "GALAXY_TEST_DISC_DELAY_US", "GALAXY_TEST_READ_DELAY_STEPS", "GALAXY_TEST_SAVE_DELAY_US",
              "GALAXY_TEST_MODS_SCREEN", "GALAXY_TEST_MODS_CHANGED", "GALAXY_TEST_REMAKE_TARGETS",
              "GALAXY_TEST_REBUILD_DELAY_MS", "GALAXY_TEST_CPU_LOAD", "GALAXY_TEST_WORKERS", "GALAXY_TEST_RUN_ALL",
              "GALAXY_TEST_EXTRA_SERVICES", "GALAXY_TEST_UNREADABLE", "GALAXY_TEST_STATE_BUDGET_MB",
              # The stand-in OpenXR runtime (xr_runtime, and its knob in xr_fake_runtime.cpp) and the wide scene targets
              # of HDR output on a display without it (wide_scene).
              "GALAXY_TEST_XR_RUNTIME", "GALAXY_TEST_XR_FAKE", "GALAXY_TEST_WIDE_SCENE")


def setting_names():
    """The names a run's settings file takes (tools/verify/settings_args.py's tables)."""
    import importlib.util
    spec = importlib.util.spec_from_file_location("settings_args", TREE / "tools" / "verify" / "settings_args.py")
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return {name for table in module.FILES.values() for name, _ in table}


def object_ref(value, path, classes):
    """`object:<name>#<n>` or `class:<Class>#<n>`; a class the types file lacks is a harness-error."""
    if not (isinstance(value, str) and OBJECT_REF.fullmatch(value)):
        raise HarnessError("%s must be \"player\", \"object:<name>#<n>\" or \"class:<Class>#<n>\"" % path)
    if value.startswith("class:"):
        name = value[len("class:"):].rsplit("#", 1)[0]
        if classes is None:
            raise HarnessError("%s: class:%s needs the game's types (luma_types.json in the bin folder)" % (path, name))
        if name not in classes:
            raise HarnessError("%s: the game has no class %s (its types file)" % (path, name))
    return value


def hidden_path(value, path):
    """A hide_game_files path: relative to the game's folder, no drive, no leading slash, no `..`."""
    if not isinstance(value, str) or not value or any(c in value for c in "\t\r\n"):
        raise HarnessError("%s must be a path" % path)
    if (value[0] in "/\\" or re.match(r"[A-Za-z]:", value) or pathlib.PureWindowsPath(value).is_absolute()
            or ".." in re.split(r"[/\\]", value)):
        raise HarnessError("%s: %s must be relative to the game's folder, with no drive and no .." % (path, value))
    return value.replace("\\", "/")


def read_test(folder, types=None):
    folder = pathlib.Path(folder)
    # A reader without a bin folder (the queue, which reads a test before it asks for the card) names the types file in the environment.
    types = types if types is not None or CLASSES is not None else os.environ.get("LUMA_TEST_TYPES") or None
    classes = class_names(types) if types is not None else CLASSES
    t = load_json(folder / "test.json")
    keys_known(t, "", {"harness", "name", "about", "proves", "mods", "pack", "code", "language", "seed", "continue_from",
                       "renderers", "limit_seconds", "bare", "save", "stage", "player", "steps", "expect",
                       "faults", "hide_game_files", "safe_start", "device", "ends", "starts", "fresh", "keeps_cache", "window",
                       "time", "visible", "settings", "diagnostics", "disc", "memory", "census", "callers", "saves", "clock", "rate", "paths",
                       "systems", "near", "sanitizers_find", "dev", "invite", "link"})
    for key in ("harness", "name", "about", "steps", "expect"):
        if key not in t:
            raise HarnessError("the test has no %s" % key)
    if whole(t, "harness", "") > HARNESS:
        raise HarnessError("harness %d: this runner reads %d" % (t["harness"], HARNESS))
    if not re.fullmatch(r"[A-Za-z0-9_.-]+", text(t, "name", "")):
        raise HarnessError("name may hold only letters, digits, -, _ and .")
    text(t, "about", "")
    # "proves" (optional): the capability ids the test covers, each in capabilities.json; Nebula's own suites name them.
    proves = t.get("proves", [])
    if not isinstance(proves, list) or not all(isinstance(p, str) for p in proves):
        raise HarnessError("proves must be a list of capability ids")
    known = set(load_json(CAPABILITIES).get("capabilities", {})) if proves else set()
    for capability in proves:
        if capability not in known:
            raise HarnessError("proves names %s, which is not in tools/lumacore/capabilities.json" % capability)
    bare = boolean(t, "bare", "") if "bare" in t else False
    # A test of the first start ("fresh": true) runs with an empty app data folder even when the run is given a warm one
    # (run --warm): no pipeline library from an earlier start.
    fresh = boolean(t, "fresh", "") if "fresh" in t else False
    # The same player's next start ("keeps_cache": true, with continue_from): the shader cache the earlier test left comes along.
    keeps_cache = boolean(t, "keeps_cache", "") if "keeps_cache" in t else False
    if keeps_cache and "continue_from" not in t:
        raise HarnessError("keeps_cache takes the shader cache of the test this one continues from (continue_from)")
    # Player 1's device: the keyboard (the default) or a controller whose motor the harness reads (fact input.motor).
    device = text(t, "device", "") if "device" in t else "keyboard"
    if device not in ("keyboard", "pad"):
        raise HarnessError("device is keyboard or pad")
    # The systems the whole test runs on (a check's own "systems" narrows one check): elsewhere the test is not run (verdict
    # not-run, not a pass). For what a system's player has no way to do: a touch-only phone lists no bindings to change.
    systems = t.get("systems")
    if systems is not None and (not isinstance(systems, list) or not systems or not all(isinstance(x, str) for x in systems)
                                or not set(systems) <= SYSTEMS):
        raise HarnessError("systems is a list of %s" % ", ".join(sorted(SYSTEMS)))
    # The sanitizers that stop the test's planted fault first (a null actor given to the game's code: undefined's null check), as
    # they should: in a build with one of them the path the test proves is never reached, and mod_tests leaves the test out of
    # that build's run (sanitizer_finds). The plain build's runs prove it.
    finds = t.get("sanitizers_find")
    if finds is not None and (not isinstance(finds, list) or not finds or not all(isinstance(x, str) for x in finds)
                              or not set(finds) <= SANITIZERS):
        raise HarnessError("sanitizers_find is a list of %s" % ", ".join(sorted(SANITIZERS)))
    # The game's clock: fixed steps (the default; two runs match frame for frame) or real time, where the game steps on
    # the host's clock and the display paces the pictures (pacing is measured in these).
    clock = text(t, "time", "") if "time" in t else "steps"
    if clock not in ("steps", "real"):
        raise HarnessError("time is steps or real")
    # Where frame 0 is for a test with no stage: the title screen's first frame (the default), or the game's first frame
    # ("start"), for what comes before the title (a window the start shows).
    clock_from = text(t, "clock", "") if "clock" in t else "title"
    if clock_from not in ("title", "start"):
        raise HarnessError("clock is title or start")
    if clock_from == "start" and "stage" in t:
        raise HarnessError("clock start is for a test with no stage")
    # "memory": seconds (1 to 3600): the fact process.memory {"seconds", "bytes"} at frame 0 and each that many seconds
    # of wall time after it, the process's own memory (tools/test_driver/extension/process_memory.h); a soak run's.
    memory = whole(t, "memory", "", 1) if "memory" in t else None
    if memory is not None and memory > 3600:
        raise HarnessError("memory is 1 to 3600 seconds")
    # "census": seconds (60 to 3600), with "memory": the default heap walked at frame 0 and each that many seconds after
    # (process.heap_census: its blocks by size and by the module address they start with, P-343). Windows only.
    census = whole(t, "census", "", 60) if "census" in t else None
    if census is not None and (census > 3600 or memory is None):
        raise HarnessError("census is 60 to 3600 seconds, with memory")
    # "callers": true, with "census": each census also lists the heap's live blocks by the call stacks that made them
    # (heap_callers.h: every heap call of the executable then takes a stack walk, a diagnostic run only). Windows only.
    callers = t.get("callers", False)
    if not isinstance(callers, bool) or (callers and census is None):
        raise HarnessError("callers is true or false, true only with census")
    # "rate": the world clock's rate from the run's first step, in thousandths of real time, a whole number of steps a frame
    # (1000, 2000 ... 16000); the plan then counts world steps (read_rate, read_steps).
    rate = read_rate(t, bare)
    # "paths": which path of a switched step draws (FRAME-MODEL 2.7.3, Game/Render/RenderPath.hpp) for the whole run: "old",
    # or "new" then the groups on the new path ("new plain-unlit"; none named: every group of the step); the host half
    # refuses a name it does not know. A comparison (2.7.4) is a second run of the same test with "new".
    paths = None
    if "paths" in t:
        words = text(t, "paths", "").split()
        if not words or words[0] not in ("old", "new") or not all(re.fullmatch(r"[a-z][a-z-]*", w) for w in words[1:]):
            raise HarnessError("paths is old, or new then group names (plain-unlit ...)")
        if words[0] == "old" and len(words) > 1:
            raise HarnessError("paths old names no group")
        if bare:
            raise HarnessError("a bare test draws no pictures: it has no paths")
        paths = " ".join(words)
    # A visible window (pacing measurements only; every other run is hidden).
    visible = boolean(t, "visible", "") if "visible" in t else False
    # Settings for the run, as tools/verify/settings_args.py takes them (GALAXY_VSYNC_INTERVAL=1), and the test
    # extension's hooks (TEST_HOOKS), which go to the game's environment. Any other name is an error: the game would
    # never read it.
    run_settings = t.get("settings", [])
    if not isinstance(run_settings, list) or not all(
            isinstance(a, str) and re.fullmatch(r"GALAXY_[A-Z0-9_]+=[^\s]*", a) for a in run_settings):
        raise HarnessError("settings must be a list of GALAXY_NAME=value")
    known = setting_names()
    for a in run_settings:
        name = a.partition("=")[0]
        if name not in known and name not in TEST_HOOKS:
            raise HarnessError("settings: %s is neither a setting the game reads nor a test hook" % name)
    # The game's own records for the run (--diagnostics), as a list of names; a timeline goes to the run's folder.
    diagnostics = t.get("diagnostics", [])
    if not isinstance(diagnostics, list) or not all(isinstance(d, str) and re.fullmatch(r"[a-z-]+", d) for d in diagnostics):
        raise HarnessError("diagnostics must be a list of names (present-stats, timeline, ...)")
    code = text(t, "code", "") if "code" in t else "allow"
    if code not in ("allow", "deny", "ask"):
        raise HarnessError("code must be allow, deny or ask")
    mods = []
    if "mods" in t:
        if not isinstance(t["mods"], list):
            raise HarnessError("mods must be a list")
        for i, entry in enumerate(t["mods"]):
            path = "mods[%d]" % i
            if isinstance(entry, str):
                entry = {"path": entry}
            keys_known(entry, path, {"path", "options", "code", "permissions", "install", "loads", "folder", "enabled",
                                     "remove", "copies", "loose"})
            if "path" not in entry:
                raise HarnessError("%s has no path" % path)
            mod = {"path": (folder / text(entry, "path", path)).resolve(), "code": code, "loads": True,
                   "install": "placed", "permissions": "allow", "options": {}, "folder": None, "enabled": True,
                   "remove": False, "copies": 1, "loose": False}
            # "loose": true: a folder with no luma.json, dropped in the mods folder as a player unpacks a texture pack.
            if "loose" in entry:
                mod["loose"] = boolean(entry, "loose", path)
                if mod["loose"] and set(entry) != {"path", "loose"}:
                    raise HarnessError("%s: a loose folder's entry has its path and loose, nothing else" % path)
                mod["loads"] = mod["loads"] and not mod["loose"]
            # "copies": n (2 or more): the mod placed n times, copy k with the id <id>-<k> in its own folder, one after
            # another in the order, each its own library loaded from its own folder (as n mods built alike): a test
            # of as many mods as it likes from one source (N-3008: past the 256 the loader held).
            if "copies" in entry:
                mod["copies"] = whole(entry, "copies", path, 2)
                if "folder" in entry or "remove" in entry or entry.get("install") == "import":
                    raise HarnessError("%s: copies are placed under their own ids: no folder, remove or import" % path)
            # "enabled": false: installed and switched off, as the Mods screen keeps a mod turned off (enabled=0 in
            # its mods.ini section); a kept mod (continue_from) is switched off or on in place when the entry says so,
            # else its switch stays as the test before left it (a player's choice saved then). "remove": true: a mod
            # kept from the test before is taken away as a player deleting its folder. Neither starts, so neither is
            # among the mods every run checks as loaded.
            mod["enabled_given"] = "enabled" in entry
            if "enabled" in entry:
                mod["enabled"] = boolean(entry, "enabled", path)
            if "remove" in entry:
                mod["remove"] = boolean(entry, "remove", path)
                if mod["remove"] and len(entry) != 2:
                    raise HarnessError("%s: a removed mod's entry has its path and remove, nothing else" % path)
            if not mod["enabled"] or mod["remove"]:
                if entry.get("loads") is True:
                    raise HarnessError("%s: a mod switched off or removed does not load" % path)
                mod["loads"] = False
            if "folder" in entry:
                # The folder the mod is placed in under the game's mods folder, its id when absent: a second copy of a
                # mod (one id in two folders, as a player can install it) is placed under another name.
                mod["folder"] = text(entry, "folder", path)
                if not re.fullmatch(r"[a-z0-9][a-z0-9.-]{0,63}", mod["folder"]):
                    raise HarnessError("%s.folder: lowercase letters, digits, - and ., up to 64" % path)
            if "code" in entry:
                mod["code"] = text(entry, "code", path)
                # "ask" (the consent tests): nothing answered, so the game asks (the consent question shows).
                if mod["code"] not in ("allow", "deny", "ask"):
                    raise HarnessError("%s.code must be allow, deny or ask" % path)
            if "loads" in entry:
                mod["loads"] = boolean(entry, "loads", path)
            if "install" in entry:
                mod["install"] = text(entry, "install", path)
                if mod["install"] not in ("placed", "import"):
                    raise HarnessError("%s.install must be placed or import" % path)
            if "permissions" in entry:
                mod["permissions"] = entry["permissions"]
                if not (entry["permissions"] in ("allow", "deny") or isinstance(entry["permissions"], dict)):
                    raise HarnessError("%s.permissions must be allow, deny or an object" % path)
            if "options" in entry:
                if not isinstance(entry["options"], dict):
                    raise HarnessError("%s.options must be an object" % path)
                for key, value in entry["options"].items():
                    # {"free_port": "<name>"}: a number option given a TCP port free on this computer for the run, one
                    # per name (every option naming it gets the same port), so tests of a fixed-port service run side
                    # by side. With "text" (one {port} in it): a text option, the text with the port in it (a server's
                    # address, "http://127.0.0.1:{port}").
                    if isinstance(value, dict) and (set(value) - {"text"} != {"free_port"}
                                                    or not isinstance(value["free_port"], str)
                                                    or not FREE_PORT.fullmatch(value["free_port"])
                                                    or ("text" in value and (not isinstance(value["text"], str)
                                                                             or value["text"].count("{port}") != 1))):
                        raise HarnessError("%s.options.%s: an object here is {\"free_port\": \"<name>\"}, the name "
                                           "lowercase letters, digits and -, up to 32, and may have \"text\": a text "
                                           "with {port} in it once" % (path, key))
                mod["options"] = entry["options"]
            mods.append(mod)
    # "pack": the mods are the members of one installed modpack of this id, in their order, and run as "<pack>+<id>": what
    # a mod does alone it does in a pack, so a test of the one is a test of the other with this key and those ids.
    pack = None
    if "pack" in t:
        pack = text(t, "pack", "")
        if not re.fullmatch(r"[a-z][a-z0-9.-]{2,63}", pack):
            raise HarnessError("pack: an id of luma-format (lowercase letters, digits, - and ., 3 to 64)")
        if not mods or any(m["folder"] or m["remove"] or m["copies"] > 1 or m["install"] == "import" for m in mods):
            raise HarnessError("pack: its mods are placed under their own ids: at least one, no folder, remove, copies or import")
    if bare and mods:
        raise HarnessError("a bare test has no mods")
    language = None
    if "language" in t:
        language = text(t, "language", "")
        if language not in LANGUAGES:
            raise HarnessError("language %s is not one of %s" % (language, ", ".join(LANGUAGES)))
    disc = None
    if "disc" in t:
        disc = text(t, "disc", "")
        if disc not in DISCS:
            raise HarnessError("disc %s is not one of %s" % (disc, ", ".join(DISCS)))
    seed = whole(t, "seed", "", 0) if "seed" in t else 0
    # The window's size in pixels (the picture's shape: 48:9 is [1920, 360]).
    window = [1280, 720]
    if "window" in t:
        value = t["window"]
        if (not isinstance(value, list) or len(value) != 2 or
                not all(isinstance(v, int) and not isinstance(v, bool) and 64 <= v <= 16384 for v in value)):
            raise HarnessError("window must be [width, height], whole numbers from 64 to 16384")
        window = value
    renderers = ["d3d12"]
    if "renderers" in t:
        if not isinstance(t["renderers"], list) or not t["renderers"]:
            raise HarnessError("renderers must be a list")
        for r in t["renderers"]:
            if r not in ("d3d12", "vulkan", "d3d11", "metal", "gl"):
                raise HarnessError("renderers: %s is not d3d12, vulkan, d3d11, metal or gl" % json.dumps(r))
        renderers = t["renderers"]
    limit = number(t, "limit_seconds", "") if "limit_seconds" in t else 180
    if limit <= 0:
        raise HarnessError("limit_seconds must be more than 0")
    continue_from = text(t, "continue_from", "") if "continue_from" in t else None
    if continue_from is None and any(m["remove"] for m in mods):
        raise HarnessError("remove takes a mod kept from the test this one continues from (continue_from)")
    faults = []
    if "faults" in t:
        if not isinstance(t["faults"], list):
            raise HarnessError("faults must be a list")
        for i, f in enumerate(t["faults"]):
            keys_known(f, "faults[%d]" % i, {"mod"})
            faults.append(text(f, "mod", "faults[%d]" % i))
    # A safe start: "asked" starts with --safe-start 1. "crash" and "crash-code" leave the crash record a crash with
    # mods on leaves when it can name no mod (mods/.crash, runtime/include/galaxy/mod_crash.h): "crash" with no mod's
    # code running (every mod is off for the start), "crash-code" with mods' code running (every mod's code is off).
    safe_start = t.get("safe_start")
    if safe_start not in (None, "asked", "crash", "crash-code"):
        raise HarnessError("safe_start must be \"asked\", \"crash\" or \"crash-code\"")
    hidden = []
    if "hide_game_files" in t:
        if not isinstance(t["hide_game_files"], list):
            raise HarnessError("hide_game_files must be a list")
        hidden = [hidden_path(h, "hide_game_files[%d]" % i) for i, h in enumerate(t["hide_game_files"])]
    # How the run must end (revision 10): "end", at its end step by the harness (the default); or "crash", by the
    # host's crash reporter before the end step (a test of a fault that must never be resumed, guard 2); or
    # "crash-at-stop", at its end step, then by the crash reporter while the game stops (a mod's stop function). A
    # crash test names the crash line it expects: at least one log expectation reading the host's "crash: " line.
    ends = text(t, "ends", "") if "ends" in t else "end"
    if ends not in ("end", "crash", "crash-at-stop"):
        raise HarnessError("ends must be end, crash or crash-at-stop")
    # How many processes the run's game was (1: it never started again; the host's start-again adds one each).
    starts = whole(t, "starts", "") if "starts" in t else None
    if starts is not None and starts < 1:
        raise HarnessError("starts must be 1 or more")
    # "saves": a folder of the test's whose files the run's save folder holds at the start (a save made by hand: a
    # damaged one, another build's). Not with continue_from, whose saves are the earlier test's.
    saves = None
    if "saves" in t:
        saves = text(t, "saves", "")
        if not re.fullmatch(r"[A-Za-z0-9_.-]+", saves) or saves in (".", ".."):
            raise HarnessError("saves names a folder in the test's own folder")
        if "continue_from" in t:
            raise HarnessError("saves and continue_from both name the start's saves")
        if not (folder / saves).is_dir() or not any((folder / saves).iterdir()):
            raise HarnessError("saves: the test has no folder %s with files in it" % saves)
    setup = read_setup(t, bare, seed, language, classes)
    steps = read_steps(t, bare, classes, rate)
    expect, not_here = read_expect(t, bare, steps, folder)
    near = read_near(t, steps, renderers, expect)
    if ends != "end" and not any(c["kind"] == "log" and c["pattern"].startswith("crash: ") for c in expect):
        raise HarnessError("a test that ends in a crash expects its crash line: a log expectation starting \"crash: \"")
    return {"folder": folder, "raw": t, "name": t["name"], "proves": proves, "bare": bare, "mods": mods, "pack": pack,
            "language": language, "seed": seed, "renderers": renderers, "limit": limit, "window": window, "window_named": "window" in t,
            "continue_from": continue_from, "saves": saves, "faults": faults, "setup": setup, "steps": steps,
            "expect": expect,
            "has_stage": "stage" in t, "hidden": hidden, "safe_start": safe_start, "device": device, "ends": ends,
            "time": clock, "clock": clock_from, "visible": visible, "settings": run_settings, "diagnostics": diagnostics,
            "starts": starts, "fresh": fresh, "keeps_cache": keeps_cache, "not_here": not_here, "disc": disc, "memory": memory, "census": census, "callers": callers, "rate": rate, "systems": systems,
            "paths": paths, "near": near,
            # "dev": the start is one of Official Dev Mode's, with a session as LumaLink writes it (dev_session_arguments).
            "dev": boolean(t, "dev", "") if "dev" in t else False,
            # "invite": the start has --invite with this text (system.take_launch_payload reads it).
            "invite": text(t, "invite", "") if "invite" in t else None,
            # "link": the start is a nebula: link's, given as the system gives it (--import).
            "link": text(t, "link", "") if "link" in t else None}


def dev_session_arguments(run_folder, env):
    """Official Dev Mode's start: a session file in a LumaLink data folder of the run's own (docs/using-nebula/command-line-arguments.md), written
    for a game this process starts, and the arguments that name it."""
    folder = run_folder / "lumalink"
    folder.mkdir(parents=True, exist_ok=True)
    env["LUMALINK_DATA"] = str(folder)
    session = folder / "session.json"
    created = datetime.datetime.now(datetime.timezone.utc).strftime("%Y-%m-%dT%H:%M:%SZ")
    session.write_text(json.dumps({"format": 1, "nonce": os.urandom(16).hex(), "parent_pid": os.getpid(), "dev_mods": [], "watch": [],
                                   "save": "isolated", "mandatory": [], "created": created}, separators=(",", ":")), encoding="utf-8")
    return ["--dev-mode", "1", "--dev-session", str(session)]


def read_setup(t, bare, seed, language, classes):
    """The game half's setup lines, in the game's own order: the save, then the stage, then the player."""
    lines = []
    if bare:
        for key in ("save", "stage", "player", "seed", "language", "continue_from"):
            if key in t:
                raise HarnessError("a bare test has no %s" % key)
        return lines
    # User file 1 first: created through the game's new-file path, or, continuing from an
    # earlier test, loaded from the saves that test left, as the file select does.
    lines.append("setup file 1")
    if "save" in t:
        s = t["save"]
        keys_known(s, "save", {"character", "spin", "stars", "grand_stars", "power_stars", "flags", "values", "tico_seeds"})
        if "character" in s:
            c = text(s, "character", "save")
            if c not in ("mario", "luigi"):
                raise HarnessError("save.character must be mario or luigi")
            lines.append("setup save.character %s" % c)
        if "spin" in s:
            lines.append("setup save.spin %d" % (1 if boolean(s, "spin", "save") else 0))
        if "stars" in s:
            lines.append("setup save.stars %d" % whole(s, "stars", "save", 0))
        if "grand_stars" in s:
            g = whole(s, "grand_stars", "save", 0)
            if g > 7:
                raise HarnessError("save.grand_stars is 0 to 7")
            lines.append("setup save.grand_stars %d" % g)
        if "power_stars" in s:
            if not isinstance(s["power_stars"], dict):
                raise HarnessError("save.power_stars must be an object: a galaxy's name to its stars' numbers")
            for galaxy, stars in s["power_stars"].items():
                plain(galaxy, "save.power_stars key")
                if not isinstance(stars, list) or not stars or any(isinstance(n, bool) or not isinstance(n, int) or n < 1 for n in stars):
                    raise HarnessError("save.power_stars.%s is a list of star numbers from 1" % galaxy)
                for n in stars:
                    lines.append("setup save.power_star %s %d" % (galaxy, n))
        if "flags" in s:
            if not isinstance(s["flags"], list):
                raise HarnessError("save.flags must be a list")
            for i, f in enumerate(s["flags"]):
                lines.append("setup save.flag %s" % plain(f, "save.flags[%d]" % i))
        if "values" in s:
            if not isinstance(s["values"], dict):
                raise HarnessError("save.values must be an object")
            for name in s["values"]:
                plain(name, "save.values key")
                lines.append("setup save.value %s %d" % (name, whole(s["values"], name, "save.values", 0)))
        if "tico_seeds" in s:
            if not isinstance(s["tico_seeds"], dict):
                raise HarnessError("save.tico_seeds must be an object")
            for luma in s["tico_seeds"]:
                if not luma.isdigit() or int(luma) > 255:
                    raise HarnessError("save.tico_seeds keys are seed numbers, 0 to 255")
                lines.append("setup save.tico_seed %d %d" % (int(luma), whole(s["tico_seeds"], luma, "save.tico_seeds", 0)))
    lines.append("setup seed %d" % seed)
    if language is not None:
        lines.append("setup language %s" % language)
    if "stage" in t:
        st = t["stage"]
        keys_known(st, "stage", {"name", "scenario", "ready"})
        if "name" not in st or "scenario" not in st:
            raise HarnessError("stage needs name and scenario")
        lines.append("setup stage %s %d%s" % (plain(st["name"], "stage.name"), whole(st, "scenario", "stage", 0),
                                              stage_ready_word(st, "stage")))
    if "player" in t:
        if "stage" not in t:
            raise HarnessError("player needs stage")
        p = t["player"]
        keys_known(p, "player", {"position", "at", "form", "life"})
        if "position" in p:
            x, y, z = vec3(p, "position", "player")
            lines.append("setup player.position %r %r %r" % (float(x), float(y), float(z)))
        if "at" in p:
            at = text(p, "at", "player")
            if at.startswith("class:"):
                object_ref(at, "player.at", classes)
            elif not re.fullmatch(r"[^\s#]+#\d+", at):
                raise HarnessError("player.at is <object name>#<n> or class:<Class>#<n>")
            name, number = at.rsplit("#", 1)
            lines.append("setup player.at %s %s" % (name, number))
        if "form" in p:
            form = text(p, "form", "player")
            if form not in FORMS:
                raise HarnessError("player.form %s is not a form the game has" % form)
            lines.append("setup player.form %s" % form)
        if "life" in p:
            lines.append("setup player.life %d" % whole(p, "life", "player", 1))
    lines.append("setup done")
    return lines


def read_check(c, path, keys):
    """A fact check's operator and value (3.7), for `after` and `expect` alike."""
    ops = [k for k in c if k in FACT_OPS]
    if len(ops) != 1:
        raise HarnessError("%s needs exactly one of %s" % (path, ", ".join(sorted(FACT_OPS))))
    op = ops[0]
    value = c[op]
    within = None
    if op in ("exists", "absent") and value is not True:
        raise HarnessError("%s.%s takes true" % (path, op))
    # Revision 7: `has` an object whose every key the fact's value holds with that value (an object inside
    # is checked the same way, any other value with `is`); `count` the number of times the key was written.
    if op == "has" and not isinstance(value, dict):
        raise HarnessError("%s.has takes an object" % path)
    if op == "count":
        if "count" not in keys:
            raise HarnessError("%s: count is a check of the whole run (expect), not of one fact" % path)
        if not isinstance(value, int) or isinstance(value, bool) or value < 0:
            raise HarnessError("%s.count must be a whole number of at least 0" % path)
        if "when" in c:
            raise HarnessError("%s: count counts every write; when does not go with it" % path)
    if op in ("less", "at_most", "more", "at_least", "rises_at_most"):
        number(c, op, path)
    if op == "rises_at_most":
        if "rises" not in keys:
            raise HarnessError("%s: rises_at_most is a check of the whole run (expect), not of one fact" % path)
        if "when" in c:
            raise HarnessError("%s: rises_at_most reads the first and the last writes; when does not go with it" % path)
    if op == "near":
        if "within" not in c:
            raise HarnessError("%s: near needs within" % path)
        within = number(c, "within", path)
    elif "within" in c and "within" in keys:
        raise HarnessError("%s: within belongs with near" % path)
    # `far`: the value is more than `beyond` from VALUE (a number, or [x, y, z] by distance): a check of the whole
    # run only, as the game's own waits know near and not far.
    if op == "far":
        if "far" not in keys:
            raise HarnessError("%s: far is a check of the whole run (expect), not a wait" % path)
        if "beyond" not in c:
            raise HarnessError("%s: far needs beyond" % path)
        within = number(c, "beyond", path)
    elif "beyond" in c and "far" in keys:
        raise HarnessError("%s: beyond belongs with far" % path)
    if op in ("near", "far") and not (isinstance(value, (int, float)) and not isinstance(value, bool)) and not (
            isinstance(value, list) and value and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in value)):
        raise HarnessError("%s.%s takes a number or a list of numbers" % (path, op))
    return op, value, within


RATE_LEAST, RATE_MOST, RATE_REAL = 1, 16000, 1000  # the time service's (native/include/luma_time.h)


def read_rate(t, bare):
    """The test's "rate" (None without one): the world clock's rate in thousandths, 1 to 16000 as the time service takes it,
    and a whole number of steps a frame (a multiple of 1000), because the plan's times are then world steps and a step that
    is not a frame's first cannot be told apart from it by the controls, which are read once a frame."""
    if "rate" not in t:
        return None
    if bare:
        raise HarnessError("a bare test has no rate")
    rate = whole(t, "rate", "", 1)
    if not RATE_LEAST <= rate <= RATE_MOST:
        raise HarnessError("rate must be 1 to 16000, thousandths of real time (the time service's range), not %d" % rate)
    if rate % RATE_REAL:
        raise HarnessError("rate must be a whole number of steps a frame: 1000, 2000 ... 16000, not %d" % rate)
    return rate


def frame_of(step, rate, path):
    """The test-clock frame that begins with world step `step` at `rate` (None: the plan is in frames). The rate is set in
    frame 0, which runs one step (step 0) and takes effect from frame 1: frame f >= 1 runs steps (f - 1) * k + 1 to f * k
    (k steps a frame). A step that is not the first of a frame cannot be asked for: the controls are read once a frame."""
    if rate is None or step == 0:
        return step
    k = rate // RATE_REAL
    if (step - 1) % k:
        raise HarnessError("%s: world step %d does not begin a frame at a rate of %d (a frame begins with step 0, 1, %d, %d ...)" % (
            path, step, rate, 1 + k, 1 + 2 * k))
    return (step - 1) // k + 1


def span_frames(first, steps, rate, path):
    """The frames of a run of `steps` world steps from `first` (None for a step that waits: its start is not known). At a rate
    the run must end where a frame ends, and a run after a wait must be a whole number of frames."""
    if rate is None:
        return steps
    if first is None:
        if steps % (rate // RATE_REAL):
            raise HarnessError("%s: %d world steps are not a whole number of frames at a rate of %d" % (path, steps, rate))
        return steps // (rate // RATE_REAL)
    return frame_of(first + steps, rate, path) - frame_of(first, rate, path)


def text_ids(table=None):
    """The ids of Nebula's words; None where the runner is used without Nebula's sources (the SDK): a step that names a word
    which is not there then fails in the run, with the rows the menu shows."""
    table = TEXT_TABLE if table is None else pathlib.Path(table)
    if table not in text_ids.read:
        try:
            with open(table, encoding="utf-8") as f:
                text_ids.read[table] = {line.split("\t", 1)[0] for line in f if "\t" in line}
        except FileNotFoundError:
            text_ids.read[table] = None
    return text_ids.read[table]


text_ids.read = {}


def text_id(value, path):
    """A row's or a button's text id, as Nebula's word list has it: never a position, nor a word of one language."""
    if not isinstance(value, str) or not re.fullmatch(r"[\x21-\x7e]{1,200}", value):
        raise HarnessError("%s is a text id of localization/NebulaText.tsv (S.BLOCK)" % path)
    ids = text_ids()
    if ids is not None and value not in ids:
        near = sorted(i for i in ids if i.lower() == value.lower() or i.lower() == "s." + value.lower().replace(" ", "_"))
        raise HarnessError("%s: no text has the id %s in localization/NebulaText.tsv%s" % (
            path, value, " (%s?)" % near[0] if near else ""))
    return value


def is_menu_step(s):
    return isinstance(s, dict) and bool({"menu", "select", "press", "choose", "answer", "expect"} & set(s) or isinstance(s.get("wait"), dict))


def read_menu_step(s, path):
    """A step in the settings menu: {"menu": page}, {"select": {"mod": id} or {"row": text id}}, {"press": text id},
    {"choose": {"row": text id, "value": text id}} (the row turned until it shows the value), {"answer": "yes", "no" or "other"}, {"wait": {"screen": name}, {"row": ...}, {"button": ...} or {"closed": true}} or
    {"expect": {"fact": key, <check>}}. No at and no after: it comes after the steps before it. limit_ms is the longest it
    may take, in real time, inside the wait's or the expect's braces, else beside the step."""
    kinds = [k for k in s if k in ("menu", "select", "press", "choose", "answer", "wait", "expect")]
    if len(kinds) != 1 or set(s) - set(kinds) - {"limit_ms"}:
        raise HarnessError("%s: a menu step is one of menu, select, press, choose, answer, wait and expect, with limit_ms and nothing else: "
                           "it has no frame (no at or after)" % path)
    kind, v = kinds[0], s[kinds[0]]
    holder, holder_path = s, path
    if kind in ("wait", "expect"):
        if "limit_ms" in s or not isinstance(v, dict):
            raise HarnessError("%s.%s is an object, with limit_ms in it" % (path, kind))
        holder, holder_path = v, path + "." + kind
    limit = whole(holder, "limit_ms", holder_path, 1) if "limit_ms" in holder else MENU_LIMIT_MS
    if limit > MENU_LIMIT_MOST_MS:
        raise HarnessError("%s.limit_ms is at most %d: a menu that takes longer has stopped" % (holder_path, MENU_LIMIT_MOST_MS))
    words, cond = None, None

    def one_of(given, allowed):
        named = [k for k in given if k != "limit_ms"]
        if len(named) != 1 or named[0] not in allowed:
            raise HarnessError("%s.%s names one of %s" % (path, kind, ", ".join(allowed)))
        return named[0], given[named[0]]

    if kind == "menu":
        if not isinstance(v, str) or v not in SETTINGS_PAGES:
            raise HarnessError("%s.menu must name a page: %s" % (path, " ".join(sorted(SETTINGS_PAGES))))
        words = ["menu", str(SETTINGS_PAGES[v])]
    elif kind == "press":
        words = ["press", text_id(v, path + ".press")]
    elif kind == "choose":
        if not isinstance(v, dict) or set(v) != {"row", "value"}:
            raise HarnessError("%s.choose names a row and its value" % path)
        words = ["choose", text_id(v["row"], path + ".choose.row"), text_id(v["value"], path + ".choose.value")]
    elif kind == "answer":
        if v not in ("yes", "no", "other"):
            raise HarnessError("%s.answer is yes, no or other" % path)
        words = ["answer", v]
    elif kind == "select":
        if not isinstance(v, dict) or "limit_ms" in v:
            raise HarnessError("%s.select names one of mod, row" % path)
        what, name = one_of(v, ("mod", "row"))
        if what == "mod" and not (isinstance(name, str) and MOD_ID.fullmatch(name)):
            raise HarnessError("%s.select.mod is a mod's id" % path)
        words = ["select", what, name if what == "mod" else text_id(name, path + ".select.row")]
    elif kind == "wait":
        what, name = one_of(v, ("screen", "row", "button", "closed"))
        if what == "closed":
            if name is not True:
                raise HarnessError("%s.wait.closed takes true" % path)
            words = ["wait", "closed"]
        elif what == "screen":
            if not isinstance(name, str) or name not in MENU_SCREENS:
                raise HarnessError("%s.wait.screen must name a page, a screen or a window: %s" % (path, " ".join(sorted(MENU_SCREENS))))
            words = ["wait", "screen", name]
        else:
            words = ["wait", what, text_id(name, "%s.wait.%s" % (path, what))]
    else:
        keys_known(v, path + ".expect", {"fact", "limit_ms", "within", "is", "is_not", "less", "at_most", "more", "at_least", "near", "exists",
                                          "absent", "has"})
        key = fact_key(v.get("fact"), path + ".expect.fact") if isinstance(v.get("fact"), str) else None
        if key is None:
            raise HarnessError("%s.expect needs a fact" % path)
        check = {k: x for k, x in v.items() if k != "limit_ms"}
        cond = ("fact", key) + tuple(read_check(check, path + ".expect", {"within"})) + (False,)
    return {"action": "menu", "at": None, "after": cond, "timeout": 600, "limit_ms": limit, "menu": words, "line": "menu"}


def read_steps(t, bare, classes, rate=None):
    steps = t["steps"]
    if not isinstance(steps, list) or not steps:
        raise HarnessError("steps must be a list with an end step")
    out = []
    ends = 0
    pictures = set()
    actions = {"hold", "stick", "shake", "pointer", "look", "key", "text", "settings", "row", "picture", "between", "call", "read", "stage", "wait", "hash",
               "end", "take_out", "reload", "forget", "copy_file", "load_file", "erase_file", "new_file", "window",
               "lose_device", "freeze", "camera", "controller", "mouse", "display_event"}
    for i, s in enumerate(steps):
        path = "steps[%d]" % i
        if not isinstance(s, dict):
            raise HarnessError("%s is not an object" % path)
        if is_menu_step(s):
            out.append(read_menu_step(s, path))
            continue
        keys_known(s, path, actions | {"at", "after", "timeout", "frames", "signature", "args", "fact", "of", "type", "systems"}
                   | ({"wait"} if "take_out" in s or "reload" in s else set()) | ({"display"} if "picture" in s else set()))
        if "systems" in s:
            # A step taken on some systems only, as a check's "systems" (read_expect): a menu whose buttons differ by
            # system (the MODS page's row is shorter on Android) is walked by the keys of the one it runs on.
            step_systems = s["systems"]
            if (not isinstance(step_systems, list) or not step_systems or not all(isinstance(x, str) for x in step_systems)
                    or not set(step_systems) <= SYSTEMS):
                raise HarnessError("%s.systems is a list of %s" % (path, ", ".join(sorted(SYSTEMS))))
            if "at" not in s or "end" in s or "picture" in s or "between" in s:
                raise HarnessError("%s.systems: a step taken on some systems only is at a frame, and is no end or picture" % path)
            if HOST_SYSTEM not in step_systems:
                continue
        # take_out's and reload's "wait" (true or false) is their option, not the wait action.
        kinds = [k for k in s if k in actions and not (k == "wait" and ("take_out" in s or "reload" in s))]
        if len(kinds) != 1:
            raise HarnessError("%s needs exactly one action (%s)" % (path, ", ".join(sorted(actions))))
        action = kinds[0]
        if ("at" in s) == ("after" in s):
            raise HarnessError("%s needs at or after, not both" % path)
        step = {"action": action, "at": None, "after": None, "timeout": 600}
        first = None
        if "at" in s:
            first = whole(s, "at", path, 0)
            step["at"] = frame_of(first, rate, path + ".at")
            if "timeout" in s:
                raise HarnessError("%s: timeout belongs with after" % path)
        else:
            a = s["after"]
            keys_known(a, path + ".after", {"fact", "log", "is", "is_not", "less", "at_most", "more", "at_least",
                                            "near", "within", "exists", "absent", "has", "when"})
            if ("fact" in a) == ("log" in a):
                raise HarnessError("%s.after needs fact or log" % path)
            if "log" in a:
                pattern = library_in(text(a, "log", path + ".after"))
                try:
                    re.compile(pattern)
                except re.error:
                    raise HarnessError("%s.after.log is not a regular expression" % path)
                if any(k in a for k in FACT_OPS) or "when" in a:
                    raise HarnessError("%s.after: a log condition takes no check" % path)
                step["after"] = ("log", pattern)
            else:
                key = fact_key(a["fact"], path + ".after.fact")
                op, value, within = read_check(a, path + ".after", {"within"})
                # Revision 8: "when": "next": the check holds on a write made after the wait began (a fact already
                # written, as the mod's "done" of an earlier stage run, does not meet it).
                if "when" in a and a["when"] != "next":
                    raise HarnessError("%s.after.when takes \"next\" (the check is made on a write after the wait began)" % path)
                step["after"] = ("fact", key, op, value, within, "when" in a)
            if "timeout" in s:
                step["timeout"] = whole(s, "timeout", path, 1)
        needs = {"hold": {"frames"}, "stick": {"frames"}, "pointer": {"frames"}, "look": {"frames"}, "call": {"signature"},
                 "read": {"of", "type", "fact"}}.get(action, set())
        allowed = needs | {"call": {"args", "fact"}}.get(action, set())
        for key in ("frames", "signature", "args", "fact", "of", "type"):
            if key in s and key not in allowed:
                raise HarnessError("%s: %s does not belong with %s" % (path, key, action))
        for key in needs:
            if key not in s:
                raise HarnessError("%s: %s needs %s" % (path, action, key))
        if bare and action not in ("wait", "picture", "between", "key", "text", "settings", "row", "window", "lose_device", "end"):
            raise HarnessError("%s: a bare test has only wait, picture, between, key, text, settings, row, window, lose_device and end steps" % path)
        v = s[action]
        if action == "hold":
            if not isinstance(v, list) or not v or not all(isinstance(b, str) and b in BUTTONS for b in v):
                raise HarnessError("%s.hold must list buttons of %s" % (path, " ".join(sorted(BUTTONS))))
            step["line"] = "hold %s %d" % ("+".join(v), span_frames(first, whole(s, "frames", path, 1), rate, path + ".frames"))
        elif action == "stick" or action == "pointer":
            if not (isinstance(v, list) and len(v) == 2 and all(isinstance(n, (int, float)) and not isinstance(n, bool) for n in v)):
                raise HarnessError("%s.%s must be two numbers" % (path, action))
            low = -1 if action == "stick" else 0
            if not all(low <= n <= 1 for n in v):
                raise HarnessError("%s.%s: each is %d to 1" % (path, action, low))
            step["line"] = "%s %r %r %d" % (action, float(v[0]), float(v[1]), span_frames(first, whole(s, "frames", path, 1), rate, path + ".frames"))
        elif action == "look":
            # A mod's first-person look turned [x, y] degrees each game frame (x right, y up).
            if not (isinstance(v, list) and len(v) == 2 and all(isinstance(n, (int, float)) and not isinstance(n, bool) for n in v)):
                raise HarnessError("%s.look must be two numbers" % path)
            if not all(-90 <= n <= 90 for n in v):
                raise HarnessError("%s.look: each is -90 to 90 degrees a frame" % path)
            step["line"] = "look %r %r %d" % (float(v[0]), float(v[1]), span_frames(first, whole(s, "frames", path, 1), rate, path + ".frames"))
        elif action == "shake":
            step["line"] = "shake %d" % span_frames(first, whole(s, "shake", path, 1), rate, path + ".shake")
        elif action == "key":
            if v not in KEYS:
                raise HarnessError("%s.key must be one of %s" % (path, " ".join(sorted(KEYS))))
            step["line"] = "key %s" % v
        elif action == "text":
            # Typed into the open text request (input.text_request) as the keyboard types; the game half reads hex.
            if not isinstance(v, str) or not v or len(v) > 256 or any(ord(c) < 0x20 or 0x7f <= ord(c) < 0xa0 for c in v):
                raise HarnessError("%s.text is 1 to 256 characters, none a control character" % path)
            step["line"] = "text %s" % v.encode("utf-8").hex()
        elif action == "settings":
            if not isinstance(v, str) or v not in SETTINGS_PAGES:
                raise HarnessError("%s.settings must name a page: %s" % (path, " ".join(sorted(SETTINGS_PAGES))))
            step["line"] = "settings %d" % SETTINGS_PAGES[v]
        elif action == "row":
            # The open Settings page's row of that label chosen, as the arrow keys choose it: a page's rows differ by device
            # (a GPU picker only where there are two), so a run names the row, not how many presses reach it.
            if not isinstance(v, str) or not v or len(v) > 64 or any(ord(c) < 0x20 or 0x7f <= ord(c) < 0xa0 for c in v):
                raise HarnessError("%s.row is a row's label, 1 to 64 characters, none a control character" % path)
            step["line"] = "settings_row %s" % v.encode("utf-8").hex()
        elif action in ("picture", "between"):
            # between: the next picture drawn between two of the game's (a frame rate over 60), not the game's own.
            name = plain(text(s, action, path), path + "." + action)
            if not re.fullmatch(r"[A-Za-z0-9_.-]+", name):
                raise HarnessError("%s.%s may hold only letters, digits, -, _ and ." % (path, action))
            if name in pictures:
                raise HarnessError("%s: the picture %s is named twice" % (path, name))
            pictures.add(name)
            step["line"] = "%s %s" % (action, name)
            if "display" in s:
                # Of the second screen or window a mod opened (svc.display), 0 the first.
                if type(s["display"]) is not int or not 0 <= s["display"] <= 2:
                    raise HarnessError("%s.display is 0 to 2" % path)
                step["line"] = "display_picture %s %d" % (name, s["display"])
            step["picture"] = name
        elif action == "window":
            # The window's inside resized as the player drags it, [width, height] in pixels.
            if not (isinstance(v, list) and len(v) == 2 and all(isinstance(n, int) and not isinstance(n, bool) and 1 <= n <= 65535 for n in v)):
                raise HarnessError("%s.window is [width, height] in pixels, each 1 to 65535" % path)
            step["line"] = "window %d %d" % (v[0], v[1])
        elif action == "freeze":
            # The world held from the next frame (the time service's hold), or let go: no world step while held, so Mario,
            # lava, particles and the camera stand still, and the game draws the held scene each frame as under the HOME
            # Menu, without a menu. The frames go on, so later steps (a picture) come at their frames. Held to the run's
            # end unless a later "freeze": false lets go. For the path-traced reference's stills (rt-paths: 1024 paths
            # a pixel need the same scene for 64 frames or more).
            if not isinstance(v, bool):
                raise HarnessError("%s.freeze takes true (the world held from the next frame) or false (let go)" % path)
            step["line"] = "game freeze %d" % (1 if v else 0)
        elif action in ("controller", "mouse"):
            step["line"] = device_line(action, v, first, rate, path + "." + action)
        elif action == "camera":
            step["line"] = camera_line(v, path + ".camera")
        elif action == "display_event":
            step["line"] = display_event_line(v, path + ".display_event")
        elif action == "lose_device":
            # The graphics device lost at the renderer's next frame, as a driver reset loses it.
            if v is not True:
                raise HarnessError("%s.lose_device takes true" % path)
            step["line"] = "lose_device"
        elif action in ("wait", "end"):
            if v is not True:
                raise HarnessError("%s.%s takes true" % (path, action))
            step["line"] = action
            ends += action == "end"
        elif action == "take_out":
            # Revision 7 (reload.md 2, G-RL4): a running mod taken out; its next step waits for takeout.<id> (the mod's
            # library closed) up to 600 frames, else setup-failed, unless "wait" is false.
            mod_id = text(s, "take_out", path)
            if not re.fullmatch(r"[a-z0-9][a-z0-9._-]*", mod_id) or len(mod_id.encode("utf-8")) > 63:
                raise HarnessError("%s.take_out must be a mod id ([a-z0-9][a-z0-9._-]*, at most 63 bytes)" % path)
            wait = s.get("wait", True)
            if not isinstance(wait, bool):
                raise HarnessError("%s.wait takes true or false" % path)
            step["line"] = "take_out %s %d" % (mod_id, 1 if wait else 0)
        elif action == "reload":
            # reload.md 4: a running mod's code reloaded from its installed folder; its next step waits for reload.<id>
            # (the reload ended) up to 600 frames, else setup-failed, unless "wait" is false.
            mod_id = text(s, "reload", path)
            if not re.fullmatch(r"[a-z0-9][a-z0-9._-]*", mod_id) or len(mod_id.encode("utf-8")) > 63:
                raise HarnessError("%s.reload must be a mod id ([a-z0-9][a-z0-9._-]*, at most 63 bytes)" % path)
            wait = s.get("wait", True)
            if not isinstance(wait, bool):
                raise HarnessError("%s.wait takes true or false" % path)
            step["line"] = "reload %s %d" % (mod_id, 1 if wait else 0)
        elif action == "forget":
            # The Mods page's FORGET of a removed mod (services/mods.md 8): the mod is on the REMOVED MODS line (removed
            # by this run's "remove": true over a continue_from), else the host logs that and forgets nothing.
            mod_id = text(s, "forget", path)
            if not re.fullmatch(r"[a-z0-9][a-z0-9._-]*", mod_id) or len(mod_id.encode("utf-8")) > 63:
                raise HarnessError("%s.forget must be a mod id ([a-z0-9][a-z0-9._-]*, at most 63 bytes)" % path)
            step["line"] = "forget %s" % mod_id
        elif action in ("copy_file", "load_file", "erase_file", "new_file"):
            # Revision 8 (services/save.md 5, kit-progress): the file select's own operations on the run's own saves, on
            # the game's save path (GameSequenceFunction); the step is answered when the save sequence has ended and
            # writes file.copied / file.loaded / file.erased / file.created.
            if action == "copy_file":
                if not (isinstance(v, list) and len(v) == 2 and all(isinstance(n, int) and not isinstance(n, bool) and 1 <= n <= 3 for n in v)
                        and v[0] != v[1]):
                    raise HarnessError("%s.copy_file is [from, to]: two different user files, each 1 to 3" % path)
                step["line"] = "game file copy %d %d" % (v[0], v[1])
            else:
                n = whole(s, action, path, 1)
                if n > 3:
                    raise HarnessError("%s.%s is a user file, 1 to 3" % (path, action))
                step["line"] = "game file %s %d" % (action[:-len("_file")], n)
        elif action == "call":
            name = plain(text(s, "call", path), path + ".call")
            sig = text(s, "signature", path)
            if "\t" in sig or "\n" in sig:
                raise HarnessError("%s.signature has a tab or line end" % path)
            params = signature_params(sig, path)
            args = s.get("args", [])
            if not isinstance(args, list) or len(args) != len(params):
                raise HarnessError("%s: args must list %d argument(s) for %s" % (path, len(params), sig))
            words = [call_arg(a, p, "%s.args[%d]" % (path, j), classes) for j, (a, p) in enumerate(zip(args, params))]
            fact = plain(text(s, "fact", path), path + ".fact") if "fact" in s else "-"
            rest = "\t".join([name, sig] + words)
            if len(rest.encode("utf-8")) > LINE_BYTES or len(params) + 2 > LINE_WORDS:
                raise HarnessError("%s: the call is longer than the game half takes (%d bytes, %d arguments)" % (path, LINE_BYTES, LINE_WORDS - 2))
            step["line"] = "game call %s %s" % (fact, rest)
        elif action == "read":
            field = text(s, "read", path)
            if not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*\.[A-Za-z_][A-Za-z0-9_]*", field):
                raise HarnessError("%s.read is Class.field" % path)
            of = text(s, "of", path)
            if of != "player":
                object_ref(of, path + ".of", classes)
            ty = text(s, "type", path)
            if ty not in READ_TYPES:
                raise HarnessError("%s.type %s: the harness reads %s" % (path, ty, ", ".join(sorted(READ_TYPES))))
            step["line"] = "game read %s %s %s %s" % (plain(s["fact"], path + ".fact"), of, field, ty)
        elif action == "hash":
            # The step hash (tools/verify/step_hash.py): "on" from this step, a fact hash.step after every step; "detail"
            # one fact hash.actor per actor at this step.
            if v not in ("on", "detail"):
                raise HarnessError("%s.hash is on or detail" % path)
            step["line"] = "game hash %s" % v
        elif action == "stage":
            st = v
            keys_known(st, path + ".stage", {"name", "scenario", "ready"})
            if "name" not in st or "scenario" not in st:
                raise HarnessError("%s.stage needs name and scenario" % path)
            step["line"] = "game stage %s %d%s" % (plain(st["name"], path + ".stage.name"), whole(st, "scenario", path + ".stage", 0),
                                                   stage_ready_word(st, path + ".stage"))
        out.append(step)
    if ends != 1:
        raise HarnessError("the test has %d end steps; it needs exactly one" % ends)
    if rate is not None:
        # The first step of the run (frame 0) sets the world's rate; it takes effect from the next frame.
        out.insert(0, {"action": "rate", "at": 0, "after": None, "timeout": 600, "line": "game rate %d" % rate})
    return out


# A display_event step's "event": NebulaOutputEvent's kind (nebula_game_api.h, luma_display.h).
DISPLAY_EVENTS = {"touch_down": 16, "touch_move": 17, "touch_up": 18, "mouse_down": 32, "mouse_up": 33, "mouse_wheel": 34,
                  "pen_down": 48, "pen_move": 49, "pen_up": 50, "mouse_move": 256, "pen_hover": 257}
DISPLAY_BUTTONS = {"primary": 1, "secondary": 2, "middle": 4, "back": 8, "forward": 16}


def display_event_line(v, path):
    """The plan line of a "display_event" step: one pointer event of a mod's second screen or window, as the system's own
    pointer there: {"display": 0, "event": "mouse_down", "at": [x, y], "button": "primary"}; "finger", "pressure",
    "wheel": [x, y], "buttons": [...] held after it, "eraser" and "cancelled" as the event has them."""
    if not isinstance(v, dict):
        raise HarnessError("%s is not an object" % path)
    keys_known(v, path, {"display", "event", "at", "button", "buttons", "finger", "pressure", "wheel", "eraser", "cancelled"})
    display = v.get("display", 0)
    if type(display) is not int or not 0 <= display <= 2:
        raise HarnessError("%s.display is 0 to 2" % path)
    name = v.get("event")
    if name not in DISPLAY_EVENTS:
        raise HarnessError("%s.event is one of %s" % (path, " ".join(sorted(DISPLAY_EVENTS))))
    def pair(key, low, high):
        got = v.get(key, [0.0, 0.0])
        if not (isinstance(got, list) and len(got) == 2 and all(isinstance(n, (int, float)) and not isinstance(n, bool) and low <= n <= high for n in got)):
            raise HarnessError("%s.%s is two numbers from %g to %g" % (path, key, low, high))
        return got
    at = pair("at", 0, 1)
    wheel = pair("wheel", -100, 100)
    button = v.get("button", "primary" if name in ("mouse_down", "mouse_up") else None)
    held = v.get("buttons", [button] if name == "mouse_down" else [])
    if button is not None and button not in DISPLAY_BUTTONS or not isinstance(held, list) or not all(b in DISPLAY_BUTTONS for b in held):
        raise HarnessError("%s: a button is one of %s" % (path, " ".join(sorted(DISPLAY_BUTTONS))))
    finger = v.get("finger", 1)
    pressure = v.get("pressure", 1.0)
    if type(finger) is not int or not 0 <= finger <= 100000 or not isinstance(pressure, (int, float)) or not 0 <= pressure <= 1:
        raise HarnessError("%s: finger is a whole number, pressure 0 to 1" % path)
    down = name in ("touch_down", "touch_move", "mouse_down", "pen_down", "pen_move")
    flags = 1 | (2 if down else 0) | (4 if v.get("eraser") is True else 0) | (8 if v.get("cancelled") is True else 0)
    value = DISPLAY_BUTTONS[button] if name in ("mouse_down", "mouse_up") else 0
    buttons = 0
    for b in held:
        buttons |= DISPLAY_BUTTONS[b]
    return "display_event %d %d %r %r %d %d %r %d %r %r %d" % (display, DISPLAY_EVENTS[name], float(at[0]), float(at[1]), value,
                                                               finger, float(pressure), flags, float(wheel[0]), float(wheel[1]), buttons)


def device_line(action, v, first, rate, path):
    """The plan line of a "controller" or "mouse" step: the run's own devices, in place of the machine's, so two
    controllers play on any machine (co-star mode). {"number": 1, "plug": "xbox"}, {"number": 1, "unplug": true} or
    {"number": 1, "hold": ["SOUTH"], "left": [x, y], "right": [x, y], "triggers": [l, r], "frames": n}; {"plug": true},
    {"unplug": true} or {"at": [x, y], "hold": ["LEFT"], "frames": n}."""
    pad = action == "controller"
    play = {"hold", "frames"} | ({"left", "right", "triggers"} if pad else {"at"})
    keys_known(v, path, {"plug", "unplug"} | play | ({"number"} if pad else set()))
    words = [action]
    if pad:
        number = whole(v, "number", path, 1)
        if number > 4:
            raise HarnessError("%s.number is 1 to 4" % path)
        words.append(str(number))
    if ("plug" in v) + ("unplug" in v) + ("frames" in v) != 1 or (play & set(v) and "frames" not in v):
        raise HarnessError("%s needs plug, unplug, or what is held with frames" % path)
    if "unplug" in v:
        if v["unplug"] is not True:
            raise HarnessError("%s.unplug takes true" % path)
        return " ".join(words + ["unplug"])
    if "plug" in v:
        if not (v["plug"] in PAD_KINDS if pad and isinstance(v["plug"], str) else not pad and v["plug"] is True):
            raise HarnessError("%s.plug is %s" % (path, " or ".join(sorted(PAD_KINDS)) if pad else "true"))
        return " ".join(words + ["plug"] + ([v["plug"]] if pad else []))

    def pair(key, low):
        n = v.get(key, [0, 0])
        if not (isinstance(n, list) and len(n) == 2 and all(isinstance(x, (int, float)) and not isinstance(x, bool) and low <= x <= 1 for x in n)):
            raise HarnessError("%s.%s must be two numbers, each %d to 1" % (path, key, low))
        return [repr(float(x)) for x in n]

    known = PAD_BUTTONS if pad else MOUSE_BUTTONS
    held = v.get("hold", [])
    if not isinstance(held, list) or not all(isinstance(b, str) and b in known for b in held):
        raise HarnessError("%s.hold must list buttons of %s" % (path, " ".join(sorted(known))))
    if not pad and "at" not in v:
        raise HarnessError("%s needs at with frames" % path)
    if pad and not {"hold", "left", "right", "triggers"} & set(v):
        raise HarnessError("%s holds nothing for its frames" % path)
    held = "+".join(held) or "-"
    frames = str(span_frames(first, whole(v, "frames", path, 1), rate, path + ".frames"))
    if pad:
        return " ".join(words + ["play", held] + pair("left", -1) + pair("right", -1) + pair("triggers", 0) + [frames])
    return " ".join(words + ["play"] + pair("at", 0) + [held, frames])


def signature_params(sig, path):
    m = re.fullmatch(r"\s*(.+?)\s*\((.*)\)\s*(const)?\s*", sig)
    if not m:
        raise HarnessError("%s.signature is not a signature as the game writes it" % path)
    result = m.group(1).strip()
    if result not in RESULT_TYPES and not result.endswith("*"):
        raise HarnessError("%s.signature: the harness cannot take a result of type %s" % (path, result))
    inner = m.group(2).strip()
    params = [p.strip() for p in inner.split(",")] if inner else []
    if len(params) > LINE_WORDS:
        raise HarnessError("%s.signature: more than %d parameters" % (path, LINE_WORDS))
    for p in params:
        if p not in CALL_TYPES:
            raise HarnessError("%s.signature: the harness cannot pass a parameter of type %s" % (path, p))
    return params


def call_arg(value, param, path, classes):
    if param in ("f32", "float"):
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise HarnessError("%s must be a number for %s" % (path, param))
        return repr(float(value))
    if param in ("f64", "double"):
        if isinstance(value, bool) or not isinstance(value, (int, float)):
            raise HarnessError("%s must be a number for %s" % (path, param))
        return repr(float(value))
    if param in ("s32", "int", "u32", "u16", "s16", "u8", "s8"):
        lo, hi = {"s32": (-2**31, 2**31 - 1), "int": (-2**31, 2**31 - 1), "u32": (0, 2**32 - 1), "u16": (0, 65535),
                  "s16": (-32768, 32767), "u8": (0, 255), "s8": (-128, 127)}[param]
        if isinstance(value, bool) or not isinstance(value, int) or not lo <= value <= hi:
            raise HarnessError("%s must be a whole number from %d to %d for %s" % (path, lo, hi, param))
        return str(value)
    if param == "bool":
        if not isinstance(value, bool):
            raise HarnessError("%s must be true or false" % path)
        return "true" if value else "false"
    if param == "const char *":
        if not isinstance(value, str) or any(c in value for c in "\t\r\n"):
            raise HarnessError("%s must be a string with no tab or line end" % path)
        return value
    if param in VEC_TYPES:
        # Revision 8: a live actor's place, `object:<name>#<n>` or `class:<Class>#<n>` (its position as the game holds it).
        if isinstance(value, str) and value != "player":
            return object_ref(value, path, classes)
        if not (isinstance(value, list) and len(value) == 3 and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in value)):
            raise HarnessError("%s must be [x, y, z]" % path)
        return " ".join(repr(float(v)) for v in value)
    if param in OBJECT_TYPES:
        return value if value == "player" else object_ref(value, path, classes)
    raise HarnessError("%s: the harness cannot pass a parameter of type %s" % (path, param))


def scope_of(c, path):
    """A check's `scope`: absent (the test's own mods) or "installation" (it reads what every installed mod adds to: the
    Mods screen's lines and pages, the mod log's notices, pages and last entry, a count of mods). Judged here like any
    check; a run that installs other mods beside the test's (two tests together) leaves it to the test's own run."""
    if "scope" in c and c["scope"] != "installation":
        raise HarnessError("%s.scope is \"installation\" or absent" % path)


def read_expect(t, bare, steps, folder):
    expect = t["expect"]
    if not isinstance(expect, list):
        raise HarnessError("expect must be a list")
    pictures = {s["picture"] for s in steps if "picture" in s}
    out = []
    not_here = []
    for i, c in enumerate(expect):
        path = "expect[%d]" % i
        if not isinstance(c, dict):
            raise HarnessError("%s is not an object" % path)
        if "systems" in c:
            # A check of what a service gives on some systems only (one a platform answers ABSENT): it holds
            # where its system is named and is listed as not checked elsewhere.
            systems = c["systems"]
            if (not isinstance(systems, list) or not systems or not all(isinstance(s, str) for s in systems)
                    or not set(systems) <= SYSTEMS):
                raise HarnessError("%s.systems is a list of %s" % (path, ", ".join(sorted(SYSTEMS))))
            c = {k: v for k, v in c.items() if k != "systems"}
            if HOST_SYSTEM not in systems:
                not_here.append({"check": path, "systems": systems})
                continue
        if "fact" in c:
            keys_known(c, path, {"fact", "when", "frames", "within", "beyond", "matching", "field", "scope"} | FACT_OPS)
            scope_of(c, path)
            if bare:
                raise HarnessError("%s: a bare test checks only the log, pictures and sound" % path)
            op, value, within = read_check(c, path, {"within", "count", "far", "rises"})
            # `matching`: only the writes whose value has it (as `has` reads) are checked, so `count`, `absent`
            # and the rest speak of one mod's or one word's writes of a key many write ("modlog", "fx.*").
            matching = None
            if "matching" in c:
                matching = c["matching"]
                if not isinstance(matching, dict) or not matching:
                    raise HarnessError("%s.matching takes an object with at least one key" % path)
            # `field`: the check reads one member of each write's object value, a dotted path ("particles",
            # "at.x"); a write without it reads as no value, which no comparison takes.
            field = None
            if "field" in c:
                field = c["field"]
                if not isinstance(field, str) or not re.fullmatch(r"[A-Za-z_][A-Za-z0-9_]*(\.[A-Za-z_][A-Za-z0-9_]*)*", field):
                    raise HarnessError("%s.field is a dotted path of names" % path)
                if op in ("absent", "exists", "count"):
                    raise HarnessError("%s.field goes with a comparison, not %s" % (path, op))
            when = text(c, "when", path) if "when" in c else "last"
            if when not in ("last", "first", "any", "all"):
                raise HarnessError("%s.when must be last, first, any or all" % path)
            frames = None
            if "frames" in c:
                frames = c["frames"]
                if not (isinstance(frames, list) and len(frames) == 2 and all(isinstance(f, int) and not isinstance(f, bool) for f in frames)):
                    raise HarnessError("%s.frames must be [first, last]" % path)
            out.append({"kind": "fact", "key": fact_key(c["fact"], path + ".fact"), "op": op, "value": value,
                        "within": within, "when": when, "frames": frames, "matching": matching, "field": field,
                        "source": c})
        elif "log" in c or "no_log" in c:
            keys_known(c, path, {"log", "no_log", "times", "scope"})
            scope_of(c, path)
            if ("log" in c) == ("no_log" in c):
                raise HarnessError("%s: log and no_log are separate checks" % path)
            key = "log" if "log" in c else "no_log"
            pattern = library_in(text(c, key, path))
            times = c.get("times")
            if times is not None and (key != "log" or not isinstance(times, int) or isinstance(times, bool) or times < 0):
                raise HarnessError("%s.times must be a whole number of at least 0, on a log check" % path)
            try:
                re.compile(pattern)
            except re.error:
                raise HarnessError("%s.%s is not a regular expression" % (path, key))
            out.append({"kind": key, "pattern": pattern, "times": times, "source": c})
        elif "picture" in c:
            keys_known(c, path, {"picture", "like", "unlike", "within", "beyond", "box", "mean_rgb", "one_colour"})
            name = text(c, "picture", path)
            if name not in pictures:
                raise HarnessError("%s: no step takes a picture named %s" % (path, name))
            box = None
            if "box" in c:
                box = c["box"]
                if not (isinstance(box, list) and len(box) == 4 and all(isinstance(v, int) and not isinstance(v, bool) and v >= 0 for v in box)):
                    raise HarnessError("%s.box must be [x, y, w, h] in pixels" % path)
            if "mean_rgb" in c:
                rgb = c["mean_rgb"]
                if box is None or "within" not in c or any(k in c for k in ("like", "unlike", "beyond")):
                    raise HarnessError("%s: mean_rgb takes box and within, nothing else" % path)
                if not (isinstance(rgb, list) and len(rgb) == 3 and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in rgb)):
                    raise HarnessError("%s.mean_rgb must be three numbers" % path)
                if "one_colour" in c and c["one_colour"] is not True:
                    raise HarnessError("%s.one_colour is true or absent" % path)
                out.append({"kind": "mean_rgb", "picture": name, "box": box, "rgb": rgb, "within": number(c, "within", path),
                            "one_colour": c.get("one_colour") is True, "source": c})
                continue
            if "one_colour" in c:
                raise HarnessError("%s: one_colour goes with mean_rgb" % path)
            if ("like" in c) == ("unlike" in c):
                raise HarnessError("%s needs like or unlike" % path)
            mode = "like" if "like" in c else "unlike"
            limit_key = "within" if mode == "like" else "beyond"
            if limit_key not in c or not isinstance(c[limit_key], dict):
                raise HarnessError("%s: %s needs %s: {\"rmse\": r}" % (path, mode, limit_key))
            keys_known(c[limit_key], path + "." + limit_key, {"rmse"})
            if "rmse" not in c[limit_key]:
                raise HarnessError("%s.%s needs rmse" % (path, limit_key))
            out.append({"kind": mode, "picture": name, "ref": text(c, mode, path), "rmse": number(c[limit_key], "rmse", path + "." + limit_key),
                        "box": box, "source": c})
        elif "save_file" in c:
            # A file of the run's save folder at the end: "same" as the test's own copy (saves), or "absent".
            keys_known(c, path, {"save_file", "is"})
            name = text(c, "save_file", path)
            if not save_name_ok(name):
                raise HarnessError("%s.save_file is a path in the save root, by forward slashes (RMGE/Nebula.sav)" % path)
            state = text(c, "is", path) if "is" in c else ""
            if state not in ("same", "absent"):
                raise HarnessError("%s.is must be same or absent" % path)
            if state == "same" and ("saves" not in t or not (folder / str(t["saves"]) / name).is_file()):
                raise HarnessError("%s: same needs the file in the test's saves folder" % path)
            out.append({"kind": "save_file", "name": name, "is": state, "source": c})
        elif "sound" in c:
            keys_known(c, path, {"sound", "rms"})
            s, r = c["sound"], c.get("rms")
            if not (isinstance(s, list) and len(s) == 2 and all(isinstance(v, int) and not isinstance(v, bool) for v in s)):
                raise HarnessError("%s.sound must be [first_frame, last_frame]" % path)
            if not (isinstance(r, list) and len(r) == 2 and all(isinstance(v, (int, float)) and not isinstance(v, bool) for v in r)):
                raise HarnessError("%s.rms must be [low, high] in dBFS" % path)
            out.append({"kind": "sound", "frames": s, "rms": r, "source": c})
        else:
            raise HarnessError("%s is not a check this harness knows (fact, log, no_log, picture, save_file, sound)" % path)
    return out, not_here


# --- Pictures (PPM in, PNG out and in) ---------------------------------------------------------------------------------

def read_ppm(path):
    data = pathlib.Path(path).read_bytes()
    fields, at = [], 0
    while len(fields) < 4:
        while data[at:at + 1].isspace():
            at += 1
        if data[at:at + 1] == b"#":
            while data[at:at + 1] not in (b"\n", b""):
                at += 1
            continue
        start = at
        while at < len(data) and not data[at:at + 1].isspace():
            at += 1
        if at >= len(data):
            raise ValueError("the picture's header is cut short")
        fields.append(data[start:at])
    at += 1
    if fields[0] != b"P6" or int(fields[3]) != 255:
        raise ValueError("not an 8-bit P6 picture")
    w, h = int(fields[1]), int(fields[2])
    return w, h, data[at:at + w * h * 3]


def write_png(path, w, h, rgb):
    raw = b"".join(b"\0" + rgb[y * w * 3:(y + 1) * w * 3] for y in range(h))

    def chunk(kind, body):
        return struct.pack(">I", len(body)) + kind + body + struct.pack(">I", zlib.crc32(kind + body) & 0xFFFFFFFF)
    png = b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 2, 0, 0, 0))
    png += chunk(b"IDAT", zlib.compress(raw, 6)) + chunk(b"IEND", b"")
    pathlib.Path(path).write_bytes(png)


def read_png(path):
    """An 8-bit RGB or RGBA PNG, not interlaced, as (width, height, RGB bytes)."""
    data = pathlib.Path(path).read_bytes()
    if data[:8] != b"\x89PNG\r\n\x1a\n":
        raise ValueError("not a PNG")
    at, idat, w = 8, b"", None
    while at < len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        body = data[at + 8:at + 8 + length]
        at += 12 + length
        if kind == b"IHDR":
            w, h, depth, colour, _, _, interlace = struct.unpack(">IIBBBBB", body)
            if depth != 8 or colour not in (2, 6) or interlace != 0:
                raise ValueError("only 8-bit RGB or RGBA, not interlaced")
            bpp = 3 if colour == 2 else 4
        elif kind == b"IDAT":
            idat += body
        elif kind == b"IEND":
            break
    if w is None:
        raise ValueError("no IHDR")
    raw = zlib.decompress(idat)
    stride = w * bpp
    out = bytearray(h * w * 3)
    prev = bytearray(stride)
    for y in range(h):
        f = raw[y * (stride + 1)]
        line = bytearray(raw[y * (stride + 1) + 1:(y + 1) * (stride + 1)])
        for x in range(stride):
            a = line[x - bpp] if x >= bpp else 0
            b = prev[x]
            c = prev[x - bpp] if x >= bpp else 0
            if f == 1:
                line[x] = (line[x] + a) & 255
            elif f == 2:
                line[x] = (line[x] + b) & 255
            elif f == 3:
                line[x] = (line[x] + (a + b) // 2) & 255
            elif f == 4:
                p = a + b - c
                pa, pb, pc = abs(p - a), abs(p - b), abs(p - c)
                line[x] = (line[x] + (a if pa <= pb and pa <= pc else b if pb <= pc else c)) & 255
            elif f != 0:
                raise ValueError("bad filter")
        for x in range(w):
            out[(y * w + x) * 3:(y * w + x) * 3 + 3] = line[x * bpp:x * bpp + 3]
        prev = line
    return w, h, bytes(out)


def rmse(a, b, w, box):
    x0, y0, bw, bh = box if box else (0, 0, w, len(a) // (3 * w))
    total, count = 0, 0
    for y in range(y0, y0 + bh):
        row = (y * w + x0) * 3
        pa, pb = a[row:row + bw * 3], b[row:row + bw * 3]
        total += sum((p - q) * (p - q) for p, q in zip(pa, pb))
        count += len(pa)
    return math.sqrt(total / count) if count else 0.0


# --- Installing mods ------------------------------------------------------------------------------------------------

OFFSET, PRIME, MASK = 14695981039346656037, 1099511628211, 0xFFFFFFFFFFFFFFFF


def fnv(h, data):
    for b in data:
        h = ((h ^ b) * PRIME) & MASK
    return h


def code_token(library):
    """The code consent token the game keeps in mods.ini (runtime/src/mods.cpp plugin_token), for a library's folder."""
    h = OFFSET
    for path in sorted(p for p in library.parent.iterdir() if p.is_file()):
        h = fnv(h, path.name.encode("utf-8") + b"\0")
        h = fnv(h, path.read_bytes() + b"\0")
    return "%016x" % fnv(OFFSET, ("%016x" % h).encode())


def permission_digest(declared):
    """consent.md 1.2 (runtime mod_consent.cpp permission_digest): FNV-1a 64 over the name and each host, lowercased
    (A-Z), sorted in byte order, each followed by a 0 byte; `why` is not in it."""
    h = fnv(OFFSET, declared["name"].encode("utf-8") + b"\0")
    hosts = ["".join(chr(ord(c) + 32) if "A" <= c <= "Z" else c for c in host) for host in declared.get("hosts", [])]
    for host in sorted(hosts, key=lambda text: text.encode("utf-8")):
        h = fnv(h, host.encode("utf-8") + b"\0")
    # net.roots (consent.md 1.2): "roots" and each file as written, sorted in byte order, when there are any.
    roots = declared.get("roots", [])
    if roots:
        h = fnv(h, b"roots\0")
        for root in sorted(roots, key=lambda text: text.encode("utf-8")):
            h = fnv(h, root.encode("utf-8") + b"\0")
    return "%016x" % h


def ini_escaped(text):
    """A value as mods.ini keeps it (runtime/src/mods.cpp escape_key): % = [ ] and line ends as %XX."""
    return "".join("%%%02X" % ord(c) if c in "%=[]\r\n" else c for c in text)


def plain_number(value):
    """A number as the Mods page stores it: the shortest decimal that reads back, in plain digits (20000, 80.5)."""
    if isinstance(value, int):
        return str(value)
    if value != value or value in (float("inf"), float("-inf")):
        raise ValueError("not finite")
    if value == 0:
        return "0"
    text = repr(value)
    if "e" in text and 1e-4 <= abs(value) < 1e15:
        text = format(decimal.Decimal(text), "f")
    return text[:-2] if text.endswith(".0") else text


def option_lines(mod_folder, manifest, options):
    """A test's stored options ("options" on a mod entry: {"<key>": value}) as the Mods page keeps them in mods.ini:
    a toggle true or false as choice.<key>=on or off, a choice's value id (a string) as choice.<key>=<id>, a number as
    choice.<key>=<plain digits>, a text (a string) as text.<key>=<escaped text>. A value of the option's kind is stored
    as given, so a test can store one the option does not take (a number outside its range, an id it does not list); an
    option the mod does not have, a key option (bound in Controls), or a value of another kind is a harness error."""
    kinds = {o.get("key"): o.get("kind") for o in manifest.get("options", []) if isinstance(o, dict)}
    lines = ""
    for key, value in options.items():
        if key not in kinds:
            raise HarnessError("%s: options names %s, which the mod does not have" % (mod_folder, key))
        kind = kinds[key]
        wrong = HarnessError("%s: options.%s must be %s for a %s option" % (
            mod_folder, key, {"toggle": "true or false", "number": "a number", "choice": "a value id (a string)",
                              "text": "a string"}.get(kind, "nothing (it is bound in Controls)"), kind))
        if kind == "toggle":
            if not isinstance(value, bool):
                raise wrong
            lines += "choice.%s=%s\n" % (ini_escaped(key), "on" if value else "off")
        elif kind == "number":
            if isinstance(value, bool) or not isinstance(value, (int, float)):
                raise wrong
            try:
                lines += "choice.%s=%s\n" % (ini_escaped(key), plain_number(value))
            except ValueError:
                raise wrong
        elif kind == "choice":
            if not isinstance(value, str) or not value or any(c in value for c in "%=[]\r\n"):
                raise wrong
            lines += "choice.%s=%s\n" % (ini_escaped(key), value)
        elif kind == "text":
            if not isinstance(value, str):
                raise wrong
            lines += "text.%s=%s\n" % (ini_escaped(key), ini_escaped(value))
        else:
            raise wrong
    return lines


def keep_options(ini, mod_id, lines):
    """A kept mod's options changed in place (a test continuing from another): in its [id] section of mods.ini, each
    option's old lines (option.<key>, choice.<key>, text.<key>) give way to the new ones at the section's end, as the
    Mods screen's writer keeps one section a mod with its option lines last."""
    wanted = [line for line in lines.splitlines() if line]
    keys = {line.split("=", 1)[0].split(".", 1)[1] for line in wanted}
    old = ini.read_text(encoding="utf-8").splitlines() if ini.exists() else []
    head = "[%s]" % ini_escaped(mod_id)
    if head not in old:
        raise HarnessError("the kept mod %s has no section in mods.ini" % mod_id)
    out = []
    inside = False
    for line in old:
        if line.startswith("[") and line.endswith("]"):
            if inside:
                out += wanted
            inside = line == head
        elif inside and "=" in line and "." in line.split("=", 1)[0]:
            kind, key = line.split("=", 1)[0].split(".", 1)
            if kind in ("option", "choice", "text") and key in keys:
                continue
        out.append(line)
    if inside:
        out += wanted
    ini.write_text("\n".join(out) + "\n", encoding="utf-8")


def keep_enabled(ini, place, enabled):
    """A kept mod switched on or off in place (a test continuing from another): its section's enabled line, as the
    Mods screen writes it (enabled=1 or enabled=0); the other lines and sections stay."""
    old = ini.read_text(encoding="utf-8").splitlines() if ini.exists() else []
    head = "[%s]" % ini_escaped(place)
    if head not in old:
        raise HarnessError("the kept mod %s has no section in mods.ini" % place)
    want = "enabled=%d" % (1 if enabled else 0)
    out, inside, written = [], False, False
    for line in old:
        if line.startswith("[") and line.endswith("]"):
            if inside and not written:
                out.append(want)
            inside, written = line == head, False
        elif inside and line.startswith("enabled="):
            line, written = want, True
        out.append(line)
    if inside and not written:
        out.append(want)
    ini.write_text("\n".join(out) + "\n", encoding="utf-8")


def remove_kept(settings, mod_folder, folder=None):
    """A mod kept from the test before taken away as a player deletes it: its folder under the run's mods goes; what
    the game keeps about it elsewhere (its mods.ini section, its saved data) stays, as it would for the player.
    Returns its id."""
    manifest = load_json(mod_folder / "luma.json")
    mod_id = manifest.get("id")
    target = settings / "mods" / (folder or mod_id)
    if not target.is_dir():
        raise HarnessError("remove: %s is not installed (it must be kept from the test this one continues from)" % mod_id)
    shutil.rmtree(target)
    return mod_id


# What a restart keeps of Nebula's data folder (platform_paths.h nebula_data_directory: a run's is in <run>/appdata,
# run_data_folder): every mod's own data folder, mod-data/<id> (services/fs.md 2;
# a removed mod's stays until the player forgets it, services/mods.md 8), and the Exchange folder, the player's and the
# granted mods' (services/fs.md 2). Diagnostics are not carried: each run makes its own; nor is the shader cache, unless the
# test asks for it ("keeps_cache": what a start loads of the one before it).
CARRIED_DATA = ("mod-data", "Exchange")


def run_data_folder(run_folder):
    """Nebula's data folder of a run: where its game keeps mod-data and Exchange. run_one names <run>/appdata as the
    variable the game finds it by: LOCALAPPDATA on Windows and XDG_DATA_HOME on Linux (<var>/Nebula), HOME on macOS
    (<var>/Library/Application Support/Nebula)."""
    if platform.system() == "Darwin":
        return run_folder / "appdata" / "Library" / "Application Support" / "Nebula"
    return run_folder / "appdata" / "Nebula"


def carry_data(previous, run_folder, cache=False):
    """continue_from: the mods' data and the Exchange folder as the test before left them come along (test-harness.md);
    links inside stay links (services-fs 5: a player may move a folder away and link it)."""
    for sub in CARRIED_DATA + (("shadercache",) if cache else ()):
        source = run_data_folder(previous) / sub
        if source.is_dir():
            shutil.copytree(source, run_data_folder(run_folder) / sub, symlinks=True)


def install(settings, mod_folder, code_allowed, order, kept=False, permissions="allow", broken_ok=False, folder=None, options=None,
            enabled=True, copy=None, pack=None):
    """A mod folder holding luma.json (the base's form, as examples/luma-hello) into the run's mods, on, in order.
    kept: the mods an earlier test left (continue_from) stay as they are, with their data; only new ids are added.
    permissions: "allow", "deny" or {name: "allow"|"deny"}: each declared permission's answer, as the consent screen
    records a player's (consent.md 1.2; a name the object leaves out is allowed).
    broken_ok: a mod the test expects not to load (loads false) may have a luma.json that is not JSON on purpose: it is
    placed as it is, under its folder's name, as the game names a mod whose manifest cannot be read (mod-log 1).
    enabled: None for a kept mod whose switch stays as the test before left it.
    copy: k for the test's copy k of the mod ("copies"): placed with the id <id>-<k>, its luma.json saying so.
    pack: the id of the modpack it is a member of (the test's "pack"): placed and named as the game's import of a .lumas
    does (mod_import.cpp), and the id returned is the one it runs under."""
    switch = True if enabled is None else enabled
    try:
        manifest = load_json(mod_folder / "luma.json")
    except HarnessError:
        if not broken_ok:
            raise
        target = settings / "mods" / mod_folder.name
        if target.exists():
            if kept:
                return mod_folder.name
            raise HarnessError("two mods have the id %s" % mod_folder.name)
        shutil.copytree(mod_folder, target)
        with (settings / "mods.ini").open("a", encoding="utf-8") as out:
            out.write("[%s]\nenabled=1\norder=%d\n" % (mod_folder.name, order))
        return mod_folder.name
    mod_id = manifest.get("id")
    if not isinstance(mod_id, str) or not mod_id:
        raise HarnessError("%s/luma.json has no id" % mod_folder)
    if copy is not None:
        mod_id = "%s-%d" % (mod_id, copy)
        if len(mod_id) > 64:
            raise HarnessError("%s: the copy's id %s is over 64 characters" % (mod_folder, mod_id))
        manifest = dict(manifest, id=mod_id, name=mod_id)
    # The previous runtime's form would install with no code and fail far from here: named at once instead.
    if "plugins" in manifest:
        raise HarnessError("%s/luma.json has \"plugins\": a mod's code is code/<platform>/mod.<ending> with "
                           "\"code\": {\"platforms\": [...]} (docs/modding/reference/luma-json.md)" % mod_folder)
    if not isinstance(manifest.get("format"), str):
        raise HarnessError("%s/luma.json: format must be \"1.0\", a string (docs/modding/reference/luma-json.md)"
                           % mod_folder)
    libraries = []
    # luma.md 6: code/<platform>/mod.<ending> by `code.platforms` alone. A mod whose code is for other platforms
    # only has no library here: the game says it has no version for this device.
    code = manifest.get("code")
    platforms = code.get("platforms") if isinstance(code, dict) else None
    if isinstance(platforms, list) and HOST["platform"] in platforms:
        rel = HOST["code"]
        if not (mod_folder / rel).is_file():
            raise HarnessError("%s: the code %s is missing (building is not the runner's job)" % (mod_folder, rel))
        libraries.append(rel)
    place = folder or mod_id
    target = settings / "mods" / place
    if pack is not None:
        place = mod_id = "%s+%s" % (pack, mod_id)
        target = settings / "mods" / "packs" / pack / "members" / manifest["id"]
    if target.exists():
        if kept:
            if options:
                keep_options(settings / "mods.ini", place, option_lines(mod_folder, manifest, options))
            if enabled is not None:
                keep_enabled(settings / "mods.ini", place, enabled)
            return mod_id
        raise HarnessError("two mods have the id %s (a second copy takes \"folder\")" % mod_id)
    shutil.copytree(mod_folder, target)
    if copy is not None:
        (target / "luma.json").write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    ini = settings / "mods.ini"
    if kept and ini.exists() and "[%s]" % ini_escaped(place) in ini.read_text(encoding="utf-8").splitlines():
        # A mod removed earlier in the chain comes back: its section stayed (remove_kept), so the player's answers in
        # it hold again, as for a player putting the folder back; only its options and switch are this test's.
        if options:
            keep_options(ini, place, option_lines(mod_folder, manifest, options))
        keep_enabled(ini, place, switch)
        return mod_id
    lines = "[%s]\nenabled=%d\norder=%d\n" % (place, 1 if switch else 0, order)
    if code_allowed and libraries:
        lines += "code_ok=%s\n" % code_token(target / libraries[0])
    # The player's answers as the consent screen records them (consent.md 1.2): every declared permission answered.
    declared = [p for p in manifest.get("permissions", []) if isinstance(p, dict) and isinstance(p.get("name"), str)]
    names = {p["name"] for p in declared}
    if isinstance(permissions, dict):
        for name, answer in permissions.items():
            if name not in names:
                raise HarnessError("%s: permissions names %s, which the mod does not ask for" % (mod_folder, name))
            if answer not in ("allow", "deny"):
                raise HarnessError("%s: the answer for %s must be allow or deny" % (mod_folder, name))
    for p in declared if permissions != "ask" else []:
        wanted = permissions if isinstance(permissions, str) else permissions.get(p["name"], "allow")
        lines += "permission.%s=%s %s\n" % (p["name"], "yes" if wanted == "allow" else "no", permission_digest(p))
    if options:
        lines += option_lines(mod_folder, manifest, options)
    with ini.open("a", encoding="utf-8") as out:
        out.write(lines)
    return mod_id


def install_game_half(settings, library):
    if not library.is_file():
        raise HarnessError("%s is not there (the game half)" % library)
    if (settings / "mods" / GAME_HALF_ID).exists():
        return  # kept from the test this one continues
    folder = settings / "staging-game-half"
    (folder / "code" / HOST["platform"]).mkdir(parents=True)
    shutil.copyfile(library, folder / HOST["code"])
    (folder / "luma.json").write_text(json.dumps({
        "format": "1.0", "id": GAME_HALF_ID, "name": GAME_HALF_ID, "summary": "The test runner's game half.",
        "authors": ["keepvaibin"], "version": RUNNER_VERSION + ".0", "game": {"id": "RMG"},
        "code": {"platforms": [HOST["platform"]]}}, indent=2), encoding="utf-8")
    install(settings, folder, True, 0)
    shutil.rmtree(folder)


# --- One run ----------------------------------------------------------------------------------------------------------

def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for block in iter(lambda: f.read(1 << 20), b""):
            h.update(block)
    return h.hexdigest()


def run_diagnostics(test, args):
    """The game's --diagnostics for a run: the runner's own (--diagnostics, for every run) then the test's, once each."""
    given = [d for d in (args.diagnostics or "").split(",") if d]
    return given + [d for d in test.get("diagnostics", []) if d not in given]


def plan_text(test, out):
    lines = ["harness 1", "out %s" % out, "bare %d" % (1 if test["bare"] else 0)]
    if not test["has_stage"] and test.get("clock", "title") == "title":
        lines.append("clock title")
    if test.get("device", "keyboard") == "pad":
        lines.append("device pad")
    if test.get("time", "steps") == "real":
        lines.append("time real")
    if test.get("memory"):
        lines.append("memory %d" % test["memory"] + (" census %d" % test["census"] if test.get("census") else "") +
                     (" callers" if test.get("callers") else ""))
    if test.get("paths"):
        lines.append("paths %s" % test["paths"])
    lines += test["setup"]
    for s in test["steps"]:
        if s["at"] is not None:
            lines.append("step %d %s" % (s["at"], s["line"]))
        elif s.get("menu"):
            lines.append("step menu %d do %s" % (s["limit_ms"], "\t".join(s["menu"]).encode("utf-8").hex()))
        else:
            lines.append("step menu %d fact" % s["limit_ms"] if s["action"] == "menu" else "step after %s" % s["line"])
            a = s["after"]
            if a[0] == "log":
                lines.append("cond log %s" % a[1])
            else:
                _, key, op, value, within, fresh = a
                lines.append("cond %s %s %s %s %s" % ("next" if fresh else "fact", key, op, "-" if within is None else repr(float(within)),
                                                        json.dumps(value if op not in ("exists", "absent") else True,
                                                                   ensure_ascii=False, separators=(",", ":"))))
            if s["action"] != "menu":
                lines.append("timeout %d" % s["timeout"])
    for line in lines:
        game = line[len("setup "):] if line.startswith("setup ") else None
        if game is None and line.startswith("step ") and " game " in line:
            game = line.split(" game ", 1)[1]
        if game is None:
            continue
        given = line if line.startswith("setup ") else game
        if len(given.encode("utf-8")) > LINE_BYTES or (not game.startswith("call ") and len(given.split(" ")) > LINE_WORDS):
            raise HarnessError("the plan line %r is longer than the game half takes (%d bytes, %d words)" % (given[:60], LINE_BYTES, LINE_WORDS))
    return "\n".join(lines) + "\n"


FREE_PORT = re.compile(r"[a-z0-9][a-z0-9-]{0,31}")


def free_ports(test):
    """A TCP port free on this computer for each name the test's mod options ask for ({"free_port": "<name>"}): the
    system picks each (a socket bound to port 0 on 127.0.0.1); all are held until every one is picked, so two names never
    get one port, and two runs side by side get their own."""
    names = sorted({v["free_port"] for m in test["mods"] for v in m["options"].values() if isinstance(v, dict)})
    held, ports = [], {}
    try:
        for name in names:
            s = socket.socket(socket.AF_INET, socket.SOCK_STREAM)
            held.append(s)
            s.bind(("127.0.0.1", 0))
            ports[name] = s.getsockname()[1]
    finally:
        for s in held:
            s.close()
    return ports


def with_ports(options, ports):
    """A mod entry's options with each {"free_port": "<name>"} replaced by the run's port of that name, and each
    {"free_port": "<name>", "text": "...{port}..."} by its text with that port in it."""
    def given(v):
        if not isinstance(v, dict):
            return v
        port = ports[v["free_port"]]
        return v["text"].replace("{port}", str(port)) if "text" in v else port
    return {k: given(v) for k, v in options.items()}


def mod_place(settings, mod_id):
    """The folder of an installed mod by the id it runs under: a modpack's member's is in its pack."""
    pack, plus, member = mod_id.partition("+")
    return settings / "mods" / "packs" / pack / "members" / member if plus else settings / "mods" / mod_id


def write_pack(settings, pack, manifests):
    """The installed pack's pack.json (docs/modding/reference/pack-json.md) over the members placed."""
    members = [{"id": m["id"], "version": m.get("version", "1.0.0"), "file": "mods/%s.luma" % m["id"], "required": False}
               for m in manifests]
    body = {"format": "1.0", "id": pack, "name": pack, "version": "1.0.0", "mods": members}
    (settings / "mods" / "packs" / pack / "pack.json").write_text(json.dumps(body, indent=2) + "\n", encoding="utf-8")


def place_mods(test, settings, previous, frozen, ports=None):
    """The test's mods into the run's settings, in order, each one's libraries frozen, and the safe start asked or left
    from a crash. Returns the placed mods ((id, mod) pairs) and the game's extra arguments (--import, --safe-start).
    Every platform's adapter places them so (run_one, and the Android adapter)."""
    mod_ids, imports = [], []
    if ports is None:
        ports = free_ports(test)
    later = 0  # the places in the order the copies before took past their entry's own
    for i, m in enumerate(test["mods"]):
        if m["install"] == "import":
            # Not placed: the game imports it as "Open with" starts it (--import), a .luma file or a folder,
            # through the validator; each line of its result page is the fact import.<file name> (4).
            if m["loads"]:
                raise HarnessError("the imported mod %s: an import adds it for the next start, so it takes loads false"
                                   % m["path"])
            # A Nebula.sav too: the same start's "Open with" takes a save (row SI1).
            if not (m["path"].is_file() if m["path"].suffix in (".luma", ".sav") else (m["path"] / "luma.json").is_file()):
                raise HarnessError("the imported file %s is not there (a .luma file, a .sav file or a folder with luma.json)" % m["path"])
            imports += ["--import", str(m["path"].resolve())]
            continue
        if m["path"].suffix == ".luma":
            raise HarnessError("the mod %s: a .luma is installed by the game's import (install \"import\"); a placed mod "
                               "is its folder" % m["path"])
        if m["loose"]:
            if not m["path"].is_dir() or (m["path"] / "luma.json").exists():
                raise HarnessError("the loose mod %s must be a folder without a luma.json" % m["path"])
            mod_ids.append((install(settings, m["path"], False, i + 1 + later, kept=previous is not None, broken_ok=True),
                            dict(m, has_code=False)))
            continue
        if not (m["path"] / "luma.json").is_file():
            raise HarnessError("the mod %s has no luma.json" % m["path"])
        if m["remove"]:
            mod_ids.append((remove_kept(settings, m["path"], m["folder"]), dict(m, has_code=False)))
            continue
        for k in range(1, m["copies"] + 1):
            mod_id = install(settings, m["path"], m["code"] == "allow", i + 1 + later + k - 1, kept=previous is not None,
                             permissions="ask" if m["code"] == "ask" else m["permissions"],
                             broken_ok=not m["loads"] and m["enabled"], folder=m["folder"],
                             options=with_ports(m["options"], ports),
                             enabled=m["enabled"] if m["enabled_given"] or previous is None else None,
                             copy=k if m["copies"] > 1 else None, pack=test["pack"])
            placed_at = mod_place(settings, mod_id)
            # A mod with no code (luma.json has no "code": content only) is never started, so the host writes no start
            # or refusal line for it and there is no mod.<id>.loaded fact: its test's own facts show its content.
            placed = dict(m) if m["copies"] > 1 else m
            try:
                placed["has_code"] = "code" in load_json(placed_at / "luma.json")
            except HarnessError:
                placed["has_code"] = True
            mod_ids.append((mod_id, placed))
            for lib in sorted(placed_at.rglob("*" + HOST["ending"])):
                frozen["mods/%s/%s" % (mod_id, lib.relative_to(placed_at).as_posix())] = sha256(lib)
        later += m["copies"] - 1
    if test["pack"] is not None:
        write_pack(settings, test["pack"], [load_json(m["path"] / "luma.json") for m in test["mods"]])
    if test["safe_start"] == "asked":
        imports += ["--safe-start", "1"]
    elif test["safe_start"] in ("crash", "crash-code"):
        (settings / "mods").mkdir(parents=True, exist_ok=True)
        code = b"1" if test["safe_start"] == "crash-code" else b"0"
        (settings / "mods" / ".crash").write_bytes(b"nebula crash 1\nphase play\ncode " + code + b"\n")
    return mod_ids, imports


def stage_ready_word(st, path):
    """A stage's "ready": "player" (the default: the player takes input) or "loaded" (the stage is the asked one and scenario,
    for a stage with no player: the file select, a movie's stage; N-1017). The line's last word for "loaded", else nothing."""
    ready = st.get("ready", "player")
    if ready not in ("player", "loaded"):
        raise HarnessError("%s.ready is \"player\" or \"loaded\"" % path)
    return " loaded" if ready == "loaded" else ""


def write_run_settings(test, settings):
    """The run's settings file: the window's size, the test's language, VSync off for a fixed-step run, and the test's own settings
    (tools/verify/settings_args.py)."""
    assignments = ["GALAXY_WINDOW_WIDTH=%d" % test["window"][0], "GALAXY_WINDOW_HEIGHT=%d" % test["window"][1]]
    if test["language"] is not None:
        assignments.append("GALAXY_LANGUAGE=%s" % LANGUAGES[test["language"]])
    if GPU is not None:
        assignments.append("GALAXY_GPU=%s" % GPU)
    named = {a.partition("=")[0] for a in test.get("settings", [])}
    if test.get("time", "steps") == "steps" and "GALAXY_VSYNC_INTERVAL" not in named:
        # A fixed-step run's frames do not follow the display, so its presents need not wait for the refresh (N-1052:
        # Direct3D's VSync waits where Vulkan's MAILBOX does not, which made the Direct3D suites the gate's slowest).
        # A test that names the setting (the pace suite's real-time runs) keeps its own.
        assignments.append("GALAXY_VSYNC_INTERVAL=0")
    assignments += [a for a in test.get("settings", []) if a.partition("=")[0] not in TEST_HOOKS]
    subprocess.run([sys.executable, "-I", str(TREE / "tools" / "verify" / "settings_args.py"), str(settings)] + assignments,
                   check=True, capture_output=True)


def pak_of(args, bin_folder):
    """The game.pak a run starts: --pak, else the one the bin folder's pak.path names."""
    if getattr(args, "pak", None):
        return pathlib.Path(args.pak)
    if not (bin_folder / "pak.path").is_file():
        raise HarnessError("the bin folder has no pak.path, and no --pak was given")
    return pathlib.Path(bin_folder.joinpath("pak.path").read_text(encoding="utf-8").strip())


# The releases a game.pak may be imported from, by their discs' ids.
DISCS = ("RMGE01", "RMGP01", "RMGJ01", "RMGK01")


def pak_header(pak):
    """A game.pak's 64-byte header (crates/nebula-import/src/cook/store.rs, write_index): the magic, the store version,
    the index's places, then the disc's six-character id at byte 48."""
    try:
        with open(pak, "rb") as f:
            return f.read(64)
    except OSError as error:
        raise HarnessError("the game %s does not open: %s" % (pak, error))


def pak_disc(pak):
    """The disc a game.pak was imported from (RMGE01, RMGP01, RMGJ01, RMGK01), or None when the header has none."""
    return pak_disc_of(pak_header(pak))


def pak_disc_of(head):
    """The disc a game.pak's 64-byte header names, or None."""
    disc = head[48:54].decode("ascii", "replace") if len(head) == 64 else ""
    return disc if disc in DISCS else None


def paks_for(args):
    """The paks named per disc: --pak-for DISC=path (repeated), else LUMA_TEST_PAKS (DISC=path, joined by os.pathsep)."""
    given = list(getattr(args, "pak_for", None) or [])
    if not given and os.environ.get("LUMA_TEST_PAKS"):
        given = [g for g in os.environ["LUMA_TEST_PAKS"].split(os.pathsep) if g]
    paks = {}
    for g in given:
        disc, eq, path = g.partition("=")
        if not eq or disc not in DISCS or not path:
            raise HarnessError("--pak-for %s: give DISC=<game.pak>, DISC one of %s" % (g, ", ".join(DISCS)))
        paks[disc] = pathlib.Path(path)
    return paks


def pak_for(test, args, bin_folder):
    """The game.pak this test runs on: the run's own (pak_of) unless the test needs another disc, then the one named
    for that disc; with none, NotRun."""
    pak = pak_of(args, bin_folder)
    disc = test.get("disc")
    if disc is None or pak_disc(pak) == disc:
        return pak
    other = paks_for(args).get(disc)
    if other is None:
        raise NotRun("needs disc %s: this run's game is %s; give --pak-for %s=<its game.pak>" % (disc, pak_disc(pak) or "of no known disc", disc))
    if pak_disc(other) != disc:
        raise HarnessError("--pak-for %s names %s, a game of %s" % (disc, other, pak_disc(other) or "no known disc"))
    return other


def described(bin_folder, name):
    """A file of the game's self-description: at the bin folder's top (a build folder) or in its luma/ folder (an
    installed version)."""
    for place in (bin_folder / name, bin_folder / "luma" / name):
        if place.is_file():
            return place
    return None


def copy_companions(bin_folder, target):
    """What a player's copy has beside the program and a run must too, where the build has it: the shader compiler and the
    Direct3D runtime the game was built for (without it Windows' own draws, with what that one lacks); and a trial's own shaders
    (dev/, read by a run with a diagnostic on: without it such a run measured the program's own); and the ray tracing denoiser's plug-in
    (without it Ray Traced chosen in play waits for the player's answer). No fonts: the disc's draw every text."""
    for folder in ("dxc", "D3D12", "dev", "plugins"):
        if (pathlib.Path(bin_folder) / folder).is_dir():
            shutil.copytree(pathlib.Path(bin_folder) / folder, pathlib.Path(target) / folder, copy_function=shutil.copy2)


# The address sanitizer's runtime, which a sanitizer build's game modules import (build_windows.ps1 -Sanitize puts it in the bin folder).
SANITIZER_RUNTIME = "clang_rt.*.dll"


def copy_sanitizer_runtime(bin_folder, target, frozen):
    """The sanitizer runtime DLLs of the bin folder, into a run's own bin folder beside the programs (the loader finds a module's
    imports there, N-1062); each is frozen with the rest. A build without sanitizers has none: nothing is copied."""
    for runtime in sorted(pathlib.Path(bin_folder).glob(SANITIZER_RUNTIME)):
        shutil.copy2(runtime, pathlib.Path(target) / runtime.name)
        frozen[runtime.name] = sha256(pathlib.Path(target) / runtime.name)


STORE_VERSION_FUNCTION = "nebula_import_store_version"
ASK_SECONDS = 60


def asked_store_version(library, function=STORE_VERSION_FUNCTION):
    """The number the exported function `function` of `library` gives (the importer's store version: crates/nebula-import c_api.rs),
    asked in a program of its own so that no library stays loaded here; None when it cannot be asked (no such file, not a library, no
    such function, no answer)."""
    code = "import ctypes,sys; f=getattr(ctypes.CDLL(sys.argv[1]), sys.argv[2]); f.restype=ctypes.c_uint32; print(f())"
    try:
        done = subprocess.run([sys.executable, "-I", "-c", code, str(library), function], capture_output=True, text=True,
                              timeout=ASK_SECONDS)
        return int(done.stdout.strip()) if done.returncode == 0 else None
    except (OSError, ValueError, subprocess.SubprocessError):
        return None


def build_store_version(bin_folder):
    """(the store version the game data of this build must have, whose it is): the one its own importer writes, so that an older
    build is played with its own data; this tree's store_version.inc where the importer cannot be asked."""
    asked = asked_store_version(pathlib.Path(bin_folder) / HOST["importer"]) if HOST["importer"] else None
    if asked is not None:
        return asked, "this build's, from its own importer,"
    inc = TREE / "runtime" / "include" / "galaxy" / "store_version.inc"
    if not inc.is_file():
        raise EnvRefused("the importer in %s did not say which game data it writes: is the Nebula folder complete?" % bin_folder)
    return int(inc.read_text(encoding="utf-8").strip()), "this tree's"


def run_pause(args):
    """The pauses of a run (tools/gate/yielding.py): for --yield-lock, and on this PC for an interactive session, which holds the card
    before any scheduled game (tools/gate/interactive.py: the owner's reservation, or a Nebula game on the player's desktop that nobody
    scheduled; this run's own processes are not one). None when not Windows, or when a test kit without the gate's tools names no lock."""
    lock = getattr(args, "yield_lock", None)
    if platform.system() != "Windows":
        return None
    yielding = gate_module("yielding")
    if yielding is None:
        if lock:
            raise EnvRefused("--yield-lock needs tools/gate/yielding.py, which this test kit does not have")
        return None
    interactive = gate_module("interactive")
    session = None
    if interactive is not None:
        def session():
            return interactive.owner_session(interactive.PLAN, exclude=own)

        def own():
            return yielding.tree_pids([os.getpid()])
    return yielding.Pause(lock or None, say=lambda text: print(text, flush=True), session=session)


def started_warm(given, previous):
    """Whether the run was given an earlier start's pipeline library (run --warm), or continues one that was. Its result says so
    ("warm"): what only a cold start shows was not seen."""
    if given or previous is None:
        return bool(given)
    try:
        return json.loads((previous / "result.json").read_text(encoding="utf-8")).get("warm") is True
    except (OSError, ValueError):
        return False


def run_one(test, renderer, args, run_folder, previous):
    """Starts the game for one test and renderer; returns what the checks need."""
    if renderer not in EXES:
        raise HarnessError("no adapter for the renderer %s on this platform" % renderer)
    if platform.system() not in HOSTS:
        raise HarnessError("no adapter for %s" % platform.system())
    bin_folder = pathlib.Path(args.bin).resolve()
    exe = bin_folder / EXES[renderer]
    called = getattr(args, "program_name", None) if renderer == "d3d12" and os.name == "nt" else None
    called = called or exe.name
    # The test parts: --extension and --half (LumaLink's test kit), else the bin folder's (a build folder).
    extension = pathlib.Path(args.extension).resolve() if getattr(args, "extension", None) else bin_folder / HOST["extension"]
    half = pathlib.Path(args.half).resolve() if getattr(args, "half", None) else bin_folder / HOST["half"]
    if not extension.is_file():
        raise HarnessError("%s is not there (the test extension)" % extension)
    # nebula_import.dll gives refusals their words; a run without it would prove only codes, so it is required.
    for need in [exe, bin_folder / HOST["game"]] + ([bin_folder / HOST["importer"]] if HOST["importer"] else []):
        if not need.is_file():
            raise HarnessError("the bin folder has no %s" % need.name)
    # The pak must be of the store version of the build it is played with (the host refuses another at its start: "need importing
    # again"). The build's own: a side of a speed pair is an older build with its own data, played by this tree's runner.
    pak_path = pak_for(test, args, bin_folder)
    pak = pak_path
    wanted, whose = build_store_version(bin_folder)
    head = pak_header(pak)
    if head[:8] != b"NBSTORE" + bytes(1) or int.from_bytes(head[8:12], "little") != wanted:
        raise HarnessError("the game %s is of store version %s; %s is %d: import the game again with this "
                           "version's nebula-import or name another pak" % (pak, int.from_bytes(head[8:12], "little") if head[:8] == b"NBSTORE" + bytes(1) else "none (not a store)", whose, wanted))
    if run_folder.exists():
        shutil.rmtree(run_folder)
    for sub in ("bin", "pictures", "saves", "settings", "appdata"):
        (run_folder / sub).mkdir(parents=True)
    # --warm: the app data an earlier start of the same bins on this machine left (its pipeline library), so this start
    # loads its pipelines instead of building every one again. Not for a test of the first start, nor a continued run.
    warm = bool(getattr(args, "warm", None)) and not test["fresh"] and previous is None
    if warm:
        shutil.copytree(args.warm, run_folder / "appdata", dirs_exist_ok=True)
    settings = run_folder / "settings"
    if previous is not None:
        for sub in ("saves", "settings"):
            shutil.rmtree(run_folder / sub)
            shutil.copytree(previous / sub, run_folder / sub)
        carry_data(previous, run_folder, test["keeps_cache"])
    place_saves(test, run_folder)
    frozen = {}
    # The plain module when the bin folder has it: without it the game loads the rows module and says so.
    plain = (HOST["plain"],) if (bin_folder / HOST["plain"]).is_file() else ()
    # A test whose settings choose another renderer: that program too, which the start hands on to (host_main.cpp hand_off_to).
    chosen = [a.partition("=")[2] for a in test.get("settings", []) if a.startswith("GALAXY_RENDERER=")]
    others = tuple(HOST["exes"][r] for r in chosen if r in HOST["exes"] and HOST["exes"][r] != exe.name)
    for name in (exe.name, HOST["game"]) + others + plain + HOST.get("beside", ()):
        shutil.copy2(bin_folder / name, run_folder / "bin" / (called if name == exe.name else name))  # copy2: the program keeps its mode on Linux
        frozen[name] = sha256(run_folder / "bin" / (called if name == exe.name else name))
    copy_sanitizer_runtime(bin_folder, run_folder / "bin", frozen)
    shutil.copy2(extension, run_folder / "bin" / HOST["extension"])
    frozen[HOST["extension"]] = sha256(run_folder / "bin" / HOST["extension"])
    # The game's placement facts, which the build writes beside the module (native/CMakeLists.txt, placement.py): an
    # installed placement patch's arguments by name need them (crates/nebula-import cook/placement_args.rs).
    placement = described(bin_folder, "smg_game.luma-placement.json")
    if placement is not None:
        shutil.copyfile(placement, run_folder / "bin" / "smg_game.luma-placement.json")
    copy_companions(bin_folder, run_folder / "bin")
    if (bin_folder / HOST["importer_exe"]).is_file():
        shutil.copy2(bin_folder / HOST["importer_exe"], run_folder / "bin" / HOST["importer_exe"])
    # The game loads the importer's library from its own folder (mod_plugins.cpp validate_message): a run without it
    # gets refusals as codes, so it is frozen with the rest.
    if HOST["importer"]:
        shutil.copyfile(bin_folder / HOST["importer"], run_folder / "bin" / HOST["importer"])
        frozen[HOST["importer"]] = sha256(run_folder / "bin" / HOST["importer"])
    # The mods the game comes with (LumaKit), where Setup puts them: the game installs them into the run's mods folder
    # at start, as it does for a player (host_main.cpp, install_shipped_mods).
    shipped = sorted((bin_folder / "luma" / "mods").glob("*.luma"))
    if shipped:
        (run_folder / "bin" / "luma" / "mods").mkdir(parents=True)
    for luma in shipped:
        name = "luma/mods/" + luma.name
        shutil.copyfile(luma, run_folder / "bin" / name)
        frozen[name] = sha256(run_folder / "bin" / name)
    # The test's hidden files are left out of the run's own copy (the bin folder itself is never touched).
    for hidden in test["hidden"]:
        if not (bin_folder / hidden).is_file():
            raise SetupFailed("hide_game_files: the game's folder has no %s" % hidden)
        copy = run_folder / "bin" / hidden
        if copy.is_file():
            copy.unlink()
        frozen.pop(hidden, None)
    mod_ids = []
    if not test["bare"]:
        frozen[HOST["half"]] = sha256(half)
        install_game_half(settings, half)
    ports = free_ports(test)
    if ports:
        (run_folder / "ports.json").write_text(json.dumps(ports, indent=2) + "\n", encoding="utf-8")
    placed, imports = place_mods(test, settings, previous, frozen, ports)
    mod_ids += placed
    write_run_settings(test, settings)
    plan = run_folder / "plan.txt"
    plan.write_text(plan_text(test, run_folder.as_posix()), encoding="utf-8", newline="\n")
    pak = str(pak_path)
    env = dict(os.environ)
    # The test extension's data guard (tools/test_driver/extension/data_guard.cpp) declines to start unless the run
    # names its own work folder and every private folder lies inside it, away from the player's data.
    env.update({
        "NEBULA_WORK": str(run_folder),
        "NEBULA_SETTINGS": str(settings),
        "NEBULA_SAVES": str(run_folder / "saves"),
        "NEBULA_APPDATA": str(run_folder / "appdata"),
        "GALAXY_RENDER_CONFIG_PATH": str(settings / "config.ini"),
        "GALAXY_RUNTIME_SETTINGS_PATH": str(settings / "runtime_settings.ini"),
        "LOCALAPPDATA": str(run_folder / "appdata"),
        "GALAXY_CRASH_DUMP_DIR": str(run_folder),
        "GALAXY_AUDIO_WAV_DUMP_ONLY": "1",
        "GALAXY_AUDIO_WAV_DUMP": str(run_folder / "audio.wav"),
        "GALAXY_AUDIO_WAV_DUMP_SECONDS": str(int(math.ceil(test["limit"]))),
        "LUMA_HARNESS_PLAN": str(plan),
    })
    for a in test.get("settings", []):
        name, _, value = a.partition("=")
        if name in TEST_HOOKS:
            env[name] = value
    if platform.system() == "Linux":
        # The game's data folder ($XDG_DATA_HOME/Nebula, platform_paths.h) in the run's, as LOCALAPPDATA on Windows.
        env["XDG_DATA_HOME"] = str(run_folder / "appdata")
    elif platform.system() == "Darwin":
        # The game's data folder (~/Library/Application Support/Nebula) in the run's.
        env["HOME"] = str(run_folder / "appdata")
    if platform.system() == "Linux":
        # The importer's library is opened by name (dlopen "libnebula_import.so"), SDL's beside the game.
        env["LD_LIBRARY_PATH"] = os.pathsep.join([str(run_folder / "bin")] + [p for p in [os.environ.get("LD_LIBRARY_PATH")] if p])
    # A run that stands still while a speed measure runs (--yield-lock, tools/gate/yielding.py): the game's own limit holds the
    # time it may stand, since its clock goes on.
    pause = run_pause(args)
    standing = 0 if pause is None else int(pause.limit)
    command = [str(run_folder / "bin" / called), "--pak", pak, "--saves", str(run_folder / "saves"),
               "--seconds", str(int(math.ceil(test["limit"])) + int(HANG_SECONDS) + 30 + standing), "--settings", str(settings),
               "--crash-dumps", str(run_folder), "--extension", str(run_folder / "bin" / HOST["extension"])] + imports
    if test.get("dev"):
        command += dev_session_arguments(run_folder, env)
    if test.get("invite") is not None:
        command += ["--invite", test["invite"]]
    if test.get("link") is not None:
        command += ["--import", test["link"]]
    # No game of a test run takes the player's keyboard focus, hidden or visible (docs/using-nebula/command-line-arguments.md).
    command += ["--no-focus", "1"]
    diagnostics = run_diagnostics(test, args)
    if diagnostics:
        # A stress or record the whole run is made under (--diagnostics ring-stress): the game's own switch.
        command += ["--diagnostics", ",".join(diagnostics)]
        if "timeline" in diagnostics:
            command += ["--timeline", str(run_folder / "timeline.bin")]
    if getattr(args, "gpu_validation", 0):
        # The graphics API's debug layer (the gate's validate lane): the game says whether it is really on at its start.
        command += ["--gpu-validation", str(int(args.gpu_validation))]
    if getattr(args, "software_device", 0):
        # The software graphics device (docs/using-nebula/command-line-arguments.md): no graphics card is used.
        command += ["--software-device", "1"]
    hidden = {}
    if test.get("visible") and gate_module("background") is not None and gate_module("background").on():
        raise EnvRefused("%s needs a window on the screen, and test runs stay in the background now (tools/fleet/background.py status): put off" % test["name"])
    if test.get("visible") and platform.system() == "Windows":
        # A visible run (the play route measure) shows without taking the focus: the player's keys stay where they were
        # (P-328). Its window is watched (watch_window): a run the player's desktop reached is said so.
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = 4  # SW_SHOWNOACTIVATE
        hidden["startupinfo"] = startup
    elif test.get("visible"):
        pass
    elif platform.system() == "Windows":
        startup = subprocess.STARTUPINFO()
        startup.dwFlags |= subprocess.STARTF_USESHOWWINDOW
        startup.wShowWindow = subprocess.SW_HIDE
        hidden["startupinfo"] = startup
    else:
        # No window flag elsewhere: the host takes a hidden start from its arguments (docs/using-nebula/command-line-arguments.md).
        command += ["--hidden", "1"]
    if pause is not None and not pause.wait_free():
        raise EnvRefused("the measurement lock stayed held %g minutes: the game was not started" % (pause.limit / 60.0))
    place = Place(test, renderer)
    limit = place.limit(test["limit"])
    began = time.time()
    waited = 0.0 if pause is None else pause.total
    with place, (run_folder / "run.log").open("wb") as log:
        try:
            process = subprocess.Popen(command, env=env, stdout=log, stderr=subprocess.STDOUT, **hidden)
        except OSError as error:
            if drive_full(error):
                raise
            raise HarnessError("the game could not be started: %s" % error) from error
        place.started(process.pid)
        with process:
            watched, watcher = None, None
            if test.get("visible") and platform.system() == "Windows":
                import threading
                watched = threading.Event()
                watcher = threading.Thread(target=watch_window, args=(run_folder, process.pid, watched), daemon=True)
                watcher.start()
            try:
                code, starts, unwatched, steps = watch_run(process, run_folder, called, limit, pause=pause)
            finally:
                if watcher is not None:
                    watched.set()
                    watcher.join(5)
    if steps.get("measure_held"):
        raise EnvRefused("the measurement lock stayed held %g minutes while the run stood still: the game was ended" % (pause.limit / 60.0))
    # The time the game stood still for a speed measure is not the run's.
    still = 0.0 if pause is None else pause.total - waited
    seconds = time.time() - began - still
    return {"code": code, "seconds": seconds, "frozen": frozen, "mods": mod_ids, "exe": exe.name, "starts": starts, "limit": limit,
            "warm": started_warm(warm, previous), "software": bool(getattr(args, "software_device", 0)), "screen": screen_size(),
            **({"yielded_seconds": pause.total} if pause is not None and pause.total else {}),
            "unwatched": unwatched, **steps}


# What the runner sees of a running game's progress: the host's own report (native/host/host_main.cpp, its main loop), one
# line a second in the run's log whenever the game's step count has moved, "[  12.345] host: frame 721, file reads ...":
# the host's clock, then the game's steps so far. The line is written on every platform (on Android it reaches logcat, tag
# Nebula). A line is "a step was completed"; the host writes none before the first step, nor while no step is taken.
PROGRESS_LINE = re.compile(r"^\[\s*(\d+\.\d{3})\] host: frame (\d+),")
# The host's line near the start of every process (the host's clock is 0 there): a start of the game, the first or the one
# that took the place of another (also ExecStarts').
START_LINE = "boot: main at"


class Progress:
    """The steps a game has taken, read from its progress lines (PROGRESS_LINE) as its log grows (a file, or text handed to
    feed_lines), and how long ago the last one was seen, on `clock`. The time before the first step of a process (its
    start-up) is nobody's pause: quiet() is None until a step is seen, and again for each process that takes the place of
    the one before (new_process). A line seen twice (a log read again from further back) counts once: only a step the host's
    clock puts after the last one is a step."""

    def __init__(self, log=None, clock=time.monotonic):
        self.log = None if log is None else pathlib.Path(log)
        self.clock = clock
        self.offset = 0
        self.rest = b""
        self.new_process()

    def new_process(self):
        self.frame = None
        self.stamp = None
        self.last = None
        self.still = 0.0      # seconds of this process, up to its last step, that it stood still for a speed measure
        self.pending = 0.0    # the same after the last step: counted with the next one

    def excuse(self, seconds):
        """The game stood still `seconds` for a speed measure: that is no pause of its own, nor time it was slow in."""
        self.pending += seconds
        if self.last is not None:
            self.last += seconds

    def poll(self):
        """Reads what the file has gained since the last poll (whole lines only)."""
        if self.log is None:
            return
        try:
            with open(self.log, "rb") as f:
                f.seek(self.offset)
                more = f.read()
        except OSError:
            return
        self.offset += len(more)
        lines = (self.rest + more).split(b"\n")
        self.rest = lines.pop()
        self.feed_lines((line.decode("utf-8", "replace") for line in lines), starts=True)

    def feed_lines(self, lines, starts=False):
        """Takes lines of the log in order. `starts`: each line is new to this reader (a file read on from where it was), so
        the host's start line (START_LINE) says the game started again. Text read again from further back (a device's log
        tail) is given without it: its start line is old news, and its process is told by new_process."""
        for line in lines:
            if starts and START_LINE in line:
                self.new_process()
                continue
            m = PROGRESS_LINE.match(line)
            if m is None:
                continue
            stamp = float(m.group(1))
            if self.stamp is not None and stamp <= self.stamp:
                continue
            self.stamp, self.frame, self.last = stamp, int(m.group(2)), self.clock()
            self.still, self.pending = self.still + self.pending, 0.0

    def quiet(self):
        """Seconds since the last step was seen; None when this process has taken none."""
        return None if self.last is None else self.clock() - self.last

    def snapshot(self):
        """What the verdict needs: whether a step was seen, how long ago the last was, at which step the game stood, and its
        speed: the steps it had completed divided by the host's seconds at the last step line (steps a second, over this
        process's whole run; the host's frame count is the game's own step count, not the pictures drawn: the line's
        "renderer frames" is that)."""
        rate = self.frame / max(1.0, self.stamp - self.still) if self.frame and self.stamp else None
        return {"stepped": self.last is not None, "quiet": self.quiet(), "frame": self.frame, "rate": rate}


# A menu holds the game's start until it is answered: the harness ends such a run itself after 10 s and says what the menu
# shows (tools/test_driver/extension/harness.cpp watch_held_start). This is the runner's own look, a little later, for a run
# whose harness does not: without it the run stands there to its limit (M-178: 7 tests of 180 s on each renderer).
HELD_SECONDS = 15.0
# The lines a game writes each second while nothing happens in it.
HEARTBEAT = re.compile(r"^\[\s*\d+\.\d{3}\] host: (?:frame \d+,|jaudio )")


class HeldStart:
    """How long a run has stood before frame 0 under an open menu with nothing new: no line of its log but the heartbeat
    and no fact. None while that is not so. Counted from heartbeat to heartbeat: a game with none is not held by its menu, it
    waits inside the graphics driver (a start of eight seconds under load on 12-27 was taken for a held one)."""

    def __init__(self, run_folder, clock=time.monotonic):
        self.log = run_folder / "run.log"
        self.facts = run_folder / "facts.jsonl"
        self.clock = clock
        self.new_process()
        self.offset = 0
        self.rest = b""
        self.size = 0

    def new_process(self):
        self.open = False
        self.begun = False
        self.since = None
        self.beat = None

    def excuse(self, seconds):
        if self.since is not None:
            self.since += seconds

    def poll(self):
        try:
            with open(self.log, "rb") as f:
                f.seek(self.offset)
                more = f.read()
        except OSError:
            more = b""
        self.offset += len(more)
        lines = (self.rest + more).split(b"\n")
        self.rest = lines.pop()
        news = beat = False
        for raw in lines:
            line = raw.decode("utf-8", "replace").rstrip("\r")
            if START_LINE in line:
                self.new_process()
            elif "[settings] overlay open" in line:
                self.open = True
            elif "[settings] overlay closed" in line:
                self.open = False
            elif "harness: frame 0 " in line:
                self.begun = True
            if HEARTBEAT.match(line):
                beat = True
            elif line:
                news, beat = True, False
        try:
            size = self.facts.stat().st_size
        except OSError:
            size = 0
        news = news or size != self.size
        self.size = size
        if self.begun or not self.open or news:
            self.since = None
        if beat and self.open and not self.begun:
            self.beat = self.clock()
            self.since = self.beat if self.since is None else self.since
        return None if self.since is None else self.beat - self.since


def stalls_in(log_lines, after=STALL_SECONDS, stood=()):
    """[(seconds, frame)] for each pause between two progress lines of one process of more than `after` seconds on the
    host's own clock (the lines are a second apart while the game steps), the frame being the last step before it. A line
    whose time is before the one before, and the host's start line (START_LINE), are another process (the game starting
    again): no pause is read across it. `stood`: [(the host's time of the last step before, seconds)] for each time the runner
    suspended the game for a speed measure: that many seconds, once, come out of the long gap that begins at that step (or in the
    STOOD_SLACK seconds after it: a line the game had not yet handed over). What is left is judged as any pause."""
    found, stamp, frame = [], None, None
    left = list(stood)
    for line in log_lines:
        if START_LINE in line:
            stamp = None
            continue
        m = PROGRESS_LINE.match(line)
        if m is None:
            continue
        now = float(m.group(1))
        if stamp is not None and now >= stamp and now - stamp > after:
            gap = now - stamp
            for entry in list(left):
                if entry[0] <= stamp <= entry[0] + STOOD_SLACK:
                    gap -= entry[1]
                    left.remove(entry)
            if gap > after:
                found.append((int(gap), frame))
        stamp, frame = now, int(m.group(2))
    return found


def stall_line(seconds, frame):
    """The line a pause is written as, in the result, on the console and in the run's summary."""
    return "stall %d s at frame %d" % (seconds, frame)


def hang_dump(run_folder, process=None):
    """The dump step for a game that is judged hung and about to be ended. The host writes the dump itself, from outside
    its own threads, when no frame came for 10 s in a test run on Windows (nebula-hang-*.dmp, host_main.cpp); this names what
    it wrote, and the verdict says so. Elsewhere the game writes none, and the verdict says that."""
    return sorted(p.name for p in pathlib.Path(run_folder).glob("nebula-hang-*.dmp"))


COVERED_BELOW = 0.5  # a window with less than this share of its area visible is "covered"


def visible_share(rect, above):
    """The share (0 to 1) of the rectangle `rect` (left, top, right, bottom) that none of the rectangles `above` covers:
    each is subtracted as a rectangle (a window above it, in front, has its whole rectangle)."""
    pieces = [rect]
    for hole in above:
        h_l, h_t, h_r, h_b = hole
        rest = []
        for l, t, r, b in pieces:
            if h_l >= r or h_r <= l or h_t >= b or h_b <= t:  # does not touch this piece
                rest.append((l, t, r, b))
                continue
            if h_t > t:
                rest.append((l, t, r, h_t))                                  # above the hole
            if h_b < b:
                rest.append((l, h_b, r, b))                                  # below it
            mid_t, mid_b = max(t, h_t), min(b, h_b)
            if h_l > l:
                rest.append((l, mid_t, h_l, mid_b))                          # left of it
            if h_r < r:
                rest.append((h_r, mid_t, r, mid_b))                          # right of it
        pieces = rest
    whole = (rect[2] - rect[0]) * (rect[3] - rect[1])
    if whole <= 0:
        return 1.0
    return sum((r - l) * (b - t) for l, t, r, b in pieces) / whole


def window_kinds(desktop, ours, pointer_moved=True):
    """The ways the player's desktop reached the run's window in this look: a list of "active" (the foreground window is the
    run's, so keys reach it), "pointer" (the pointer is over it and `pointer_moved`: a pointer that rests where the window
    came up reaches nothing, a game window that takes no focus reads no pointer that does not move), "minimized" and "covered" (less than half of the game's window
    is visible: the visible windows above it, not minimized and not cloaked, subtracted as rectangles). `desktop` is the
    look: foreground_pid(), pointer_pid() (the process of the top-level window under the pointer) and windows(): the top-level
    windows from the top down, each {pid, visible, minimized, cloaked, rect, through} (through: a layered window the pointer
    passes through, an overlay that hides nothing). `ours`: the run's process ids."""
    kinds = []
    if desktop.foreground_pid() in ours:
        kinds.append("active")
    if pointer_moved and desktop.pointer_pid() in ours:
        kinds.append("pointer")
    above = []
    for w in desktop.windows():
        if w["pid"] in ours:
            if w["visible"] and w["minimized"]:
                kinds.append("minimized")
                break
            if w["visible"] and not w["cloaked"]:
                share = visible_share(w["rect"], above)
                if share < COVERED_BELOW:
                    kinds.append("covered")
                    break
            continue
        if (w["visible"] and not w["minimized"] and not w["cloaked"] and not w["through"]
                and w["rect"][2] > w["rect"][0] and w["rect"][3] > w["rect"][1]):
            above.append(w["rect"])
    return kinds


def win32_desktop(first_pid, run_folder):
    """The look at the real desktop (Windows), and the set of the run's processes: the one started and each one the host
    started in its place (run_folder/restarted)."""
    import ctypes
    from ctypes import wintypes
    user32 = ctypes.WinDLL("user32", use_last_error=True)
    dwm = ctypes.WinDLL("dwmapi")
    user32.GetForegroundWindow.restype = wintypes.HWND
    user32.WindowFromPoint.restype = wintypes.HWND
    user32.WindowFromPoint.argtypes = [wintypes.POINT]
    user32.GetAncestor.restype = wintypes.HWND
    user32.GetAncestor.argtypes = [wintypes.HWND, wintypes.UINT]
    user32.GetWindowThreadProcessId.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.DWORD)]
    user32.IsIconic.argtypes = [wintypes.HWND]
    user32.IsWindowVisible.argtypes = [wintypes.HWND]
    user32.GetWindowRect.argtypes = [wintypes.HWND, ctypes.POINTER(wintypes.RECT)]
    user32.GetWindowLongW.argtypes = [wintypes.HWND, ctypes.c_int]
    dwm.DwmGetWindowAttribute.argtypes = [wintypes.HWND, wintypes.DWORD, ctypes.c_void_p, wintypes.DWORD]
    enum_proc = ctypes.WINFUNCTYPE(wintypes.BOOL, wintypes.HWND, wintypes.LPARAM)
    GWL_EXSTYLE, WS_EX_LAYERED, WS_EX_TRANSPARENT, DWMWA_CLOAKED, GA_ROOT = -20, 0x80000, 0x20, 14, 2

    def pid_of(hwnd):
        pid = wintypes.DWORD(0)
        if hwnd:
            user32.GetWindowThreadProcessId(hwnd, ctypes.byref(pid))
        return pid.value

    class Desktop:
        def foreground_pid(self):
            return pid_of(user32.GetForegroundWindow())

        def pointer_at(self):
            point = wintypes.POINT()
            return (point.x, point.y) if user32.GetCursorPos(ctypes.byref(point)) else None

        def pointer_pid(self):
            point = wintypes.POINT()
            if not user32.GetCursorPos(ctypes.byref(point)):
                return 0
            under = user32.WindowFromPoint(point)
            return pid_of(user32.GetAncestor(under, GA_ROOT)) if under else 0

        def windows(self):
            found = []

            def visit(hwnd, _):
                rect, cloaked = wintypes.RECT(), ctypes.c_int(0)
                user32.GetWindowRect(hwnd, ctypes.byref(rect))
                dwm.DwmGetWindowAttribute(hwnd, DWMWA_CLOAKED, ctypes.byref(cloaked), 4)
                style = user32.GetWindowLongW(hwnd, GWL_EXSTYLE)
                found.append({"pid": pid_of(hwnd), "visible": bool(user32.IsWindowVisible(hwnd)),
                              "minimized": bool(user32.IsIconic(hwnd)), "cloaked": cloaked.value != 0,
                              "rect": (rect.left, rect.top, rect.right, rect.bottom),
                              "through": bool(style & WS_EX_LAYERED and style & WS_EX_TRANSPARENT)})
                return True
            user32.EnumWindows(enum_proc(visit), 0)  # the top-level windows, the top one first
            return found

    def pids():
        out = {first_pid}
        try:
            words = (run_folder / "restarted").read_text(encoding="utf-8").split()
            if words and words[0].isdigit():
                out.add(int(words[0]))
        except OSError:
            pass
        return out
    return Desktop(), pids


def watch_window(run_folder, first_pid, done, desktop=None, pids=None, now=time.time, every=0.25):
    """A visible run's window, every quarter second until `done` is set (Windows): a line in run_folder/window-watch.txt
    the first time, and a count, of each way the player's desktop reached it (window_kinds): "minimized", "active" (the
    foreground window, so keys reach it), "pointer" (the pointer over it and moving: one that rests under the window reaches
    nothing) and "covered" (less than half of the game's window is visible). The run's processes: the one started and each
    one the host started in its place."""
    if desktop is None:
        desktop, pids = win32_desktop(first_pid, run_folder)
    seen = {}
    began = now()
    last = None  # where the pointer was at the look before
    while not done.wait(every):
        here = desktop.pointer_at() if hasattr(desktop, "pointer_at") else None
        moved = hasattr(desktop, "pointer_at") is False or (last is not None and here != last)
        last = here
        for kind in window_kinds(desktop, pids(), moved):
            first, count = seen.get(kind, (now() - began, 0))
            seen[kind] = (first, count + 1)
    if seen:
        lines = ["%s first at %.1f s, %d of the quarter seconds" % (k, first, n) for k, (first, n) in sorted(seen.items())]
        (run_folder / "window-watch.txt").write_text("\n".join(lines) + "\n", encoding="utf-8")


def watch_run(first, run_folder, exe_name, limit, clock=time.monotonic, hang_after=HANG_SECONDS, dump=hang_dump, pause=None):
    """The run's game to its end: the process the runner started and each one that took its place (the host's
    start-again: mods cooked, a mod's code chose other layers). The host writes "<process id> <creation time>" of the new
    process to <crash dumps>/restarted, the run folder here, just after starting it and before its own end. The new
    process has the same command line and environment, so it writes to the same run.log, facts, crash dumps and stall
    dumps, which the verdict reads after the last process.

    The file is read while the process that writes it still runs, and the new process is opened at once: an open
    handle keeps it findable with its exit code however long the old one takes to end, so a new process that ends
    first is still watched. Each process gets `limit` seconds and is ended at it (Popen's kill or Followed's); one
    ended at its limit, or one that cannot be watched, ends every process that took its place too.

    The limit is when the runner looks at how the run stands; what the ending means is judged by the game's own steps
    (Progress). A process whose last step was seen `hang_after` seconds ago is ended as hung, after `dump(run_folder,
    process)` (the dump step: it returns the names of the dumps the game wrote). When the limit passes with the game in a
    pause (no step for STALL_SECONDS) nothing is decided: the run goes on until steps come again (then the limit is judged) or
    the pause reaches `hang_after` (hung). When the limit passes with the game stepping, or with no step ever taken, the game
    is ended and the run says so (limit_hit). `clock` is the runner's clock for all of it. The game's own --seconds is set
    beyond the limit, a pause and a margin, so that the runner and not the game decides what the limit means.

    Returns (the last process's exit code, or None when one was ended at its limit or as hung; processes started; why one
    could not be watched, or None; {"stepped", "quiet", "frame", "rate" as Progress.snapshot gives them, "limit_hit", and
    "hung": None, or {"seconds", "frame", "dumps"} for a process ended as hung, and "held": None, or the seconds an open menu held
    the game's start with nothing new (HeldStart) when the process was ended for that}).

    `pause` (yielding.Pause, --yield-lock): while its lock is held the game's processes are suspended; the time is added to the limit
    and is no pause of the game's (Progress.excuse; "stood": what stalls_in leaves out). A lock held past the pause's limit ends the
    game, and the dict says "measure_held"."""
    marker = run_folder / "restarted"
    seen = set()
    waiting = []
    state = {"starts": 1, "unwatched": None}

    def look(ended):
        # A file being written can be read cut short: its form is judged only once its writer has ended.
        try:
            words = marker.read_text(encoding="utf-8", errors="replace").split()
        except OSError:
            return
        if len(words) != 2 or not all(w.isdigit() for w in words):
            if ended and state["unwatched"] is None:
                state["unwatched"] = "restarted holds %r, not a process id and its creation time" % " ".join(words)
            return
        key = (int(words[0]), int(words[1]))
        if key in seen or state["unwatched"] is not None:
            return
        if len(seen) == 4:
            state["unwatched"] = "the game started again more than 4 times"
            return
        seen.add(key)
        state["starts"] += 1
        try:
            waiting.append(Followed(key[0], key[1], exe_name))
        except ProcessLookupError as error:
            state["unwatched"] = str(error)

    # Linux and macOS start the game again in the same process (finish_and_exit's exec: same id, no marker). Each start
    # writes its own "boot: main at" line to run.log, so a new one there is a start, and it gets its own `limit`.
    execs = ExecStarts(run_folder / "run.log") if platform.system() != "Windows" else None

    def look_exec():
        if execs is None or state["unwatched"] is not None:
            return False
        found = execs.count()
        if found <= state["starts"]:
            return False
        state["starts"] = found
        if found > 5:
            state["unwatched"] = "the game started again more than 4 times"
        return True

    progress = Progress(run_folder / "run.log", clock)
    menu = HeldStart(run_folder, clock)
    held = None
    stood = []

    def result(hung, limit_hit, measure_held=False):
        extra = {} if pause is None else {"stood": list(stood), "measure_held": measure_held}
        return dict(progress.snapshot(), hung=hung, limit_hit=limit_hit, held=held, **extra)

    def ended(process):
        try:
            process.wait(timeout=0)
        except subprocess.TimeoutExpired:
            return False
        return True
    hung = None
    limit_hit = False
    process = first
    while True:
        progress.new_process()
        deadline = clock() + limit
        code = None
        try:
            while True:
                try:
                    code = process.wait(timeout=0.1)
                    break
                except subprocess.TimeoutExpired:
                    look(False)
                    progress.poll()
                    if look_exec():
                        # The log is read to the end of the old start before the new one's steps are looked for.
                        progress.poll()
                        progress.new_process()
                        deadline = clock() + limit
                    if state["unwatched"] is not None and execs is not None:
                        process.kill()
                        process.wait()
                        break
                    if pause is not None and pause.held() is not None:
                        at = []

                        def once_still():
                            progress.poll()
                            at.append(progress.stamp)
                        seconds, free = pause.stand_still(lambda: [process.pid] + [w.pid for w in waiting],
                                                          lambda: ended(process), once_still)
                        if at and at[0] is not None:
                            stood.append((at[0], seconds))
                        progress.excuse(seconds)
                        menu.excuse(seconds)
                        deadline += seconds
                        if not free:
                            # Never beside the measure: the run ends here, and the caller says why.
                            process.kill()
                            process.wait()
                            end_all(waiting)
                            return None, state["starts"], state["unwatched"], result(None, False, True)
                        continue
                    quiet = progress.quiet()
                    if quiet is not None and quiet >= hang_after:
                        # Alive, and no step for hang_after seconds: hung. The dump step first, then the end.
                        hung = {"seconds": int(quiet), "frame": progress.frame, "dumps": dump(run_folder, process)}
                        process.kill()
                        process.wait()
                        break
                    still = menu.poll()
                    if still is not None and still >= HELD_SECONDS:
                        held = int(still)
                        process.kill()
                        process.wait()
                        break
                    if clock() >= deadline:
                        if quiet is not None and quiet > STALL_SECONDS:
                            # The limit passed in a pause: nothing is decided yet. If steps come again the limit is judged
                            # then; if the pause reaches hang_after the check above ends the game as hung.
                            continue
                        limit_hit = True
                        process.kill()
                        process.wait()
                        break
        finally:
            if isinstance(process, Followed):
                process.close()
        progress.poll()
        if code is None:
            # Ended at its limit, or as hung: what took its place goes too, so no process of the run outlives it.
            end_all(waiting)
            return None, state["starts"], state["unwatched"], result(hung, limit_hit)
        look(True)
        look_exec()
        if state["unwatched"] is not None:
            end_all(waiting)
            return code, state["starts"], state["unwatched"], result(None, False)
        if not waiting:
            return code, state["starts"], None, result(None, False)
        process = waiting.pop(0)


class ExecStarts:
    """The starts a run's log shows so far: one "boot: main at" line each. Read on from where the last count stopped,
    whole lines only (a line being written is counted once it ends)."""

    def __init__(self, log):
        self.log = log
        self.offset = 0
        self.rest = b""
        self.found = 0

    def count(self):
        try:
            with open(self.log, "rb") as f:
                f.seek(self.offset)
                more = f.read()
        except OSError:
            return self.found
        self.offset += len(more)
        lines = (self.rest + more).split(b"\n")
        self.rest = lines.pop()
        self.found += sum(1 for line in lines if b"boot: main at" in line)
        return self.found


def end_all(processes):
    """Followed processes the run gives up on, ended and waited for so none holds a file of the run."""
    for process in processes:
        process.kill()
        try:
            process.wait(timeout=60)
        except subprocess.TimeoutExpired:
            pass
        process.close()


class Followed:
    """A process the game started in its own place, watched as run_one watches the one it started (Popen's wait and
    kill). Opened by id and checked against the creation time the host wrote, so an id the system gave again to
    another process after the game's ended is never watched (or ended) in its place."""

    def __init__(self, pid, created, exe_name):
        self.pid = pid
        self.handle = None
        gone = ProcessLookupError("the process that took over (%d) ended before it could be watched" % pid)
        if platform.system() != "Windows":
            # Linux and macOS start the game again in the same process (finish_and_exit's exec) and write no marker;
            # a marker found here is checked by its process id alone.
            try:
                os.kill(pid, 0)
            except OSError:
                raise gone
            return
        import ctypes
        from ctypes import wintypes
        self.kernel = kernel = ctypes.WinDLL("kernel32", use_last_error=True)
        kernel.OpenProcess.restype = wintypes.HANDLE
        kernel.OpenProcess.argtypes = (wintypes.DWORD, wintypes.BOOL, wintypes.DWORD)
        kernel.GetProcessTimes.argtypes = (wintypes.HANDLE,) + (ctypes.POINTER(ctypes.c_uint64),) * 4
        kernel.QueryFullProcessImageNameW.argtypes = (wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR,
                                                      ctypes.POINTER(wintypes.DWORD))
        kernel.WaitForSingleObject.argtypes = (wintypes.HANDLE, wintypes.DWORD)
        kernel.GetExitCodeProcess.argtypes = (wintypes.HANDLE, ctypes.POINTER(wintypes.DWORD))
        kernel.TerminateProcess.argtypes = (wintypes.HANDLE, wintypes.UINT)
        kernel.CloseHandle.argtypes = (wintypes.HANDLE,)
        # SYNCHRONIZE | PROCESS_QUERY_LIMITED_INFORMATION | PROCESS_TERMINATE: what Popen's handle gives wait and kill.
        handle = kernel.OpenProcess(0x00100000 | 0x1000 | 0x0001, False, pid)
        if not handle:
            raise gone
        times = [ctypes.c_uint64(0) for _ in range(4)]
        name = ctypes.create_unicode_buffer(32768)
        size = wintypes.DWORD(len(name))
        if (not kernel.GetProcessTimes(handle, *[ctypes.byref(t) for t in times]) or times[0].value != created
                or not kernel.QueryFullProcessImageNameW(handle, 0, name, ctypes.byref(size))
                or pathlib.PureWindowsPath(name.value).name.lower() != exe_name.lower()):
            kernel.CloseHandle(handle)
            raise gone
        self.handle = handle

    def wait(self, timeout=None):
        if self.handle is None:
            deadline = None if timeout is None else time.time() + timeout
            while deadline is None or time.time() < deadline:
                try:
                    os.kill(self.pid, 0)
                except OSError:
                    return 0  # not this runner's child: its exit code is not readable here
                time.sleep(0.1)
            raise subprocess.TimeoutExpired(str(self.pid), timeout)
        from ctypes import byref, wintypes
        if self.kernel.WaitForSingleObject(self.handle, 0xFFFFFFFF if timeout is None else int(timeout * 1000)) != 0:
            raise subprocess.TimeoutExpired(str(self.pid), timeout)
        code = wintypes.DWORD(0)
        self.kernel.GetExitCodeProcess(self.handle, byref(code))
        return code.value

    def kill(self):
        if self.handle is None:
            try:
                os.kill(self.pid, 9)
            except OSError:
                pass
            return
        self.kernel.TerminateProcess(self.handle, 1)

    def close(self):
        if self.handle is not None:
            self.kernel.CloseHandle(self.handle)
            self.handle = None


def file_holders(path):
    """The processes that have `path` open, each (name, pid, the full path of its executable) (Windows' Restart
    Manager; empty elsewhere or when it cannot say)."""
    if os.name != "nt":
        return []
    import ctypes
    from ctypes import wintypes

    class UniqueProcess(ctypes.Structure):
        _fields_ = [("pid", wintypes.DWORD), ("start", wintypes.FILETIME)]

    class ProcessInfo(ctypes.Structure):
        _fields_ = [("process", UniqueProcess), ("app", ctypes.c_wchar * 256), ("service", ctypes.c_wchar * 64),
                    ("type", ctypes.c_int), ("status", wintypes.DWORD), ("session", wintypes.DWORD),
                    ("restartable", wintypes.BOOL)]

    rm = ctypes.WinDLL("rstrtmgr")
    session = wintypes.DWORD()
    key = ctypes.create_unicode_buffer(64)
    if rm.RmStartSession(ctypes.byref(session), 0, key) != 0:
        return []
    try:
        files = (ctypes.c_wchar_p * 1)(str(path))
        if rm.RmRegisterResources(session, 1, files, 0, None, 0, None) != 0:
            return []
        needed, count, reasons = wintypes.UINT(), wintypes.UINT(16), wintypes.DWORD()
        infos = (ProcessInfo * 16)()
        if rm.RmGetList(session, ctypes.byref(needed), ctypes.byref(count), infos, ctypes.byref(reasons)) != 0:
            return [("more than 16 processes" if needed.value > 16 else "unknown", 0, "")]
        return [(infos[i].app, infos[i].process.pid, process_image(infos[i].process.pid)) for i in range(count.value)]
    finally:
        rm.RmEndSession(session)


def process_image(pid):
    """The full path of process `pid`'s executable: "" when it cannot be read, None when the process has ended."""
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.QueryFullProcessImageNameW.argtypes = [wintypes.HANDLE, wintypes.DWORD, wintypes.LPWSTR, ctypes.POINTER(wintypes.DWORD)]
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x1000, False, pid)  # PROCESS_QUERY_LIMITED_INFORMATION
    if not handle:
        return None if ctypes.get_last_error() == 87 else ""  # ERROR_INVALID_PARAMETER: no such process
    try:
        size = wintypes.DWORD(32768)
        buffer = ctypes.create_unicode_buffer(size.value)
        return buffer.value if kernel.QueryFullProcessImageNameW(handle, 0, buffer, ctypes.byref(size)) else ""
    finally:
        kernel.CloseHandle(handle)


def wait_process(pid, seconds):
    """Waits for process `pid` to end, at most `seconds`; True when it has ended (or is gone)."""
    import ctypes
    from ctypes import wintypes
    kernel = ctypes.WinDLL("kernel32", use_last_error=True)
    kernel.OpenProcess.restype = wintypes.HANDLE
    kernel.WaitForSingleObject.argtypes = [wintypes.HANDLE, wintypes.DWORD]
    kernel.WaitForSingleObject.restype = wintypes.DWORD
    kernel.CloseHandle.argtypes = [wintypes.HANDLE]
    handle = kernel.OpenProcess(0x00100000, False, pid)  # SYNCHRONIZE
    if not handle:
        return True
    try:
        return kernel.WaitForSingleObject(handle, int(max(0.0, seconds) * 1000)) == 0
    finally:
        kernel.CloseHandle(handle)


def remove_binary(path, limit):
    """A run's copy of a binary, removed once the run is over. While a process started from the copy itself still
    runs (the game's crash watcher, native/host/crash_watch.h, is a second instance of the executable and ends after
    the game), it is waited for by its id, at most `limit` seconds (the run's own limit); a holder that is another
    program (a scanner, an indexer) is named and the copy left. Returns None when removed, else what holds it (the
    run's verdict does not depend on it)."""
    began = time.time()
    waited, ended_pids, unnamed_since = [], set(), None
    while True:
        try:
            path.unlink()
            if waited:
                print("harness: %s removed after %.1f s; waited for %s" % (path.name, time.time() - began,
                                                                       ", ".join(waited)), flush=True)
            return None
        except PermissionError:
            pass
        # A holder that has ended since the Restart Manager listed it holds nothing.
        holders = [h for h in file_holders(path) if h[2] is not None]
        own = [(app, pid) for app, pid, image in holders if pid and pid not in ended_pids and image
               and os.path.normcase(os.path.abspath(image)) == os.path.normcase(os.path.abspath(path))]
        others = ["%s (%d) %s" % (app, pid, image or "image unread") for app, pid, image in holders
                  if (app, pid) not in own]
        if not holders:
            # The image of a process that has just ended closes a moment after the process does: 2 s at most.
            unnamed_since = unnamed_since or time.time()
            if time.time() - unnamed_since < 2.0:
                time.sleep(0.1)
                continue
        if others or not own:
            # Not a process of this run: no wait makes it go, and the copy is only disk space.
            return ", ".join(others or ["no process the Restart Manager names"])
        for app, pid in own:
            ended_pids.add(pid)
            before = time.time()
            ended = wait_process(pid, limit - (time.time() - began))
            waited.append("%s (%d) %.1f s" % (app, pid, time.time() - before))
            if not ended:
                return "%s (%d), started from this copy, still running after %.0f s" % (app, pid, limit)


def read_facts(run_folder):
    facts = []
    path = run_folder / "facts.jsonl"
    if not path.is_file():
        return facts
    for n, line in enumerate(path.read_text(encoding="utf-8").splitlines(), 1):
        if not line.strip():
            continue
        try:
            facts.append(json.loads(line))
        except ValueError:
            facts.append({"frame": -1, "key": "harness.bad_fact", "value": "facts.jsonl line %d is not JSON" % n})
    return facts


def same_value(a, b):
    if isinstance(a, bool) or isinstance(b, bool):
        return a is b
    if isinstance(a, (int, float)) and isinstance(b, (int, float)):
        return a == b
    if isinstance(a, list) and isinstance(b, list):
        return len(a) == len(b) and all(same_value(x, y) for x, y in zip(a, b))
    return a == b


def has_value(actual, value):
    """Revision 7's `has`: every key of `value` is in `actual` with the same value (an object, recursively)."""
    if not isinstance(actual, dict):
        return False
    for key, want in value.items():
        if key not in actual:
            return False
        if isinstance(want, dict):
            if not has_value(actual[key], want):
                return False
        elif not same_value(actual[key], want):
            return False
    return True


NO_MEMBER = object()


def member(value, field):
    """The member a dotted `field` names in an object value, or NO_MEMBER."""
    for name in field.split("."):
        if not isinstance(value, dict) or name not in value:
            return NO_MEMBER
        value = value[name]
    return value


def check_value(actual, op, value, within):
    if op == "is":
        return same_value(actual, value)
    if op == "has":
        return has_value(actual, value)
    if op == "is_not":
        return not same_value(actual, value)
    if op in ("near", "far"):
        distance = None
        if isinstance(actual, (int, float)) and not isinstance(actual, bool) and isinstance(value, (int, float)):
            distance = abs(actual - value)
        elif isinstance(actual, list) and isinstance(value, list) and len(actual) == len(value) and all(
                isinstance(v, (int, float)) and not isinstance(v, bool) for v in actual):
            distance = math.sqrt(sum((p - q) ** 2 for p, q in zip(actual, value)))
        if distance is None:
            return False  # not a value of that shape: neither near nor far
        return distance <= within if op == "near" else distance > within
    if isinstance(actual, bool) or not isinstance(actual, (int, float)):
        return False
    return {"less": actual < value, "at_most": actual <= value, "more": actual > value, "at_least": actual >= value}[op]


# The host's own crash line (native/host/host_main.cpp log_line("crash:", ...)): its time, then the tag. A mod or a
# fact that writes the word elsewhere is not a crash.
CRASH_LINE = re.compile(r"^\[\s*\d+\.\d{3}\] crash: ")
# Direct3D 11's constants watch (--diagnostics constants-watch, runtime/include/galaxy/render/d3d11/constants_watch_d3d11.h,
# ledger P-332): the line it prints when a compute read of the constant ring did not read what was written.
CONSTANTS_WATCH = "[constants] watch"


WRITTEN_CHECK = "every picture asked was written"
LOSS_CHECK = "nothing the game asked for was lost"
# The renderer's line after a lost device (render_core.cpp): the game makes a new one and plays on, so only this says it.
RESET_CHECK = "the graphics card was reset only where the test asked"
RESET_LINE = "[render] the graphics card was reset"
# A lost card in the renderers' and the drivers' own words: the line above is the recovery's, and it may never come.
CARD_LOST = re.compile(r"DEVICE REMOVED|DEVICE LOST|VK_ERROR_DEVICE_LOST|DXGI_ERROR_DEVICE_(?:REMOVED|HUNG|RESET)|device was removed", re.I)
NO_LOSS_REPORT = "no [loss] report at the exit"
# The game's own line (native/petari/src/Game/Sound/SoundLoss.cpp), once a kind: a call, a loop or a track of a sound's
# program found no room, and its notes were left out.
NOTES_LOST = "audio: no room for"


def ref_renderer(renderer, platform):
    """What "{renderer}" names in a picture reference's path: the renderer on a PC (refs/vulkan), the system and the
    renderer on a device (refs/android-vulkan): a device draws at its own screen's size and its own GPU, so its pictures
    are its own references, as the gate keeps the tablet's apart from the PC's (tools/gate/pictures.py)."""
    return ("android-" + renderer) if str(platform).startswith("android") else renderer


def ref_path(folder, ref, renderer, platform):
    """A picture reference's file: "{renderer}" in its path names the renderer (ref_renderer). On a device, a reference whose
    path names none (one picture for every PC renderer) is the device's own, in a folder of the device's name beside it
    (2404-f90 -> android-vulkan/2404-f90): the device draws at its own screen's size (N-2043)."""
    named = ref_renderer(renderer, platform)
    if "{renderer}" not in ref and str(platform).startswith("android"):
        ref = str(pathlib.PurePosixPath(ref).parent / named / pathlib.PurePosixPath(ref).name)
    return folder / ref.replace("{renderer}", named)


def box_in_picture(box, window, width, height):
    """A test's box names pixels of its window. A screen that scales its windows (150%) makes the picture larger in the
    same shape: the same place of it. A picture of another shape is taken as it is."""
    if width == window[0] or width * window[1] != height * window[0]:
        return box
    left, top, right, bottom = (edge * width / window[0] for edge in (box[0], box[1], box[0] + box[2], box[1] + box[3]))
    x, y = round(left), round(top)
    return [x, y, max(1, round(right) - x), max(1, round(bottom) - y)]


# What the run was, by its own log: the renderer the game started (the last one, where a first choice did not start), whether a program
# drew the pictures in a graphics card's place, the tracer's preset, and the pictures the renderer showed beside the game's steps.
RAN_RENDERER = re.compile(r"^\[gpu\] (?:adapter=.* api=|(?=d3d12 debug-layer))(d3d12|d3d11|vulkan|metal)\b")
RAN_SOFTWARE = re.compile(r'^\[gpu\] adapter="(?:[^"]*(?:Microsoft Basic Render|llvmpipe|lavapipe|SwiftShader)[^"]*"|.*" .*\bsoftware=1\b)', re.I)
RAN_PRESET = re.compile(r"^\[rt\] parts: preset (\S+)")
RAN_SHOWN = re.compile(r"\bhost: frame (\d+),.* renderer frames (\d+)$")
# render_config.h RtPreset: the four named ones by name or id, custom by name; any other value, and none, High.
PRESETS = ("low", "medium", "high", "ultra", "custom")
NAMED_PRESETS = 4
# A picture is taken within a second of the game from the step that asked it (0 to 37 frames in the 4,000 kept ones of December 2026).
PICTURE_LATE = 60
# The host shows two pictures a game step on every renderer and device; under one, whole steps were never drawn.
SHOWN_LEAST = 1
SHOWN_FROM = 60      # steps: a shorter run is mostly its start


def screen_size():
    """(width, height) of this PC's main display, None where the runner cannot ask. A window cannot be larger than its desktop: Windows cuts a
    3840x2160 test window on a 3840x2160 display to what the title bar leaves."""
    if platform.system() != "Windows":
        return None
    import ctypes
    user = ctypes.WinDLL("user32")
    user.SetProcessDPIAware()   # else the sizes are those of a screen without scaling
    return user.GetSystemMetrics(0), user.GetSystemMetrics(1)


def windows_asked(test, screen):
    """{picture: [w, h]}: the window each picture step is taken in (the test's, or the last window step's before it); the whole display where
    the test's settings ask for a full-screen mode, and None where the run is a visible one (it takes the display) or opens the mode's row,
    and for a picture of a mod's window or second screen (its size is the display's own)."""
    now, out = list(test["window"]), {}
    mode = next((a.partition("=")[2] for a in test.get("settings", []) if a.startswith("GALAXY_DISPLAY_MODE=")), "windowed")
    if mode not in ("windowed", "0"):
        now = screen and list(screen)
    rows = [bytes.fromhex(s["line"].split()[1]).decode("utf-8", "replace") for s in test["steps"] if s["line"].startswith("settings_row ")]
    if test.get("visible") or any("DISPLAY" in r.upper() or "WINDOW" in r.upper() for r in rows):
        now = None
    for s in test["steps"]:
        if s["action"] == "window" and now is not None:
            now = [int(n) for n in s["line"].split()[1:3]]
        elif "picture" in s:
            # A picture of a mod's second screen or window has that display's size, not the game window's.
            out[s["picture"]] = None if s["line"].startswith("display_picture ") else now
    return out


def preset_asked(test):
    """The preset the tracer has to start with, None where the test's settings or its steps before do not fix one."""
    given = dict(a.partition("=")[::2] for a in test.get("settings", []))
    if any(k.startswith("GALAXY_RAY_TRACING_") and k not in ("GALAXY_RAY_TRACING_QUALITY", "GALAXY_RAY_TRACING_DENOISER", "GALAXY_RAY_TRACING_RECONSTRUCTION",
                                                             "GALAXY_RAY_TRACING_LANDING_SHADOW") for k in given):
        return None   # 2.0.0's own levels: Custom or not as the old keys settle it
    if any(s["action"] in ("settings", "row", "key", "text") for s in test["steps"]) or "rt-toggle" in str(test.get("diagnostics")):
        return None
    if test.get("continue_from") and not {"GALAXY_RT_PRESET", "GALAXY_RAY_TRACING_QUALITY"} & set(given):
        return None   # the player of the test before plays on with the settings they left: that test's steps say which
    if "GALAXY_RT_PRESET" in given:
        value = given["GALAXY_RT_PRESET"]
        if value.isdigit() and int(value) < NAMED_PRESETS:
            return PRESETS[int(value)]
        return value if value in PRESETS else "high"   # a value that is no preset reads as High, whatever the old key says
    value = given.get("GALAXY_RAY_TRACING_QUALITY", "high")
    if value.isdigit() and int(value) < NAMED_PRESETS:
        return PRESETS[int(value)]
    return value if value in PRESETS[:NAMED_PRESETS] else "high"


def one_colour(path):
    """Whether a picture is one colour from edge to edge. Such a file is a thousandth of its pixels' size, so only a tiny one is read, and not
    one by one: every picture here is write_png's, whose rows are the pixels as they are behind a zero."""
    data = path.read_bytes()
    w, h = struct.unpack(">II", data[16:24])
    if len(data) > w * h * 3 // 100 + 200:
        return False
    at, packed = 8, b""
    while at + 8 <= len(data):
        length, kind = struct.unpack(">I4s", data[at:at + 8])
        packed += data[at + 8:at + 8 + length] if kind == b"IDAT" else b""
        at += 12 + length
    raw = zlib.decompress(packed)
    if len(raw) != h * (w * 3 + 1) or any(raw[::w * 3 + 1]):
        rgb = read_png(path)[2]
        return rgb == rgb[:3] * (w * h)
    return raw == (b"\0" + raw[1:4] * w) * h


def request_checks(test, renderer, run_folder, ran, log_lines, by_key, add):
    """That the run was the one asked for (D-38): its renderer, a graphics card, the tracer's preset, and pictures that are whole, of the
    asked size, taken when asked and drawn at the game's pace. A fact the log does not state is a fail: nothing was shown to hold."""
    named = [m.group(1) for m in map(RAN_RENDERER.match, log_lines) if m]
    # The one asked for; where the test's own settings choose a renderer, the start hands on to it.
    chosen = [a.partition("=")[2] for a in test.get("settings", []) if a.startswith("GALAXY_RENDERER=")]
    wanted = chosen[-1] if chosen else renderer
    add("the game ran on %s" % wanted, bool(named) and named[-1] == wanted, named[-1] if named else "the log names no renderer")
    software = [line for line in log_lines if RAN_SOFTWARE.match(line)]
    if ran.get("software"):
        add("a software device drew it, as asked", bool(software), software[:1])
    else:
        add("a graphics card drew it", not software, software[:1])
    presets = [m.group(1) for m in map(RAN_PRESET.match, log_lines) if m]
    wanted = preset_asked(test)
    if presets and wanted is not None:
        add("the tracer's preset is %s" % wanted, presets[0] == wanted, presets[0])
    shown = [(int(m.group(1)), int(m.group(2))) for m in map(RAN_SHOWN.search, log_lines) if m]
    if shown and shown[-1][0] >= SHOWN_FROM:
        add("a picture was shown for every game step", shown[-1][1] >= SHOWN_LEAST * shown[-1][0], "%d pictures over %d steps" % shown[-1][::-1])
    late = {key[8:]: facts[-1]["frame"] - facts[-1]["value"]["asked_at"] for key, facts in by_key.items()
            if str(key).startswith("picture.") and isinstance(facts[-1].get("value"), dict) and isinstance(facts[-1]["value"].get("asked_at"), int)}
    add("every picture was taken within %d frames of its step" % PICTURE_LATE, all(0 <= n <= PICTURE_LATE for n in late.values()),
        {k: n for k, n in late.items() if not 0 <= n <= PICTURE_LATE})
    blank, sizes, screen = [], [], ran.get("screen")
    asked = windows_asked(test, screen)
    # Only a picture the test says is of one colour (a mean_rgb check with "one_colour": true: 2491's f70, which the mod
    # clears green) may be: an average alone does not say so, and a blank frame of the right average shows no structure.
    coloured = {c["picture"] for c in test.get("expect", ()) if c.get("kind") == "mean_rgb" and c.get("one_colour")}
    for path in sorted((run_folder / "pictures").glob("*.png")):
        if path.stem not in asked or path.stem in (ran.get("missing_outputs") or ()):
            continue
        try:
            with path.open("rb") as file:
                got = struct.unpack(">II", file.read(24)[16:24])
            if one_colour(path) and path.stem not in coloured:
                blank.append(path.stem)
        except Exception as error:  # noqa: BLE001 - whatever is wrong with the file, it is no picture
            blank.append("%s cannot be read: %s" % (path.stem, error))
            continue
        want = asked[path.stem]
        # Of a device's pictures the size is its screen's; a window as large as this PC's desktop is cut to it.
        if HOST_SYSTEM == "windows" and want is not None and not all(g == w or (screen and g <= w and min(g, w) >= s - 100) for g, w, s in zip(got, want, screen or (0, 0))):
            sizes.append("%s is %dx%d, %dx%d asked" % (path.stem, *got, *want))
    add("no picture is one colour", not blank, blank)
    add("every picture has its window's size", not sizes, sizes)


def evaluate(test, renderer, run_folder, ran):
    """The verdict and every check, from the run's files."""
    limit = ran.get("limit", test["limit"])     # less than the test's own where the gate knows its usual time (Place.limit)
    facts = read_facts(run_folder)
    log_text = (run_folder / "run.log").read_text(encoding="utf-8", errors="replace") if (run_folder / "run.log").exists() else ""
    log_lines = log_text.splitlines()
    by_key = {}
    for f in facts:
        by_key.setdefault(f.get("key"), []).append(f)
    checks = []

    def add(name, ok, actual):
        checks.append({"check": name, "result": "pass" if ok else "fail", "actual": actual})
        return ok

    # A crash's dump. A stall's (nebula-hang-*.dmp: the host's every-thread dump when a test run's game made no frame for
    # 10 s; the game goes on) is no crash: a pause is judged by the game's step lines, below.
    dumps = sorted(p.name for p in run_folder.glob("*.dmp") if not p.name.startswith("nebula-hang-"))
    # A pause of HANG_SECONDS or more in the game's step lines is a hang, whether or not the runner was watching (the runner
    # ends a game as hung at that point, so a log with such a pause is one it did not watch).
    long_gaps = [seconds for seconds, _ in stalls_in(log_lines, stood=ran.get("stood", ())) if seconds >= HANG_SECONDS]
    stop = by_key.get("harness.stop", [])
    end = by_key.get("harness.end", [])
    crash_lines = [line for line in log_lines if CRASH_LINE.match(line)]
    # The game gone by itself before its limit and before its end step, with a code that is not 0: a crash, also when
    # it left no crash line and no dump (Windows ends a process whose heap is found corrupt, 0xC0000374, without
    # calling its exception handlers). A run stopped at the limit is ended by the game's own --seconds (exit 0) or by
    # watch_run after it, never before it.
    code = ran.get("code")
    died = (not end and not stop and isinstance(code, int) and code != 0
            and ran.get("seconds", float(limit)) < limit)
    # After the end step (ends "crash-at-stop"): the game gone with a code that is not 0 while it stopped.
    died_at_stop = (test["ends"] == "crash-at-stop" and bool(end) and not stop and isinstance(code, int) and code != 0)
    crashed = bool(dumps or crash_lines or died or died_at_stop)
    # A test that must end in a crash (ends "crash", or "crash-at-stop" once its end step was reached) that crashed is
    # judged by its checks, as any run that ended; a crash-at-stop test that crashed before its end step is a crash.
    meant = crashed and (test["ends"] == "crash" or (test["ends"] == "crash-at-stop" and bool(end)))
    verdict, reason = None, None
    declined = [line for line in log_lines if "fatal: --extension" in line or "extension: test extension:" in line]
    # The host could not open the bin folder's game.pak (host_main.cpp open_pak: another store version, or unreadable).
    unopened = [line for line in log_lines if "import: The game files need importing again" in line]
    if unopened and not dumps:
        verdict = "harness-error"
        reason = "the bin folder's game.pak did not open (another store version than this build's store_version.inc, or unreadable): %s" % unopened[0]
    elif declined and not dumps:
        # The extension refused the run's folders: the runner's fault, not the game's.
        verdict = "harness-error"
        reason = "the test extension declined the run: %s" % " | ".join(declined)
    elif crashed and not meant:
        verdict = "crashed"
        reason = "dump %s; last lines: %s" % (", ".join(dumps) or "none", " | ".join(log_lines[-5:]))
        if not dumps and not crash_lines:
            reason = "the game ended after %.1f s with exit %d (0x%08X) before its end step, with no crash line and no dump; %s" % (
                ran.get("seconds", 0.0), code, code & 0xFFFFFFFF, reason)
    elif ran.get("no_exit_record"):
        # The tablet's record of how the game's process ended never came (luma_test_android.py): nothing is known of the end.
        verdict = "no-exit-record"
        reason = "the tablet gave no exit record for the game's process, so how the game ended is not known"
    elif stop:
        verdict = stop[-1]["value"].get("verdict", "fail")
        reason = stop[-1]["value"].get("reason", "")
    elif ran.get("held"):
        verdict = "fail"
        reason = ("the settings menu held the game's start for %d s with nothing new, so the test's frame 0 never came: the test "
                  "needs a menu step that answers it (the screen is in run.log)" % ran["held"])
    elif ran.get("hung"):
        hung = ran["hung"]
        verdict = "hung"
        reason = "the game completed no step for %d s while its process was alive (it stood at frame %s); %s" % (
            hung["seconds"], hung["frame"],
            ("stall dump: %s" % ", ".join(hung["dumps"])) if hung.get("dumps") else "no stall dump was written")
    elif not end and not meant:
        if ran.get("limit_hit") and ran.get("stepped") and ran.get("rate") is not None:
            # The limit passed with the game stepping: how much game time did it get? At 80% of full speed or more the
            # machine was not the reason; under that it is too slow, which the gate runs again alone.
            share = ran["rate"] / GAME_STEPS_PER_SECOND
            if share >= FULL_SPEED_SHARE:
                verdict = "not-reached"
                reason = "its end was not reached in %s s although the game ran at full speed" % limit
            else:
                verdict = "too-slow"
                reason = ("too slow on this machine now: still moving when its time limit of %s s passed "
                          "(the game ran at %d%% of full speed)" % (limit, round(share * 100)))
        else:
            verdict = "timeout"
            reason = "the run did not reach its end step within limit_seconds (%s s)" % limit
            if ran.get("limit_hit"):
                reason += ", and the game never took a step"
            stalled = [line for line in log_lines if "the game made no frame for" in line]
            if stalled:
                reason += "; %s" % stalled[0].split("host: ", 1)[-1]
    # Always checked (test-harness.md 3.7).
    if ran.get("unwatched"):
        add("every process the game started in its place was watched to its end", False, ran["unwatched"])
    if test["starts"] is not None:
        add("the game started %d time%s" % (test["starts"], "" if test["starts"] == 1 else "s"),
            ran.get("starts") == test["starts"], ran.get("starts"))
    end_step = next(s for s in test["steps"] if s["action"] == "end")
    # A menu step takes the time it takes, and a frame written after one waits for it: the end is then not before its frame.
    after_menu = any(s["action"] == "menu" for s in test["steps"][:test["steps"].index(end_step)])

    def at_end(frame):
        return end_step["at"] is None or frame == end_step["at"] or (after_menu and isinstance(frame, int) and frame > end_step["at"])
    if test["ends"] in ("crash", "crash-at-stop"):
        if test["ends"] == "crash":
            # The crash is the run's end: before the end step, by the host's crash reporter (its line, a dump, the
            # game gone with a code that is not 0, not killed at the limit).
            add("the game ended in a crash before its end step", crashed and not end,
                (crash_lines[:1] or dumps) if not end else end[-1]["value"].get("frame"))
        else:
            # The end step reached, then the crash while the game stopped.
            frame = end[-1]["value"].get("frame") if end else None
            add("the run reached its end step", bool(end) and at_end(frame), frame)
            add("the game crashed while it stopped, after its end step", crashed and bool(end),
                crash_lines[:1] or dumps or ran.get("code"))
        # By the platform the game ran on (HOST: luma_test_android.py sets a device's), not this computer's.
        if HOST["platform"].startswith("windows"):
            add("a crash dump was written", bool(dumps), dumps)
        elif HOST["platform"].startswith("android"):
            # Android writes no dump of ours either: its exit record gives a signal's end as 128 + the signal
            # (luma_test_android.py exit_record).
            add("the game ended by a signal", isinstance(ran.get("code"), int) and 128 < ran["code"] < 160, ran.get("code"))
        else:
            # Linux and macOS write no dump of their own: the crash lines, then the signal's default action ends the
            # game, which the process's code gives as the signal's negative number.
            add("the game ended by a signal", isinstance(ran.get("code"), int) and ran["code"] < 0, ran.get("code"))
        add("the game ended with a code other than 0", ran.get("code") not in (0, None), ran.get("code"))
    else:
        if end:
            frame = end[-1]["value"].get("frame")
            add("the run ended at its end step", at_end(frame), frame)
        add("no crash dump", not dumps, dumps)
        add("the game took a step at least every %d s" % HANG_SECONDS, not ran.get("hung") and not long_gaps,
            long_gaps or ([ran["hung"]["seconds"]] if ran.get("hung") else []))
        add("the game quit by itself with exit 0", ran.get("code") == 0, ran.get("code"))
    # The game says this once when it cannot give a refusal in words (mod_plugins.cpp validate_message): the importer's
    # library did not load or has no luma_validate_message. Every refusal of the run is then codes only.
    coded = [line for line in log_lines if "refusals are given as codes" in line]
    add("refusals are given in words", not coded, coded)
    # The constants watch's line (the gate's Direct3D 11 runs turn the watch on) fails the run, whatever else it says.
    watched = [line for line in log_lines if CONSTANTS_WATCH in line]
    if watched:
        add("the constants watch saw every read right", False, watched[:3])
    if test["ends"] == "end" and end:
        # Nothing the game asked for was lost (galaxy/loss_report.h): the [loss] counts the host logs at its exit (a draw
        # with no material or pipeline, a texture drawn blank, a sound read past its memory) are all 0, and the game left
        # no notes out of a sound.
        report = [line for line in log_lines if line.startswith("[loss] ") and not line.startswith("[loss] first")]
        counts = re.findall(r"([\w-]+)=(\d+)", report[-1]) if report else []
        notes = [line for line in log_lines if NOTES_LOST in line]
        add(LOSS_CHECK, bool(report) and bool(counts) and all(v == "0" for _, v in counts) and not notes,
            notes[:3] if notes else report[-1] if report else NO_LOSS_REPORT)
        resets = [line for line in log_lines if RESET_LINE in line]
        asked = sum(1 for s in test["steps"] if s["action"] == "lose_device")
        lost = [] if asked else [line for line in log_lines if CARD_LOST.search(line) and line not in resets]
        add(RESET_CHECK, len(resets) <= asked and not lost, (resets + lost)[:3])
    if test["ends"] == "end" and end:
        # Every picture a step asked was written (the host writes them from the GPU at its exit, waiting 5 s): a test
        # whose picture never came is not a pass, whether or not a check of its own reads that picture.
        # A near picture is in near/ (near_apart), the rest in pictures/. One that was cut short is there too (finish_pictures makes a PNG of
        # what it holds), and settle_outputs has said so.
        cut = ran.get("missing_outputs") or ()
        unwritten = sorted(s["picture"] for s in test["steps"] if "picture" in s and (
            s["picture"] in cut or not any((run_folder / place / (s["picture"] + ".png")).exists() for place in ("pictures", NEAR_FOLDER))))
        add(WRITTEN_CHECK, not unwritten, unwritten)
        request_checks(test, renderer, run_folder, ran, log_lines, by_key, add)
    for bad in by_key.get("harness.bad_fact", []):
        add("every fact is well formed (JSON, a key a mod may log)", False, bad["value"])
    if not test["bare"]:
        loaded = by_key.get("mod.%s.loaded" % GAME_HALF_ID, [])
        add("the game half loaded", bool(loaded) and loaded[-1]["value"] is True, loaded[-1]["value"] if loaded else None)
        # A crash test's fault may come before the setup's last item (a hook on the first frame of play): its items
        # are those the run verified before the crash (one that failed stops the run: harness.stop, above).
        add("every setup item verified" + (" before the crash" if meant else ""),
            bool(by_key.get("setup.done")) or (meant and not stop),
            [f["key"] for f in facts if f.get("key", "").startswith("setup.")])
    for mod_id, m in ran["mods"]:
        loaded = by_key.get("mod.%s.loaded" % mod_id, [])
        value = loaded[-1]["value"] if loaded else None
        if m["loads"] and m["has_code"]:
            add("the mod %s loaded" % mod_id, value is True, value)
    # A guard event is the mod log's entry from the guard (LumaModLog source "guard", LumaGuard.cpp caught()): a mod
    # whose code faulted and was caught. A test passes with one only when it names that mod in faults, and a mod it
    # names there must have faulted. The guard's rows written to a mod that stays on (its call cut short, Guard.CutUntold;
    # a library named the common place of two callers' faults, Guard.CommonPlace) are not its faults.
    guarded = {}
    for f in by_key.get("modlog", []):
        v = f.get("value")
        if isinstance(v, dict) and v.get("source") == "guard" and v.get("row") not in ("Guard.CutUntold", "Guard.CommonPlace"):
            guarded.setdefault(str(v.get("mod")), v.get("text"))
    for mod, said in sorted(guarded.items()):
        add("guard event in %s is listed in faults" % mod, mod in test["faults"], said)
    for mod in test["faults"]:
        add("the listed fault in %s happened (a guard event)" % mod, mod in guarded, None)
    # The test's own checks.
    for c in test["expect"]:
        if c["kind"] == "fact":
            got = [f for f in by_key.get(c["key"], []) if c["frames"] is None or c["frames"][0] <= f["frame"] <= c["frames"][1]]
            name = "fact %s %s %s" % (c["key"], c["op"], json.dumps(c["value"]))
            if c["frames"] is not None:
                name += " in frames %d-%d" % tuple(c["frames"])
            if c["matching"] is not None:
                got = [f for f in got if has_value(f["value"], c["matching"])]
                name += " matching %s" % json.dumps(c["matching"], ensure_ascii=False)
            if c["op"] == "absent":
                add(name, not got, [f["value"] for f in got])
                continue
            if c["op"] == "exists":
                add(name, bool(got), got[-1]["value"] if got else None)
                continue
            if c["op"] == "count":
                add(name, len(got) == c["value"], len(got))
                continue
            if not got:
                add(name, False, None)
                continue
            values = [f["value"] for f in got]
            if c.get("field") is not None:
                values = [member(v, c["field"]) for v in values]
                name += " field %s" % c["field"]
            if c["op"] == "rises_at_most":
                numbers = [v for v in values if isinstance(v, (int, float)) and not isinstance(v, bool)]
                if len(numbers) < 2 * RISE_WRITES or len(numbers) != len(values):
                    add(name, False, "%d of %d writes are numbers; %d needed" % (len(numbers), len(values), 2 * RISE_WRITES))
                    continue
                rise = rise_of(numbers)
                add(name, rise <= c["value"], rise)
                continue
            results = [v is not NO_MEMBER and check_value(v, c["op"], c["value"], c["within"]) for v in values]
            values = [None if v is NO_MEMBER else v for v in values]
            pick = {"last": results[-1:], "first": results[:1], "any": [any(results)], "all": [all(results)]}[c["when"]]
            add(name + " (" + c["when"] + ")", all(pick), values[-1] if c["when"] == "last" else values[0] if c["when"] == "first" else values)
        elif c["kind"] in ("log", "no_log"):
            pattern = re.compile(c["pattern"])
            hits = [line for line in log_lines if pattern.search(line)]
            if c["kind"] == "log" and c.get("times") is not None:
                # exactly n lines: "said once" is a count, not a presence
                add("log matches %s %d times" % (c["pattern"], c["times"]), len(hits) == c["times"], [len(hits)] + hits[:3])
            elif c["kind"] == "log":
                add("log matches %s" % c["pattern"], bool(hits), hits[:1])
            else:
                add("no log line matches %s" % c["pattern"], not hits, hits[:3])
        elif c["kind"] == "save_file":
            have = run_folder / "saves" / c["name"]
            if c["is"] == "absent":
                add("the save folder has no %s" % c["name"], not have.exists(), None)
            else:
                wanted = test["folder"] / test["saves"] / c["name"]
                add("the save folder's %s is as the test placed it" % c["name"],
                    have.is_file() and have.read_bytes() == wanted.read_bytes(),
                    "%d bytes" % have.stat().st_size if have.is_file() else "missing")
        elif c["kind"] in ("like", "unlike", "mean_rgb"):
            png = run_folder / "pictures" / (c["picture"] + ".png")
            if not png.exists():
                add("picture %s was kept" % c["picture"], False, None)
                continue
            w, h, rgb = read_png(png)
            box = c["box"]
            if c["kind"] == "mean_rgb":
                box = box_in_picture(box, test["window"], w, h)
            if box and (box[0] + box[2] > w or box[1] + box[3] > h):
                raise HarnessError("the box %s is outside the %dx%d picture %s" % (box, w, h, c["picture"]))
            if c["kind"] == "mean_rgb":
                x0, y0, bw, bh = box
                sums = [0, 0, 0]
                for y in range(y0, y0 + bh):
                    for x in range(x0, x0 + bw):
                        for k in range(3):
                            sums[k] += rgb[(y * w + x) * 3 + k]
                mean = [s / (bw * bh) for s in sums]
                distance = math.sqrt(sum((m - r) ** 2 for m, r in zip(mean, c["rgb"])))
                add("picture %s box %s mean %s within %s" % (c["picture"], c["box"], c["rgb"], c["within"]), distance <= c["within"],
                    [round(m, 2) for m in mean])
                continue
            ref = ref_path(test["folder"], c["ref"], renderer, HOST["platform"])
            if not ref.is_file():
                raise HarnessError("the reference %s is missing (luma_test.py refs writes it after you look)" % ref)
            rw, rh, rrgb = read_png(ref)
            if (rw, rh) != (w, h):
                add("picture %s %s %s" % (c["picture"], c["kind"], c["ref"]), False,
                    "the picture is %dx%d, the reference %dx%d" % (w, h, rw, rh))
                continue
            value = rmse(rgb, rrgb, w, box)
            ok = value <= c["rmse"] if c["kind"] == "like" else value > c["rmse"]
            add("picture %s %s %s rmse %s %s" % (c["picture"], c["kind"], c["ref"], "<=" if c["kind"] == "like" else ">", c["rmse"]),
                ok, round(value, 3))
        elif c["kind"] == "sound":
            add("sound %s rms %s" % (c["frames"], c["rms"]), *sound_check(run_folder, facts, c))
    near_checks(test, renderer, run_folder, log_lines, add)
    failed = [c for c in checks if c["result"] == "fail"]
    absent = ran.get("missing_outputs") or []
    if verdict is None and failed and absent and all(
            (c["check"] == WRITTEN_CHECK and set(c["actual"]) <= set(absent))
            or (c["check"] == LOSS_CHECK and c["actual"] == NO_LOSS_REPORT) for c in failed):
        # What the game writes at its exit was still not there OUTPUT_SECONDS after the game ended (settle_outputs), and
        # nothing else is wrong: the game is not shown wrong; whatever wrote the file, or kept it from the folder, did not.
        verdict = "output-missing"
        reason = "the game ended, and %d s later this was still not there: %s" % (OUTPUT_SECONDS, ", ".join(absent))
    if verdict is None:
        verdict, reason = ("fail", "%s (actual: %s)" % (failed[0]["check"], json.dumps(failed[0]["actual"]))) if failed else ("pass", "")
    elif verdict == "pass" and watched:
        verdict, reason = "fail", "the constants watch saw a wrong read: %s" % watched[0]
    return verdict, reason, checks, facts


def sound_check(run_folder, facts, c):
    """RMS in dBFS of the mix over test frames [a, b], at 60 game frames a second from the game frame that is frame 0.
    Unproven until a test shows the WAV's first sample is game frame 0 (harness.clock); the check says what it used."""
    clock = [f for f in facts if f.get("key") == "harness.clock"]
    wav = run_folder / "audio.wav"
    if not clock or not wav.is_file():
        return False, "no harness.clock fact or no audio.wav"
    data = wav.read_bytes()
    if data[0:4] != b"RIFF" or data[8:12] != b"WAVE":
        return False, "audio.wav is not a RIFF WAVE file"
    fmt, samples, at = None, None, 12
    while at + 8 <= len(data):
        cid, size = data[at:at + 4], struct.unpack("<I", data[at + 4:at + 8])[0]
        body = data[at + 8:at + 8 + size]
        if cid == b"fmt " and len(body) >= 16:
            fmt = struct.unpack("<HHIIHH", body[:16])
        elif cid == b"data":
            samples = body
        at += 8 + size + (size & 1)
    if fmt is None or samples is None:
        return False, "audio.wav has no fmt or no data chunk"
    tag, channels, rate, _, _, bits = fmt
    if tag != 1 or channels != 2 or bits != 16:
        return False, "audio.wav is format %d, %d channels, %d bits; the check reads 16-bit PCM stereo" % (tag, channels, bits)
    base = clock[-1]["value"]["game_frame"]
    first = int((base + c["frames"][0]) * rate / 60) * 4
    last = int((base + c["frames"][1] + 1) * rate / 60) * 4
    chunk = samples[first:last]
    if len(chunk) < 4:
        return False, "the WAV has no samples there"
    values = struct.unpack("<%dh" % (len(chunk) // 2), chunk[:len(chunk) // 2 * 2])
    rms = math.sqrt(sum(v * v for v in values) / len(values)) / 32768.0
    db = 20 * math.log10(rms) if rms > 0 else -math.inf
    return c["rms"][0] <= db <= c["rms"][1], round(db, 2)


def picture_complete(path):
    """Whether a picture file the game wrote is all there: a P6 picture holds the bytes its header counts, a PNG ends with its
    IEND chunk. A file still being written, or cut short, is not."""
    path = pathlib.Path(path)
    try:
        data = path.read_bytes()
    except OSError:
        return False
    if path.suffix == ".png":
        return data[:8] == b"\x89PNG\r\n\x1a\n" and data[-12:] == b"\x00\x00\x00\x00IEND\xaeB`\x82"
    try:
        w, h, rgb = read_ppm(path)
    except (ValueError, IndexError):
        return False
    return len(rgb) == w * h * 3


def settle_outputs(test, run_folder, ran, limit=OUTPUT_SECONDS, clock=time.monotonic, sleep=time.sleep):
    """What the game writes at its own exit, waited for until it is there and complete, at most `limit` seconds from when the
    game ended: each picture a step asked (pictures/<name>.ppm, or .png once the runner has made it) and the loss report in
    run.log. Returns the names of what was still not there, empty when all came. Only a game that reached its end step and
    ended by itself is held to it (a crashed, hung or ended-at-its-limit game wrote what it wrote). The wait ends at once
    when everything is there, and runs the whole `limit` when something is not: the game's own wait at its exit for the
    card is a fixed time, after which it ends without the file, and a slow disk can still be writing what it did write."""
    if test["ends"] != "end" or ran.get("code") is None or ran.get("hung"):
        return []
    if not any(f.get("key") == "harness.end" for f in read_facts(run_folder)):
        return []
    log = run_folder / "run.log"
    pictures = [s["picture"] for s in test["steps"] if "picture" in s]
    deadline = clock() + limit
    while True:
        missing = []
        for name in pictures:
            folder = run_folder / "pictures"
            if not any((folder / (name + ext)).exists() and picture_complete(folder / (name + ext)) for ext in (".png", ".ppm")):
                missing.append(name)
        try:
            text = log.read_text(encoding="utf-8", errors="replace")
        except OSError:
            text = ""
        if not any(line.startswith("[loss] ") and not line.startswith("[loss] first") for line in text.splitlines()):
            missing.append("the [loss] report in run.log")
        if not missing or clock() >= deadline:
            return missing
        sleep(0.2)


def finish_pictures(run_folder):
    """Each picture of the run as a PNG, side by side: zlib lets the other threads run, and the machine is held until they are written. The files
    are the same bytes in any order of work."""
    def one(ppm):
        w, h, rgb = read_ppm(ppm)
        # A phone draws for its panel, which can lie on its side: the picture as the player holds it is the run's own upright copy.
        upright = ppm.with_name(ppm.name + ".display.ppm")
        if w < h and upright.exists() and (turned := read_ppm(upright))[:2] == (h, w):
            w, h, rgb = turned
        write_png(ppm.with_suffix(".png"), w, h, rgb)
        return ppm.stem
    taken = sorted((run_folder / "pictures").glob("*.ppm"))
    with concurrent.futures.ThreadPoolExecutor(min(16, os.cpu_count() or 4)) as pool:
        names = list(pool.map(one, taken))
    for ppm in taken:
        ppm.unlink()
    return names


# "near": one renderer's pictures judged to within a bound of a stored picture, not bit for bit by the gate
# (tools/gate/pictures.py judges every picture in a run's pictures/ folder bit for bit). It is for a renderer whose driver
# does not draw the same pixels each run: on the PC's card, Direct3D 11 blending into a multisampled target sometimes stores
# a pixel's samples as one value, the floor of their mean, run by run (ledger P-387, a driver's doing: a program of its own
# shows it, and Direct3D 12 and Vulkan draw the same scene the same each run). The pictures named move to near/, out of the
# gate's sight, and each is compared with the stored picture its hash names (the gate's store, NEBULA_PICTURES, outside the
# repository): it passes when no channel of any pixel is off by more than `levels` and at most `pixels` pixels are off at all.
# The stored picture is of one adapter and driver (`machine`); a run on another is not judged, as the gate does not judge a
# run of an adapter or driver no machine row names.
NEAR_STORE = os.environ.get("NEBULA_PICTURES", "D:/NebulaWork/pictures")
NEAR_FOLDER = "near"


def read_near(t, steps, renderers, expect=()):
    if "near" not in t:
        return None
    n = t["near"]
    keys_known(n, "near", {"renderer", "machine", "levels", "pixels", "pictures"})
    for key in ("renderer", "machine", "levels", "pixels", "pictures"):
        if key not in n:
            raise HarnessError("near has no %s" % key)
    renderer = text(n, "renderer", "near")
    if renderer not in renderers:
        raise HarnessError("near.renderer %s is not one of the test's renderers" % renderer)
    machine = n["machine"]
    if not (isinstance(machine, list) and len(machine) == 2 and all(isinstance(v, str) and v for v in machine)):
        raise HarnessError("near.machine must be [adapter, driver], two texts")
    levels = whole(n, "levels", "near", 1)
    if levels > 8:
        raise HarnessError("near.levels must be at most 8: a bound for a driver's last-bit difference, not for a change")
    pixels = whole(n, "pixels", "near", 1)
    pictures = n["pictures"]
    taken = {s["picture"] for s in steps if "picture" in s}
    if not isinstance(pictures, dict) or not pictures:
        raise HarnessError("near.pictures must name a picture's stored hash by its name")
    for name, sha in pictures.items():
        if name not in taken:
            raise HarnessError("near.pictures: no step takes a picture named %s" % name)
        if any(c.get("picture") == name for c in expect):
            raise HarnessError("near.pictures: %s is judged by an expectation too; a near picture is judged only by near" % name)
        if not (isinstance(sha, str) and re.fullmatch(r"[0-9a-f]{64}", sha)):
            raise HarnessError("near.pictures.%s must be a picture's SHA-256 (64 lower-case hex digits)" % name)
    return {"renderer": renderer, "machine": (machine[0], machine[1]), "levels": levels, "pixels": pixels, "pictures": dict(pictures)}


def near_apart(test, renderer, run_folder):
    """The near pictures of the run moved out of pictures/ (which the gate judges bit for bit) to near/."""
    near = test.get("near")
    if not near or renderer != near["renderer"]:
        return
    target = run_folder / NEAR_FOLDER
    for name in near["pictures"]:
        png = run_folder / "pictures" / (name + ".png")
        if png.is_file():
            target.mkdir(exist_ok=True)
            os.replace(png, target / png.name)


def near_store_path(sha, store=None):
    return pathlib.Path(store or NEAR_STORE) / sha[:2] / (sha + ".png")


def pixel_sha(w, h, rgb):
    """The gate's hash of a picture's pixels (tools/gate/pictures.py pixel_hash): SHA-256 of "W H\\n" and the RGB rows."""
    return hashlib.sha256(b"%d %d\n" % (w, h) + rgb).hexdigest()


def near_difference(a, b):
    """(pixels with any channel off, the largest channel difference) of two RGB pictures of one size."""
    off, largest = 0, 0
    for at in range(0, len(a), 3):
        d = max(abs(a[at] - b[at]), abs(a[at + 1] - b[at + 1]), abs(a[at + 2] - b[at + 2]))
        if d:
            off += 1
            if d > largest:
                largest = d
    return off, largest


def machine_of(log_lines):
    """(adapter, driver) of a run, as the result names them and the gate reads them (pictures.py adapter_of)."""
    gpu = gpu_line(log_lines)
    m = re.match(r'\s*"([^"]*)"', gpu)
    driver = next((l.split("=", 1)[1].strip() for l in log_lines if l.startswith("[gpu] driver=")), "")
    return (m.group(1) if m else gpu, driver)


def near_checks(test, renderer, run_folder, log_lines, add, store=None):
    near = test.get("near")
    if not near or renderer != near["renderer"]:
        return
    here = machine_of(log_lines)
    for name, sha in sorted(near["pictures"].items()):
        label = "picture %s near %s (at most %d levels, at most %d pixels)" % (name, sha[:12], near["levels"], near["pixels"])
        png = run_folder / NEAR_FOLDER / (name + ".png")
        if not png.is_file():
            add(label, False, "the run took no picture %s" % name)
            continue
        if here != near["machine"]:
            add(label, True, "not judged: drawn on %s driver %s; the stored picture is of %s driver %s" % (here + near["machine"]))
            continue
        ref = near_store_path(sha, store)
        if not ref.is_file():
            raise HarnessError("the stored picture %s is not in the picture store (%s)" % (sha, ref))
        rw, rh, rrgb = read_png(ref)
        if pixel_sha(rw, rh, rrgb) != sha:
            raise HarnessError("the stored picture %s does not hold the pixels its hash names" % ref)
        w, h, rgb = read_png(png)
        if (w, h) != (rw, rh):
            add(label, False, "the picture is %dx%d, the stored picture %dx%d" % (w, h, rw, rh))
            continue
        off, largest = near_difference(rgb, rrgb)
        add(label, largest <= near["levels"] and off <= near["pixels"], {"pixels_off": off, "largest": largest})


def gpu_line(log_lines):
    for line in log_lines:
        m = re.search(r"(?:gpu|adapter)[:=]\s*(.+)", line, re.IGNORECASE)
        if m:
            return m.group(1).strip()
    return "unknown"


def test_path_of(folder):
    """The test's own folder under the repository's tests/ ("engine/boot"), or None for a test that is not kept there (a
    tour is written into the run's folder). tools/gate/pictures.py files a test's approved pictures under it, whatever name
    the run gave its suite."""
    try:
        return pathlib.Path(folder).resolve().relative_to(TREE / "tests").as_posix()
    except ValueError:
        return None


def run_tests(args):
    target = pathlib.Path(args.target).resolve()
    if target.is_file() and target.name == "suite.json":
        suite = load_json(target)
        keys_known(suite, "suite", {"harness", "tests"})
        if suite.get("harness") != HARNESS or not isinstance(suite.get("tests"), list):
            raise SystemExit("suite.json: harness 1 and a list of tests")
        names = suite["tests"]
        if args.test:
            # Some of the suite's tests, in the suite's order: runners side by side each take their own.
            unknown = [t for t in args.test if t not in names]
            if unknown:
                raise SystemExit("--test %s: not in %s" % (unknown[0], target))
            names = [t for t in names if t in args.test]
        folders = [target.parent / t for t in names]
        suite_name = target.parent.name
    else:
        folders = [target]
        suite_name = target.name
    work = pathlib.Path(args.work or os.environ.get("LUMA_TEST_WORK", "")).resolve() if (args.work or os.environ.get("LUMA_TEST_WORK")) else None
    if work is None:
        raise SystemExit("give --work or LUMA_TEST_WORK")
    if not args.lock:
        raise SystemExit("give --lock or LUMA_TEST_LOCK")
    if not args.limit_scale >= 1:
        raise SystemExit("--limit-scale is at least 1")
    if getattr(args, "software_device", 0) and args.device:
        raise SystemExit("--software-device: a device runs on its own graphics chip; the option is for this computer's programs")
    lock = pathlib.Path(args.lock)
    if lock.exists():
        raise EnvRefused("run.lock held: " + lock.read_text(encoding="utf-8", errors="replace").strip())
    global CLASSES, GPU, HOST, EXES, HOST_SYSTEM, run_one
    device = None
    if args.device:
        # An Android device over adb (luma_test_android.py): this runner's tests, its platform's names, the start
        # moved to the device. The test app must be there with its game (luma_test_android.py prepare).
        import importlib.util
        android_runner = TREE / "tools" / "lumacore" / "luma_test_android.py"
        if not android_runner.is_file():
            raise EnvRefused("--device runs need luma_test_android.py, which this test kit does not have")
        spec = importlib.util.spec_from_file_location("luma_test_android", android_runner)
        android = importlib.util.module_from_spec(spec)
        spec.loader.exec_module(android)
        device = android.Device(args.device)
        if not device.answers():
            raise EnvRefused("%s does not answer adb" % args.device)
        if not device.installed():
            raise SystemExit("the test app %s is not on %s: luma_test_android.py prepare" % (android.PACKAGE, args.device))
        HOST = android.host_for(device.abi())
        EXES = HOST["exes"]
        HOST_SYSTEM = HOST["platform"].split("-")[0]
        this = sys.modules[__name__]
        run_one = lambda test, renderer, a, run_folder, previous: android.run_one(this, device, test, a, run_folder, previous)  # noqa: E731
        taken = android.device_lock(args.device_lock, args.who)
        if taken is not None:
            raise EnvRefused("the device's lock %s is held: %s" % (args.device_lock, taken))
    if args.gpu is not None and not re.fullmatch(r"[0-9a-f]{4}:[0-9a-f]{4}:[0-9a-f]{8}", args.gpu):
        raise SystemExit("--gpu: vendor:device:subsystem in lowercase hex, as the game's config.ini gpu (10de:2b85:89ef1043)")
    GPU = args.gpu
    types = described(pathlib.Path(args.bin).resolve(), "luma_types.json")
    CLASSES = class_names(types) if types is not None else None
    lock.write_text("%s %s luma-test %s\n" % (args.who, datetime.datetime.now().strftime("%Y-%m-%d %H:%M:%S"), suite_name), encoding="utf-8")
    all_pass = True
    passed = {}
    SUMMARY.clear()
    lost = None  # why the device went, once it has: the tests after it are not run
    try:
        for folder in folders:
            try:
                test = read_test(folder)
                # A renderer slower than the hardware the limits were set on (software Vulkan): every wall-clock limit
                # scaled alike; steps and their timeouts count frames and stay as written.
                test["limit"] = test["limit"] * args.limit_scale
                renderers = [args.renderer] if args.renderer else test["renderers"]
            except Exception as error:  # noqa: BLE001 - a test the runner cannot read is the tool's, whatever raised
                all_pass = False
                said = str(error) if isinstance(error, HarnessError) else "the runner raised %s: %s" % (type(error).__name__, error)
                report(work / "runs" / suite_name / folder.name / "-", folder.name, [], "-", "harness-error", said, [], args, {})
                continue
            for renderer in renderers:
                run_folder = work / "runs" / suite_name / test["name"] / renderer
                previous = None
                if lost is not None:
                    all_pass = False
                    report(run_folder, test["name"], test["proves"], renderer, "device-lost",
                           "not run: the device left before it (%s)" % lost, [], args, {})
                    continue
                if test["continue_from"] is not None:
                    previous = passed.get((test["continue_from"], renderer))
                verdict, reason, checks, facts, pictures, ran, again, lost = play_once(test, renderer, args, run_folder, previous)
                retried = None
                if again and lost is None:
                    # A fault of the tool's that one more play can clear (RETRIED): the test is played once more at once, its first
                    # folder kept beside it as <renderer>-first, and the result is the second play's, naming the first.
                    retried = {"verdict": verdict, "reason": reason, "folder": keep_first(run_folder)}
                    print("%-28s %-7s %-14s %s: played once more" % (test["name"], renderer, verdict, reason), flush=True)
                    verdict, reason, checks, facts, pictures, ran, _, lost = play_once(test, renderer, args, run_folder, previous)
                if verdict == "pass":
                    passed[(test["name"], renderer)] = run_folder
                else:
                    all_pass = False
                if verdict not in ("crashed",) and (run_folder / "bin").exists():
                    for p in (run_folder / "bin").iterdir():
                        if p.is_file() and (p.suffix in (".exe", ".dll", ".pdb", ".so", ".dylib") or p.name in EXES.values()
                                            or p.name == HOST["importer_exe"]):
                            held = remove_binary(p, test["limit"])
                            if held is not None:
                                print("harness: %s left in %s: held by %s" % (p.name, p.parent, held), flush=True)
                setup = {f["key"]: f["value"] for f in facts if f.get("key", "").startswith("setup.")}
                report(run_folder, test["name"], test["proves"], renderer, verdict, reason, checks, args,
                       {"setup": setup, "stalls": run_stalls(run_folder, ran.get("stood", ())), "frames": max([f.get("frame", -1) for f in facts] or [-1]),
                        "seconds": round(ran.get("seconds", 0.0), 2), "pictures": pictures,
                        "binaries": ran.get("frozen", {}), "exit": ran.get("code"), "starts": ran.get("starts"),
                        "warm": bool(ran.get("warm")),
                        "test_path": test_path_of(folder), "not_on_this_system": test["not_here"], "limit_seconds": test["limit"],
                        "limit_scale": args.limit_scale, "test_json": test["raw"], **({"retried": retried} if retried else {}),
                        **({"yielded_seconds": round(ran["yielded_seconds"], 1)} if ran.get("yielded_seconds") else {})})
        print(summary_line(SUMMARY), flush=True)
    finally:
        lock.unlink()
        if device is not None:
            android.release_lock(args.device_lock)
    return 0 if all_pass else 1


# The verdicts of a fault of the tool's that one more play can clear: a picture or report the game wrote at its exit that did not come
# back (output-missing), the tablet's exit record that never came (no-exit-record), and a run the runner could not set up or that
# it raised on while playing it (setup-failed, and harness-error from an exception of its own: an adb command that answered nothing,
# a read-back of the device's folder that came back empty). A malformed test, a game that cannot start, a test whose continue_from
# did not pass and a full drive are the same on every play and are not played again (HarnessError, NotRun, drive_full).
RETRIED = ("output-missing", "no-exit-record")


def play_once(test, renderer, args, run_folder, previous):
    """One play of a test: (verdict, reason, checks, facts, pictures, ran, again, lost). `again`: its verdict is a fault of the
    tool's that one more play can clear; `lost`: why the device went, when it did."""
    again, lost = False, None
    if test["continue_from"] is not None and previous is None:
        return ("setup-failed", "continue_from %s: that test did not pass earlier in this suite" % test["continue_from"], [], [], [], {},
                False, None)
    try:
        if test.get("systems") and HOST_SYSTEM not in test["systems"]:
            raise NotRun("the test runs on %s, not %s" % (", ".join(test["systems"]), HOST_SYSTEM))
        ran = run_one(test, renderer, args, run_folder, previous)
        ran["missing_outputs"] = settle_outputs(test, run_folder, ran)
        pictures = finish_pictures(run_folder)
        near_apart(test, renderer, run_folder)
        verdict, reason, checks, facts = evaluate(test, renderer, run_folder, ran)
        again = verdict in RETRIED
    except HarnessError as error:
        verdict, reason, checks, facts, pictures, ran = "harness-error", str(error), [], [], [], {}
    except SetupFailed as error:
        verdict, reason, checks, facts, pictures, ran = "setup-failed", str(error), [], [], [], {}
        again = True
    except (NotRun, EnvRefused) as error:
        verdict, reason, checks, facts, pictures, ran = "not-run", str(error), [], [], [], {}
    except DeviceLost as error:
        verdict, reason, checks, facts, pictures, ran = "device-lost", str(error), [], [], [], {}
        lost = str(error)
    except Exception as error:  # noqa: BLE001 - the runner's own fault for this test, said in its result
        if drive_full(error):
            verdict, reason = "not-run", "the drive is full: %s" % error
        else:
            verdict, reason = "harness-error", "the runner raised %s: %s" % (type(error).__name__, error)
            run_folder.mkdir(parents=True, exist_ok=True)
            (run_folder / "runner-error.txt").write_text(traceback.format_exc(), encoding="utf-8")
            again = True
        checks, facts, pictures, ran = [], [], [], {}
    return verdict, reason, checks, facts, pictures, ran, again, lost


def first_folder(run_folder):
    """Where the first play of a test played again is kept: beside its folder, as <renderer>-first (the gate reads only <renderer>)."""
    return run_folder.with_name(run_folder.name + "-first")


def keep_first(run_folder):
    """Moves the first play's folder aside (an older one there goes), so the second play starts in an empty folder. Returns the
    kept folder's name, or why it was not kept: a file still held there (Windows) leaves it in place, and the second play's own
    setup then says what holds it."""
    first = first_folder(run_folder)
    try:
        if first.exists():
            shutil.rmtree(first)
        if run_folder.exists():
            run_folder.rename(first)
        return first.name
    except OSError as error:
        return "not kept: %s" % error


def run_stalls(run_folder, stood=()):
    """The pauses of a run as the lines they are written as ("stall 30 s at frame 412"): each gap of more than STALL_SECONDS
    between two of the game's step lines in run.log. A pause is no failure; the run's summary counts them."""
    log = pathlib.Path(run_folder) / "run.log"
    try:
        lines = log.read_text(encoding="utf-8", errors="replace").splitlines()
    except OSError:
        return []
    return [stall_line(seconds, frame) for seconds, frame in stalls_in(lines, stood=stood)]


# What this run has reported so far, for the line it ends with: a count of results by kind, and "stalls" (report adds to it).
SUMMARY = {}


def summary_line(tally):
    """The line the runner ends with: how many results of each kind, and how many pauses the games made."""
    total = sum(tally.get(k, 0) for k in ("pass", "fail", "tool", "env"))
    kinds = ", ".join("%s %d" % (k, tally.get(k, 0)) for k in ("pass", "fail", "tool", "env"))
    return "summary: %d result%s (%s); stalls: %d" % (total, "" if total == 1 else "s", kinds, tally.get("stalls", 0))


class SetupFailed(Exception):
    pass


class DeviceLost(Exception):
    """The device the run was on stopped answering (luma_test_android.py): verdict `device-lost` for the test, and the
    suite's other tests are not run. Not a verdict on the game."""


class NotRun(Exception):
    """The test cannot run here (its disc's game is not given): verdict `not-run`, which is not a pass."""


def os_line():
    """The system the run was on, for result.json. Not platform.platform(): on Windows it asks WMI for the processor,
    which times out on a loaded machine, and Python then raises (KeyError) before result.json is written (P-326)."""
    if sys.platform == "win32":
        v = sys.getwindowsversion()
        return "Windows-%d.%d.%d" % (v.major, v.minor, v.build)
    u = platform.uname()
    return "-".join(x for x in (u.system, u.release, u.version) if x)


def report(run_folder, name, proves, renderer, verdict, reason, checks, args, extra):
    run_folder.mkdir(parents=True, exist_ok=True)
    log_lines = (run_folder / "run.log").read_text(encoding="utf-8", errors="replace").splitlines() if (run_folder / "run.log").exists() else []
    result = {"harness": HARNESS, "runner": RUNNER_VERSION, "test": name, "proves": proves, "renderer": renderer,
              "platform": HOST["platform"], "os": os_line(), "gpu": gpu_line(log_lines),
              "driver": next((l.split("=", 1)[1].strip() for l in log_lines if l.startswith("[gpu] driver=")), ""),
              "commit": args.commit, "module": args.module, "verdict": verdict, "kind": kind_of(verdict), "reason": reason,
              "checks": checks}
    test_json = extra.pop("test_json", None)
    result.update(extra)
    # Every result has the same fields; a test refused before it ran has them empty.
    for key, empty in (("setup", {}), ("frames", None), ("seconds", None), ("pictures", []), ("stalls", [])):
        result.setdefault(key, empty)
    (run_folder / "result.json").write_text(json.dumps(result, indent=2, ensure_ascii=False) + "\n", encoding="utf-8")
    if test_json is not None:
        (run_folder / "test.json").write_text(json.dumps({"runner": RUNNER_VERSION, "test": test_json}, indent=2, ensure_ascii=False) + "\n",
                                              encoding="utf-8")
    print("%-28s %-7s %-14s %s" % (name, renderer, verdict, reason))
    for line in result.get("stalls", []):
        print("%-28s %-7s %s" % ("", "", line))
    SUMMARY[result["kind"]] = SUMMARY.get(result["kind"], 0) + 1
    SUMMARY["stalls"] = SUMMARY.get("stalls", 0) + len(result.get("stalls", []))


def write_refs(args):
    if not args.looked:
        raise SystemExit("refs writes references only after you have looked at the pictures: add --looked")
    test = read_test(args.target)
    run_folder = pathlib.Path(args.run).resolve()
    result = run_folder / "result.json"
    platform = json.loads(result.read_text(encoding="utf-8")).get("platform", "") if result.is_file() else ""
    written = set()
    likes = {ref_path(test["folder"], c["ref"], run_folder.name, platform) for c in test["expect"] if c["kind"] == "like"}
    for c in test["expect"]:
        if c["kind"] == "unlike":
            target = ref_path(test["folder"], c["ref"], run_folder.name, platform)
            # The picture of an "unlike" check must differ from its reference: written from it, the check could never pass.
            # The reference is another check's or test's picture, or an earlier build's.
            if target not in likes:
                print("left out: %s is what %s must not look like; copy it from where that picture is right" % (target, c["picture"]))
            continue
        if c["kind"] in ("like", "unlike"):
            # A reference is the picture of the first check that names it; a later check may hold another picture
            # against it (after against before), and must not overwrite it with that picture.
            target = ref_path(test["folder"], c["ref"], run_folder.name, platform)
            if target in written:
                continue
            written.add(target)
            source = run_folder / "pictures" / (c["picture"] + ".png")
            if not source.is_file():
                raise SystemExit("the run kept no picture %s" % c["picture"])
            target.parent.mkdir(parents=True, exist_ok=True)
            shutil.copyfile(source, target)
            print("%s -> %s (sha256 %s)" % (source, target, sha256(target)[:16]))
    return 0


def main():
    # A self-test that starts this tool as a child process runs it under the live-state guard (tools/gate/selftest_guard.py).
    selftest_guard = gate_module("selftest_guard")
    if selftest_guard is not None:
        selftest_guard.install_if_asked()
    # Names and reasons may be any language (a Japanese object name): the console or the file the output goes
    # to takes them as UTF-8, whatever the system's code page.
    for stream in (sys.stdout, sys.stderr):
        stream.reconfigure(encoding="utf-8", errors="backslashreplace")
    parser = argparse.ArgumentParser(description="The proof harness's runner.")
    sub = parser.add_subparsers(dest="command", required=True)
    run = sub.add_parser("run")
    run.add_argument("target")
    run.add_argument("--bin", required=True)
    run.add_argument("--pak", help="the game.pak each run starts (default: the one the bin folder's pak.path names)")
    run.add_argument("--pak-for", action="append", metavar="DISC=PAK",
                     help="the game.pak of another disc, for the tests whose \"disc\" it is (or LUMA_TEST_PAKS)")
    run.add_argument("--renderer")
    run.add_argument("--device", help="an Android device's adb serial: the tests run there, in the test app "
                     "(luma_test_android.py); --bin is build_apk.ps1's test-bin-<ABI>")
    run.add_argument("--device-lock", default=os.environ.get("LUMA_TEST_DEVICE_LOCK"),
                     help="with --device: a lock folder taken for the whole run (made at once or not at all)")
    run.add_argument("--work")
    run.add_argument("--who", default="?")
    run.add_argument("--module", default="hooks", choices=("hooks", "plain"))
    run.add_argument("--commit", default="unknown")
    run.add_argument("--extension", help="the test extension (default: the bin folder's); LumaLink gives its test kit's")
    run.add_argument("--half", help="the game half, a built luma_test.c (default: the bin folder's luma-test library)")
    run.add_argument("--program-name", choices=("NebulaTest.exe",), help="the Direct3D 12 program's name in the run's folder on "
                     "Windows. NVIDIA's shader store for a program called Nebula.exe is one file for every build that ever ran here; at its "
                     "limit of 4 GiB each start takes 1 to 4 s longer. For functional tests; not for speed measures or tests of the name")
    run.add_argument("--warm", help="on a device: the folder runs keep their pipeline library in and start with; on a computer: a folder copied into each run's app data first (a pipeline library an earlier start "
                     "of these bins wrote); a test with \"fresh\": true starts without it")
    run.add_argument("--diagnostics", default=os.environ.get("LUMA_TEST_DIAGNOSTICS"),
                     help="the game's --diagnostics for every run (or LUMA_TEST_DIAGNOSTICS), e.g. ring-stress")
    run.add_argument("--gpu-validation", type=int, choices=(0, 1), default=int(os.environ.get("LUMA_TEST_GPU_VALIDATION") or 0),
                     help="1: every game starts with --gpu-validation 1, the graphics API's debug layer (or LUMA_TEST_GPU_VALIDATION); "
                          "the run is much slower, so give --limit-scale too")
    run.add_argument("--software-device", type=int, choices=(0, 1), default=int(os.environ.get("LUMA_TEST_SOFTWARE_DEVICE") or 0),
                     help="1: every game starts with --software-device 1, on Microsoft's software graphics device and no graphics "
                          "card (or LUMA_TEST_SOFTWARE_DEVICE); the run is much slower, so give --limit-scale too; not with --device")
    run.add_argument("--gpu", default=os.environ.get("LUMA_TEST_GPU") or None,
                     help="the GPU every run starts on (or LUMA_TEST_GPU): vendor:device:subsystem in lowercase hex, as "
                          "Nebula Settings writes config.ini gpu; result.json's gpu names the adapter the game used")
    run.add_argument("--test", action="append", default=[],
                     help="with a suite.json: only this test of it (repeat for several; they run in the suite's order)")
    run.add_argument("--lock", default=os.environ.get("LUMA_TEST_LOCK"),
                     help="the run lock file (or LUMA_TEST_LOCK); the runner refuses to start while it exists")
    run.add_argument("--yield-lock", default="",
                     help="Windows: while this lock folder is held (the measurement lock), no game is started and a running one is "
                          "suspended until it is free; the time is not the run's (tools/gate/yielding.py)")
    run.add_argument("--limit-scale", type=float, default=float(os.environ.get("LUMA_TEST_LIMIT_SCALE") or 1),
                     help="every test's limit_seconds times this (or LUMA_TEST_LIMIT_SCALE), at least 1: a renderer "
                          "slower than the hardware the limits were set for; result.json says the limit used")
    refs = sub.add_parser("refs")
    refs.add_argument("target")
    refs.add_argument("--run", required=True)
    refs.add_argument("--looked", action="store_true")
    args = parser.parse_args()
    if args.command == "run" and args.yield_lock and platform.system() == "Windows" and gate_module("yielding") is None:
        print("luma_test.py: env: --yield-lock needs tools/gate/yielding.py, which this test kit does not have", file=sys.stderr)
        return ENV_EXIT
    if args.command == "run":
        if not args.device and not os.environ.get("NEBULA_SELF_TEST"):
            # Started by hand while a speed measure runs: wait for it (at most 15 minutes; the gate, a landing and the measure
            # itself set NEBULA_NO_MEASURE_WAIT). A run on the tablet needs no quiet PC.
            measure_wait = gate_module("measure_wait")
            if measure_wait is not None and measure_wait.wait(minutes=None if os.environ.get("NEBULA_MEASURE_WAIT_MINUTES") else measure_wait.AGENT_MINUTES) == "went on":
                # Never a game beside a running measure: it spoils the figures the landing judges (AGENT.md section 9).
                print("luma_test.py: env: the speed measure still runs after %g minutes: nothing is started; run the command again when "
                      "it has ended" % measure_wait.AGENT_MINUTES, file=sys.stderr)
                return ENV_EXIT
        try:
            return run_tests(args)
        except EnvRefused as error:
            print("luma_test.py: env: %s" % error, file=sys.stderr)
            return ENV_EXIT
    return write_refs(args)


if __name__ == "__main__":
    # Silent and unseen while the background mode is on (tools/fleet/background.py).
    started_again = gate_module("background").again() if sys.argv[1:2] == ["run"] and gate_module("background") is not None else None
    sys.exit(main() if started_again is None else started_again)
