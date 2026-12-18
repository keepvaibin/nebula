"""wave7_perf_matrix_test.py: the matrix reader passes a clean benchmark result and flags each planted fault (a limiter
not the card, untimed card time, hidden render-thread time, a clipped picture, an empty stage, an aborted or missing
result, a lost card in the log), never runs without our lock, and compares two matrices right.

    python -X utf8 -I tools/measure/tests/wave7_perf_matrix_test.py      (pytest collects it too)
"""
import pathlib
import sys
import unittest

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import wave7_perf_matrix as matrix  # noqa: E402


class PerfMatrix(unittest.TestCase):
    def test_planted_faults_flagged(self):
        self.assertEqual(matrix.self_test(), 0)

    def test_matrix_shape(self):
        keys = [c.key for c in matrix.CONFIGS]
        for preset in ("low", "medium", "high", "ultra"):
            self.assertIn(f"4k-native-{preset}", keys)
        # the fifth preset by rt_preset's own name (2.0.0's key never names it)
        self.assertIn("GALAXY_RT_PRESET=path_traced", matrix.BY_KEY["4k-native-path-traced"].settings)
        self.assertEqual(matrix.preset_asked(matrix.BY_KEY["4k-native-path-traced"]), "path_traced")
        for key in ("4k-dlss-quality", "4k-dlss-performance", "1440p-native-high", "1080p-native-high", "4k-enhanced-rt-off"):
            self.assertIn(key, keys)
        for c in matrix.CONFIGS:
            self.assertIn("GALAXY_FRAME_GENERATION=0", matrix._ALWAYS)
            if "native" in c.key:
                self.assertIn("GALAXY_UPSCALER=off", c.settings)

    def test_north_star(self):
        self.assertAlmostEqual(matrix.NORTH_STAR_MS, 4.1667, places=3)


if __name__ == "__main__":
    unittest.main(argv=sys.argv[:1])        # the gate gives every self-test its work folder; this one writes nothing
