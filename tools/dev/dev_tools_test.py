"""The program tools' own checks (P-308), run by ctest (galaxy_dev_tools_tests): site_pipelines.py keeps a record only
when the pack holds both its programs, written shaders by their own ids; build_programs.py compiles a text again when a
header it includes changes."""
import contextlib
import io
import os
import pathlib
import struct
import sys
import tempfile
import unittest
from unittest import mock

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import build_programs  # noqa: E402
import compile_programs  # noqa: E402
import site_pipelines  # noqa: E402

SITE = site_pipelines.SITE


def number_of(name):
    return compile_programs.WRITTEN.index(name) + 1


def record(vertex, pixel):
    return struct.pack("<QQ", vertex, pixel) + bytes(site_pipelines.RECORD_HEADER - 16)


class SitePipelines(unittest.TestCase):
    def merge(self, records, table_text=""):
        with tempfile.TemporaryDirectory() as t:
            t = pathlib.Path(t)
            kept = t / "site_pipelines.txt"
            kept.write_text("".join(r.hex() + "\n" for r in records), encoding="ascii")
            cooked = t / "Pipelines.bin"
            cooked.write_bytes(site_pipelines.MAGIC + struct.pack("<I", 0) + bytes(site_pipelines.HEADER - 12))
            table = t / "table.tsv"
            table.write_text(table_text, encoding="utf-8")
            with mock.patch.object(site_pipelines, "OUT", str(kept)), mock.patch.object(site_pipelines, "TABLE", str(table)), \
                    mock.patch.object(sys, "argv", ["site_pipelines.py", str(cooked)]), contextlib.redirect_stdout(io.StringIO()):
                site_pipelines.main()
            return kept.read_text(encoding="ascii").split()

    def test_written_ids_are_the_packs(self):
        whirlpool = SITE | number_of("whirlpool") << 1
        glyphs = SITE | number_of("glyph_instances") << 1  # vertex only
        retired = SITE | number_of("-") << 1
        past = SITE | (len(compile_programs.WRITTEN) + 1) << 1
        good = [record(whirlpool, whirlpool), record(whirlpool | 1, whirlpool), record(glyphs, whirlpool)]
        bad = [record(whirlpool, glyphs), record(glyphs | 1, whirlpool), record(retired, whirlpool), record(whirlpool, retired),
               record(past, whirlpool), record(whirlpool, past), record(whirlpool, whirlpool | 1)]
        self.assertEqual(self.merge(good + bad), sorted(r.hex() for r in good),
                         "a written id the pack has is kept; a vertex-only pixel stage, a retired or unknown number is dropped")

    def test_table_programs_are_kept(self):
        vertex, pixel = 0x1234, 0xABCD
        rows = "v\t%x\tv%x\np\t%x\tp%x\n" % (vertex, vertex, pixel, pixel)
        self.assertEqual(self.merge([record(vertex, pixel), record(vertex, 0x9999)], rows), [record(vertex, pixel).hex()])


class BuildPrograms(unittest.TestCase):
    def test_a_changed_header_compiles_again(self):
        with tempfile.TemporaryDirectory() as t:
            t = pathlib.Path(t)
            include = t / "materials"
            (include / "deep").mkdir(parents=True)
            (include / "program_lit.hlsli").write_text('#include "deep/inner.hlsli"\n', encoding="utf-8")
            (include / "deep" / "inner.hlsli").write_text("float a;\n", encoding="utf-8")
            src = t / "p1234.hlsl"
            src.write_text('#include "program_lit.hlsli"\nfloat4 program_ps() : SV_Target { return 0; }\n', encoding="utf-8")
            out = t / "p1234.ll"
            runs = []

            def compiled(args, **_):
                runs.append(args)
                out.write_text("listing %d" % len(runs), encoding="utf-8")
                return mock.Mock(returncode=0, stderr="")

            job = (str(src), str(out), "p")
            with mock.patch.object(build_programs, "INCLUDE", str(include)), mock.patch.object(build_programs.subprocess, "run", compiled):
                self.assertIsNone(build_programs.compile_one(job))
                self.assertIsNone(build_programs.compile_one(job))
                self.assertEqual(len(runs), 1, "nothing changed: the listing is reused")
                os.utime(out, (0, 0))
                os.utime(src, (0, 0))
                (include / "deep" / "inner.hlsli").write_text("float b;\n", encoding="utf-8")
                os.utime(include / "deep" / "inner.hlsli", (0, 0))
                build_programs.compile_one(job)
                self.assertEqual(len(runs), 2, "a header two includes deep changed (its time older than the listing): compiled again")
                build_programs.compile_one(job)
                self.assertEqual(len(runs), 2)
                src.write_text(src.read_text(encoding="utf-8") + "// more\n", encoding="utf-8")
                build_programs.compile_one(job)
                self.assertEqual(len(runs), 3, "the text changed: compiled again")


if __name__ == "__main__":
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("dev_tools_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    sys.exit(0 if result.wasSuccessful() else 1)
