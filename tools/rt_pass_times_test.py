"""rt_pass_times.py's own checks, run by ctest (galaxy_rt_pass_times_tests): it reads the line rt_walk.cpp writes (the
same text galaxy_rt_walk_tests holds rt_pass_times_line to), weights each line by its frames, puts 1440p and 4K side
by side, and refuses a log with no line, a line it cannot read, and a walk over the budget."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import rt_pass_times as tool  # noqa: E402

# rt_walk_tests.cpp the_schedule_keeps_every_need_and_batches_levels: rt_pass_times_line's exact text.
WALK_LINE = "2560x1440 parts 0xFFF, mean of 3 frames: walk 3.000 ms (20 passes in 9 levels); primary-vis 0.200"


def log(*lines: str) -> str:
    return "\n".join(["[host] start", *(f"[rt] pass times {line}" for line in lines), "[host] quit"]) + "\n"


class PassTimes(unittest.TestCase):
    def run_tool(self, texts, *extra):
        with tempfile.TemporaryDirectory() as folder:
            paths = []
            for index, text in enumerate(texts):
                path = pathlib.Path(folder) / f"run{index}.log"
                path.write_text(text, encoding="utf-8")
                paths.append(str(path))
            out, err = io.StringIO(), io.StringIO()
            with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
                code = tool.main(paths + list(extra))
            return code, out.getvalue(), err.getvalue()

    def test_reads_the_walks_own_line(self):
        found = tool.parse(log(WALK_LINE))
        self.assertEqual(found, [(2560, 1440, 0xFFF, 3, 3.0, 20, 9, [("primary-vis", 0.2)])])

    def test_weights_by_frames_and_puts_sizes_side_by_side(self):
        a = "2560x1440 parts 0xFFF, mean of 300 frames: walk 4.000 ms (30 passes in 12 levels); sun 1.000 sun-blur-last 0.500"
        b = "2560x1440 parts 0xFFF, mean of 100 frames: walk 8.000 ms (30 passes in 12 levels); sun 2.000 sun-blur-last 0.500"
        k = "3840x2160 parts 0xFFF, mean of 300 frames: walk 9.000 ms (30 passes in 12 levels); sun 2.250 indirect-space-4 1.000"
        code, out, _ = self.run_tool([log(a, b), log(k)], "--markdown", "--skip", "0")
        self.assertEqual(code, 0)
        rows = {line.split("|")[1].strip(): [c.strip() for c in line.split("|")[2:-1]] for line in out.splitlines()[2:]}
        self.assertIn("1440p 2560x1440 0xFFF", out.splitlines()[0])
        self.assertLess(out.splitlines()[0].index("1440p"), out.splitlines()[0].index("4K"))
        self.assertEqual(rows["walk"], ["5.000", "9.000"])  # (4 x 300 + 8 x 100) / 400
        self.assertEqual(rows["sun"], ["1.250 (25%)", "2.250 (25%)"])
        self.assertEqual(rows["indirect-space-4"][0], "-")
        self.assertEqual(rows["frames"], ["400", "300"])

    def test_refuses_a_log_without_the_line(self):
        code, _, err = self.run_tool([log()])
        self.assertEqual(code, 2)
        self.assertIn("rt-pass-times", err)
        self.assertEqual(self.run_tool([log(WALK_LINE)])[0], 2)  # its one line is the warm-up the default skips

    def test_skips_each_sizes_first_lines(self):
        first = "2560x1440 parts 0xFFF, mean of 300 frames: walk 40.000 ms (30 passes in 12 levels); sun 30.000"
        then = "2560x1440 parts 0xFFF, mean of 300 frames: walk 4.000 ms (30 passes in 12 levels); sun 1.000"
        k = "3840x2160 parts 0xFFF, mean of 300 frames: walk 90.000 ms (30 passes in 12 levels); sun 80.000"
        columns = tool.gather([log(first, k, then, k.replace("90.000", "9.000"))], skip=1)
        self.assertEqual([(c.height, c.walk_ms, c.mean("sun")) for c in columns], [(1440, 4.0, 1.0), (2160, 9.0, 80.0)])

    def test_refuses_a_line_it_cannot_read(self):
        with self.assertRaises(ValueError):
            tool.parse(log(WALK_LINE + " ??? 1.0"))

    def test_refuses_a_walk_over_the_budget(self):
        line = "3840x2160 parts 0xFFF, mean of 300 frames: walk 9.000 ms (30 passes in 12 levels); sun 2.250"
        self.assertEqual(self.run_tool([log(line)], "--skip", "0", "--budget-ms", "10")[0], 0)
        code, _, err = self.run_tool([log(line)], "--skip", "0", "--budget-ms", "8.3")
        self.assertEqual(code, 1)
        self.assertIn("over the budget", err)


if __name__ == "__main__":
    unittest.main()
