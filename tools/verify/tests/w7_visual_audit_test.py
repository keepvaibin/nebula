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
        self.assertEqual(sum(n.startswith("scene-") for n in names), 16)
        for shape in ("4x3", "3x2", "16x10", "16x9", "21x9", "32x9"):
            self.assertIn(f"file-select-{shape}", names)
        for n in ("mario-traced", "mario-original", "seq-twinkle", "seq-fall", "seq-first-person-egg-21x9", "seq-first-person-egg-32x9"):
            self.assertIn(n, names)


if __name__ == "__main__":
    unittest.main()
