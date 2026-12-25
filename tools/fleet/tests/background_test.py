#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""background_test.py: the silent mode of test runs. The planted window lies far outside every screen and the planted sound is one step of 16
bits, so nobody sees or hears this test either. No game, no graphics card."""
import json
import os
import pathlib
import subprocess
import sys
import tempfile
import textwrap
import time
import unittest

FLEET = pathlib.Path(__file__).resolve().parents[1]
sys.path.insert(0, str(FLEET))
import background  # noqa: E402
import winproc  # noqa: E402

PY = [sys.executable, "-X", "utf8"]
HEAD = "import ctypes,os,sys,time\nsys.path.insert(0,%r)\nimport background\nfrom ctypes import wintypes as wt\nu=ctypes.WinDLL('user32')\n" % str(FLEET)
WINDOW = HEAD + textwrap.dedent("""
    if %r:
        u.OpenDesktopW.restype = wt.HANDLE
        assert u.SetThreadDesktop(wt.HANDLE(u.OpenDesktopW('Default', 0, False, 0x10000000)))
    u.CreateWindowExW.restype = wt.HWND
    w = u.CreateWindowExW(0x08000080, 'Static', 'planted', 0x80000000, -31000, -31000, 1, 1, None, None, None, None)
    u.ShowWindow(wt.HWND(w), 4)
    print('shown', bool(u.IsWindowVisible(wt.HWND(w))), flush=True)
    time.sleep(%g)
    """)
SOUND = HEAD + textwrap.dedent("""
    import io, struct, wave, winsound
    out = io.BytesIO()
    with wave.open(out, 'wb') as w:
        w.setnchannels(1); w.setsampwidth(2); w.setframerate(48000)
        w.writeframes(struct.pack('<48000h', *(%d if n // 40 %% 2 else 0 for n in range(48000))) * 2)
    winsound.PlaySound(out.getvalue(), winsound.SND_MEMORY)
    print('played', flush=True)
    """)


def foreground():
    return background.api()[0].GetForegroundWindow()


@unittest.skipUnless(os.name == "nt", "a desktop of its own is made on Windows only")
class Background(unittest.TestCase):
    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="background-test-", ignore_cleanup_errors=True)
        self.addCleanup(folder.cleanup)
        self.root = pathlib.Path(folder.name)
        self.env = {**{k: v for k, v in os.environ.items() if k != "NEBULA_BACKGROUND"}, "NEBULA_BACKGROUND_SWITCH": str(self.root / "background.on"),
                    "NEBULA_FLEET_TEST_ROOT": str(self.root), "NEBULA_SELF_TEST": "1"}
        self.env.pop("NEBULA_FLEET_RESOURCES", None)

    def play(self, code, *command):
        path = self.root / "job.py"
        path.write_text(code, encoding="utf-8")
        before = foreground()
        r = subprocess.run([*PY, "-I", str(FLEET / "background.py"), "run", "--", *(command or PY), str(path)], env=self.env, capture_output=True, text=True, timeout=60)
        return r.returncode, r.stdout, r.stderr, foreground() == before

    def test_a_window_of_the_run_is_not_on_the_players_desktop(self):
        code, said, _, kept = self.play(WINDOW % (False, 1.0))
        self.assertEqual((code, said.split()), (0, ["shown", "True"]))

    def test_a_window_that_gets_there_ends_the_run(self):
        began = time.monotonic()
        code, said, why, _ = self.play(WINDOW % (True, 30))
        self.assertEqual((code, said.split()), (background.SEEN, ["shown", "True"]))
        self.assertIn("planted", why)
        self.assertLess(time.monotonic() - began, 15)

    def test_a_sound_ends_the_run_and_silence_does_not(self):
        try:
            background.Sound()
        except OSError:
            self.skipTest("no sound on this PC")
        code, said, why, _ = self.play(SOUND % 1)
        if "played" in said:
            self.skipTest("no sound device to play on")
        self.assertEqual(code, background.SEEN, why)
        self.assertIn("sound from", why)
        self.assertEqual(self.play(SOUND % 0)[:2], (0, "played\n"))

    def test_a_watcher_that_fails_ends_the_run(self):
        was, background.windows_on_screen = background.windows_on_screen, lambda pids: 1 / 0
        said, kept = [], {k: os.environ.get(k) for k in background.variables()}
        try:
            self.assertEqual(background.run([sys.executable, "-c", "import time;time.sleep(30)"], say=said.append), background.SEEN)
        finally:
            background.windows_on_screen = was
            for k, v in kept.items():
                os.environ.pop(k) if v is None else os.environ.update({k: v})
        self.assertIn("the watcher failed", said[0])

    def test_exit_codes_output_and_children_come_through(self):
        code, said, _, _ = self.play(HEAD + "import subprocess\nprint(background.desktop_name(), os.environ['NEBULA_BACKGROUND'], os.environ['GALAXY_AUDIO_WAV_DUMP_ONLY'], flush=True)\n"
                                     "subprocess.run([sys.executable,'-c',\"import sys;sys.path.insert(0,%r);import background;print(background.desktop_name(),flush=True)\"])\nsys.exit(41)" % FLEET.as_posix())
        self.assertEqual((code, said.split()), (41, ["NebulaTests", "1", "1", "NebulaTests"]))

    def test_a_crash_shows_nothing_and_keeps_its_number(self):
        self.assertEqual(self.play("import ctypes\nk=ctypes.windll.kernel32;k.TerminateProcess(ctypes.c_void_p(-1), 0xC0000005)")[0], 0xC0000005)

    def test_a_window_of_one_whose_parent_has_ended(self):
        (self.root / "late.py").write_text("import time\ntime.sleep(0.6)\n" + WINDOW % (True, 20), encoding="utf-8")
        code, _, why, _ = self.play("import subprocess,sys\nsubprocess.Popen([sys.executable, %r])" % str(self.root / "late.py"))
        self.assertEqual(code, background.SEEN, why)
        self.assertIn("planted", why)

    def test_what_is_left_behind_is_ended_and_no_success(self):
        settle, background.SETTLE, said = background.SETTLE, 0.5, []
        try:
            code = background.run([sys.executable, "-c", "import subprocess,sys;subprocess.Popen([sys.executable,'-c','import time;time.sleep(60)'])"], say=said.append)
        finally:
            background.SETTLE = settle
            for name in background.variables():
                os.environ.pop(name, None)
        self.assertEqual(code, background.LEFT)
        self.assertIn("left behind", said[-1])

    def test_sound_that_cannot_be_looked_at_ends_the_run(self):
        class Deaf:
            def __init__(self):
                raise OSError("refused")
        was, background.Sound = (background.Sound, background.sound_devices), Deaf
        said = []
        try:
            background.sound_devices = lambda: 1
            self.assertEqual(background.run([sys.executable, "-c", "import time;time.sleep(20)"], say=said.append), background.SEEN)
            background.sound_devices = lambda: 0
            self.assertEqual(background.run([sys.executable, "-c", "import time;time.sleep(1)"], say=said.append), 0)
        finally:
            background.Sound, background.sound_devices = was
            for name in background.variables():
                os.environ.pop(name, None)
        self.assertIn("cannot be read", said[0])

    def test_no_variable_leaves_the_mode_while_the_switch_is_there(self):
        was, background.SWITCH = background.SWITCH, self.root / "background.on"
        try:
            self.assertFalse(background.on({}))
            background.SWITCH.write_text("{}")
            self.assertTrue(background.on({"NEBULA_BACKGROUND": "0"}))
        finally:
            background.SWITCH = was

    def test_a_game_without_the_extension_is_silent_and_hidden(self):
        kept, put = {k: os.environ.get(k) for k in ("NEBULA_BACKGROUND",)}, background.direct
        show = "import ctypes,sys\nclass S(ctypes.Structure): _fields_=[('cb',ctypes.c_uint32),('p',ctypes.c_void_p*3),('n',ctypes.c_uint32*8),('show',ctypes.c_uint16),('x',ctypes.c_uint16),('q',ctypes.c_void_p*4)]\n" \
               "s=S();ctypes.windll.kernel32.GetStartupInfoW(ctypes.byref(s));print(s.n[7]&1,s.show,sys.argv[1:])"
        background.direct = lambda env=None: ["--extension", "quiet"]
        os.environ["NEBULA_BACKGROUND"] = "1"
        try:
            said = background.game([sys.executable, "-c", show, "--pak"], stdout=subprocess.PIPE, text=True).communicate(timeout=30)[0]
        finally:
            background.direct = put
            for k, v in kept.items():
                os.environ.pop(k) if v is None else os.environ.update({k: v})
        self.assertEqual(said.strip(), "1 0 ['--pak', '--extension', 'quiet']")

    def test_the_switch_reaches_every_run_of_the_dispatcher(self):
        job = [*PY, "-I", str(FLEET / "fleet.py"), "run", "--agent", "9", "--resources", "gpu", "--task-id", "t", "--", *PY, "-c", HEAD + "print(background.desktop_name())"]
        for state, want in (("off", "Default"), ("on", "NebulaTests"), ("off", "Default")):
            subprocess.run([*PY, "-I", str(FLEET / "background.py"), state, "--why", "test"], env=self.env, check=True, capture_output=True)
            r = subprocess.run(job, env=self.env, capture_output=True, text=True, timeout=60)
            self.assertEqual((r.returncode, r.stdout.strip()), (0, want), r.stderr)

    def test_a_run_inside_the_mode_is_not_wrapped_again(self):
        code, said, _, _ = self.play(HEAD + "print(background.wrap(['x']))")
        self.assertEqual((code, said.strip()), (0, "['x']"))

    def test_what_would_be_heard_is_refused_before_it_starts(self):
        on, off = {"NEBULA_BACKGROUND": "1"}, {"NEBULA_SELF_TEST": "1"}
        was, background.SWITCH = background.SWITCH, self.root / "no-switch.on"
        self.addCleanup(setattr, background, "SWITCH", was)
        old = self.root / "wave7_perf_matrix.py"
        old.write_text("subprocess.Popen(game)")
        for command in (["python", str(old)], ["C:/x/Nebula.exe", "--pak", "p"], ["C:/x/LumaLink.exe", "run", "m"], ["lumalink", "run"]):
            self.assertTrue(background.loud(command, on), command)
            self.assertEqual(background.loud(command, off), "")
        for command in (["python", str(FLEET.parent / "verify" / "v2_judges" / "run_overhaul_gpu_verify.py")], ["Nebula.exe", "--extension", "x.dll"], ["python", "luma_test.py", "run", "tests/lumalink"], ["lumalink", "check"]):
            self.assertEqual(background.loud(command, on), "", command)
        for text in ("D:\\x\\Nebula.exe --pak a", 'cd D:/x && "D:/a b/NebulaVk.exe"', "start nebulad11.exe"):
            self.assertTrue(background.loud(["cmd.exe", "/d", "/c", text], on), text)
        for text in ("dir D:\\x\\Nebula.exe.txt", "echo built Nebula.exe", "Nebula.exe --extension quiet.dll"):
            self.assertEqual(background.loud(["cmd.exe", "/d", "/c", text], on), "", text)
        background.SWITCH.write_text("{}")                             # the PC's switch, seen by a shell that still holds the variable
        self.assertTrue(background.loud(["Nebula.exe"], off))

    def test_a_desktop_that_cannot_be_looked_at_ends_the_run(self):
        was = background.windows_on_screen

        def blind(pids):
            raise OSError("the player's desktop cannot be looked at")
        said = []
        background.windows_on_screen = blind
        try:
            self.assertEqual(background.run([*PY, "-c", "import time; time.sleep(20)"], every=0.02, say=said.append), background.SEEN)
        finally:
            background.windows_on_screen = was
            for name in background.variables():
                os.environ.pop(name, None)
        self.assertIn("cannot be looked at", said[0])

    def test_a_silent_start_that_cannot_be_had_is_refused(self):
        self.assertEqual(background.direct({"NEBULA_SELF_TEST": "1"}), [])
        was, background.QUIET = background.QUIET, "not-there.dll"
        try:
            self.assertRaises(FileNotFoundError, background.direct, {"NEBULA_BACKGROUND": "1"})
        finally:
            background.QUIET = was


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])      # the gate gives every self-test --work
