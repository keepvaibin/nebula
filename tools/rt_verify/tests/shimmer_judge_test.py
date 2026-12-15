"""shimmer_judge_test.py: the consecutive-frame shimmer judge passes a renderer as steady as its reference and refuses
each planted fault (noise new each frame, a flickering patch, a black frame, a camera that never moved), and what it
cannot judge (too few frames, a missing reference place, two sizes) is never a pass.

    python -X utf8 -I tools/rt_verify/tests/shimmer_judge_test.py      (pytest collects it too)
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import shimmer_judge  # noqa: E402


class ShimmerJudge(unittest.TestCase):
    def test_planted_faults_refused(self):
        self.assertEqual(shimmer_judge.self_test(), 0)

    def test_places_line_up(self):
        # Each moving frame's place has a reference, with one either side for the lag search.
        places = shimmer_judge.reference_places()
        for p in shimmer_judge.moving_places():
            self.assertIn(p - 1, places)
            self.assertIn(p, places)
            self.assertIn(p + 1, places)

    def test_turn_is_exact(self):
        cam = shimmer_judge.TARGETS[0].camera
        a = cam.turned(shimmer_judge.TURN * 3)
        b = cam.turned(shimmer_judge.TURN).turned(shimmer_judge.TURN * 2)
        for x, y in zip(a.eye, b.eye):
            self.assertAlmostEqual(x, y, places=6)


if __name__ == "__main__":
    unittest.main()
