"""visual_loop_test.py: the game starts of visual_loop.py are watched while the background mode is on, and its own planted
faults are refused.

    python -X utf8 -I tools/rt_verify/tests/visual_loop_test.py      (pytest collects it too)
"""
import pathlib
import runpy
import sys
import types
import unittest

TOOL = pathlib.Path(__file__).resolve().parents[1] / "visual_loop.py"


class Watched(unittest.TestCase):
    def started(self, *command):
        """The exit code of the command line, with a background module that answers 77 for "started again in the mode"."""
        kept, path, mode = sys.argv, list(sys.path), sys.modules.get("background")
        sys.modules["background"] = types.SimpleNamespace(again=lambda: 77)
        sys.argv = [str(TOOL), *command]
        try:
            with self.assertRaises(SystemExit) as end:
                runpy.run_path(str(TOOL), run_name="__main__")
            return end.exception.code
        finally:
            sys.argv, sys.path[:] = kept, path
            sys.modules.pop("background")
            if mode is not None:
                sys.modules["background"] = mode

    def test_every_command_that_plays_the_game_is_started_in_the_mode(self):
        self.assertEqual(self.started("candidate"), 77)
        self.assertEqual(self.started("reference"), 77)

    def test_a_command_that_plays_nothing_is_not(self):
        self.assertNotEqual(self.started("--help"), 77)


if __name__ == "__main__":
    unittest.main()
