"""fuzz_keep_test.py: tools/fuzz/fuzz.py finds a planted fault, keeps it, replays it the next night and keeps its corpus (D-47).

In a copy of fuzz.py in a folder of its own, a reader with a planted crash (an input that begins "NEB!" ends the process) is
fuzzed with --keep, three nights in a row:
  1. the crash is found: the run fails, the input is kept in tests/fuzz/<name>/ and the corpus the run grew is kept;
  2. the next run fails again at once, replaying the kept input, with no new search;
  3. the reader mended, the run passes from the kept corpus and the kept input, and leaves the corpus merged, not empty.
A machine without clang++ and libFuzzer skips it (fuzz.py's own build is what it tests).
"""
import os
import pathlib
import re
import shutil
import subprocess
import sys
import tempfile
import unittest

TREE = pathlib.Path(__file__).resolve().parents[3]
FUZZ = TREE / "tools" / "fuzz" / "fuzz.py"
NAME = "planted_fuzz"
# The reader: its second line is its build, as fuzz.py reads it (written_build).
PLANTED = """// A reader with a planted fault: an input that begins "NEB!" ends the process.
// clang++ -std=c++20 -g -O1 -fsanitize=fuzzer,address tools/fuzz/planted_fuzz.cpp -o planted_fuzz
#include <cstddef>
#include <cstdint>
#include <cstdlib>
extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size >= 4 && data[0] == 'N' && data[1] == 'E' && data[2] == 'B' && data[3] == '!') std::abort();
    return 0;
}
"""
MENDED = PLANTED.replace("std::abort();", "return 0;")


def clang():
    for folder in (os.environ.get("NEBULA_LLVM") and pathlib.Path(os.environ["NEBULA_LLVM"]) / "bin",
                   pathlib.Path("C:/Program Files/LLVM/bin") if os.name == "nt" else None):
        if folder and (folder / ("clang++.exe" if os.name == "nt" else "clang++")).is_file():
            return folder
    found = shutil.which("clang++")
    return pathlib.Path(found).parent if found else None


@unittest.skipIf(clang() is None, "no clang++ with libFuzzer on this machine")
class FuzzKeep(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.TemporaryDirectory()
        self.root = pathlib.Path(self.folder.name)
        (self.root / "tools" / "fuzz").mkdir(parents=True)
        shutil.copyfile(FUZZ, self.root / "tools" / "fuzz" / "fuzz.py")
        self.source = self.root / "tools" / "fuzz" / (NAME + ".cpp")
        self.stored = self.root / "tests" / "fuzz" / NAME
        self.stored.mkdir(parents=True)
        (self.stored / "seed-near").write_bytes(b"NEA")   # a start one byte from the fault, as a stored seed would be
        self.keep = self.root / "keep"

    def tearDown(self):
        self.folder.cleanup()

    def night(self, n, seconds):
        work = self.root / ("work-%d" % n)
        done = subprocess.run([sys.executable, "-X", "utf8", "-I", str(self.root / "tools" / "fuzz" / "fuzz.py"), "run", "--work",
                               str(work), "--seconds", str(seconds), "--only", NAME, "--keep", str(self.keep),
                               "--llvm", str(clang())], capture_output=True, text=True, timeout=seconds + 600)
        said = re.findall(r"^TARGET %s (pass|fail) (.*)$" % NAME, done.stdout, re.M)
        self.assertTrue(said, "night %d said nothing: %s %s" % (n, done.stdout[-800:], done.stderr[-800:]))
        return done.returncode, said[-1][0], said[-1][1]

    def kept_inputs(self):
        return sorted(f.name for f in self.stored.iterdir() if f.name.startswith("crash-"))

    def corpus(self):
        folder = self.keep / NAME
        return sorted(f.name for f in folder.iterdir() if f.is_file()) if folder.is_dir() else []

    def test_found_kept_replayed_and_mended(self):
        self.source.write_text(PLANTED, encoding="utf-8")
        code, state, detail = self.night(1, 60)
        self.assertEqual((code, state), (1, "fail"), detail)
        crashes = self.kept_inputs()
        self.assertTrue(crashes, "night 1: no failing input kept in tests/fuzz: %s" % detail)
        self.assertTrue(any((self.stored / c).read_bytes().startswith(b"NEB!") for c in crashes), "the kept input is the planted one")
        grown = self.corpus()
        self.assertTrue(grown, "night 1: no corpus kept in --keep")

        code, state, detail = self.night(2, 60)
        self.assertEqual((code, state), (1, "fail"), "night 2 must replay the kept input: %s" % detail)
        self.assertIn(crashes[0], detail, "night 2 names the replayed input")
        self.assertRegex(detail, r"^\d+ inputs in [0-9] s", "night 2 fails at once, by replay, not by a new search")

        self.source.write_text(MENDED, encoding="utf-8")
        code, state, detail = self.night(3, 10)
        self.assertEqual((code, state), (0, "pass"), detail)
        self.assertRegex(detail, r"kept corpus [1-9]\d* before", "night 3 starts from the kept corpus")
        self.assertRegex(detail, r", [1-9]\d* merged$", "night 3 leaves the corpus merged, not empty")
        self.assertTrue(self.corpus(), "the merged corpus is kept")


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
