"""w7_visual_audit_test.py: every run of the 16-gate audit is a test the harness's runner reads, within this desktop's
lines; an audit without pictures passes nothing; the Star Bits' twinkle rate fails at 15 a second and passes at 2.

    python -X utf8 -I tools/verify/tests/w7_visual_audit_test.py      (pytest collects it too)
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import w7_visual_audit  # noqa: E402


class VisualAudit(unittest.TestCase):
    def test_self_test(self):
        self.assertEqual(w7_visual_audit.self_test(), 0)

    def test_every_gate_has_a_run(self):
        names = [n for n, _ in w7_visual_audit.runs()]
        traced = [n for n in names if n.startswith("scene-") and not n.endswith("-original")]
        self.assertEqual(len(traced), 16)
        for n in traced:
            self.assertIn(f"{n}-original", names)
        tests = dict(w7_visual_audit.runs())
        for shape in ("4x3", "3x2", "16x10", "16x9", "21x9", "32x9"):
            self.assertIn(f"file-select-{shape}", names)
            steps = tests[f"file-select-{shape}"]["steps"]
            press = min(s["at"] for s in steps if s.get("key") == "enter")
            files = next(s["at"] for s in steps if s.get("picture") == "files")
            self.assertLess(press, files, "the file select's pictures are taken after the press past its title page")
        for n in ("mario-traced", "mario-original", "seq-twinkle", "seq-fall", "seq-first-person-egg-21x9", "seq-first-person-egg-32x9"):
            self.assertIn(n, names)


if __name__ == "__main__":
    unittest.main()
