"""every_call_test.py: the mod that calls every function of every service is the one tools/lumacore/every_call.py writes
from the headers now, so a function a header gained is called with odd values from that day.

    python -X utf8 -I tools/gate/tests/every_call_test.py

A second case takes a function out of a copy of a header and expects another source. No game, no build, no network."""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

ROOT = pathlib.Path(__file__).resolve().parents[3]
TOOL = ROOT / "tools/lumacore/every_call.py"
SOURCE = ROOT / "tests/mods/services/mods/every-call/source/every_call.c"


class EveryCallTest(unittest.TestCase):
    def setUp(self):
        self.folder = pathlib.Path(tempfile.mkdtemp(prefix="every-call-"))
        self.addCleanup(shutil.rmtree, self.folder, True)

    def written(self, headers):
        out = self.folder / "out.c"
        run = subprocess.run([sys.executable, "-X", "utf8", "-I", str(TOOL), str(headers), str(out)], capture_output=True, text=True)
        self.assertEqual(run.returncode, 0, run.stderr)
        return out.read_text(encoding="utf-8")

    def test_the_mod_is_the_one_the_headers_give(self):
        self.assertEqual(self.written(ROOT / "native/include"), SOURCE.read_text(encoding="utf-8"),
                         "write it again: python tools/lumacore/every_call.py native/include %s" % SOURCE.relative_to(ROOT).as_posix())

    def test_a_changed_header_gives_another_mod(self):
        headers = self.folder / "include"
        shutil.copytree(ROOT / "native/include", headers)
        header = headers / "luma_presence.h"
        text = header.read_text(encoding="utf-8")
        self.assertIn("(*clear)(const LumaMod* mod)", text)
        header.write_text(text.replace("(*clear)(const LumaMod* mod)", "(*cleared)(const LumaMod* mod)"), encoding="utf-8")
        self.assertNotEqual(self.written(headers), SOURCE.read_text(encoding="utf-8"))


if __name__ == "__main__":
    if "--work" in sys.argv:        # the gate gives every self-test a folder; this one writes in a temporary one
        at = sys.argv.index("--work")
        del sys.argv[at:at + 2]
    unittest.main()
