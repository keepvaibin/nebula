"""rt_raster_rows.py's own checks, run by ctest (galaxy_rt_raster_rows_tests): a raster row on a blended record passes;
planted, a raster row on an opaque record and one naming nothing are refused; the shipped table parses, with its raster
rows found by its own header."""
import contextlib
import io
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import rt_raster_rows as tool  # noqa: E402

HEAD = "model\tmaterial\tclass\troughness\tmetal\tior\tthickness\ttint keep\tbody\tshine\temission\tnote\ttraced\tkind"


def table(*rows: str) -> str:
    return "# the review's rows\n" + HEAD + "\n" + "\n".join(rows) + "\n"


def row(model: str, material: str, traced: str = "raster") -> str:
    return "\t".join([model, material, "", "", "", "", "", "", "", "", "", "a note", traced, ""])


def record(model: str, material: str, blend: int) -> str:
    cells = [model, material, "dielectric", "1.00", "0.00", "1.50", "0.00", "class", "0.50 0.50 0.50", "0.00 0.00 0.00",
             "0.00", "1", str(blend), "0", "0", "0", "0", "0", "0.00 0.00 0.00", "0", "none", "0", "0.00", "1.00", "lit"]
    return "\t".join(cells)


class RasterRows(unittest.TestCase):
    def judge(self, rows, records):
        return tool.judge(tool.raster_rows(table(*rows)), tool.census("\n".join(records)))

    def test_a_row_on_a_blended_record_passes(self):
        self.assertEqual(self.judge([row("itembubble", "LifeBubble_Mat")], [record("itembubble", "LifeBubble_Mat", 1)]), [])

    def test_a_row_on_an_opaque_record_is_refused(self):
        faults = self.judge([row("ufokinokolow", "lambert4_v")], [record("ufokinokolow", "lambert4_v", 0)])
        self.assertEqual(len(faults), 1)
        self.assertTrue(faults[0].startswith("opaque: line 3 ufokinokolow lambert4_v"))

    def test_a_row_naming_nothing_is_refused(self):
        faults = self.judge([row("ufokinoko", "lambert9_v")], [record("ufokinoko", "lambert4_v", 1)])
        self.assertEqual(len(faults), 1)
        self.assertTrue(faults[0].startswith("none:"))

    def test_names_match_as_the_cook_matches_them(self):
        records = [record("crystalcagel", "HiLightMat_v", 2), record("crystalcagel", "HiLightMatB", 0),
                   record("CrystalCageM", "hilightmat_v", 2)]
        faults = self.judge([row("crystalcagel", "HiLightMat*"), row("crystalcagem", "HILIGHTMAT_V")], records)
        self.assertEqual(len(faults), 1)  # the trailing * takes HiLightMatB, cooked opaque
        self.assertIn("HiLightMatB", faults[0])
        self.assertEqual(self.judge([row("crystalcagel", "HiLightMat_v")], records), [])  # exact: not the B

    def test_rows_not_raster_are_not_judged(self):
        self.assertEqual(self.judge([row("rock", "rock_v", "hidden"), row("rock", "rock_v", "")], [record("rock", "rock_v", 0)]), [])

    def test_a_short_census_line_is_refused(self):
        with self.assertRaises(ValueError):
            tool.census("itembubble\tLifeBubble_Mat\tglass\n")

    def test_the_shipped_table_has_no_raster_rows(self):
        # RT-AAA-DEFINITIVE-SPEC: no material is left to the raster while tracing (Agent 8's m11 table: 11 -> 0).
        rows = tool.raster_rows(tool.MATERIALS.read_text(encoding="utf-8"))
        self.assertEqual([(r.model, r.material) for r in rows], [])

    def test_the_command_exits_by_its_faults(self):
        with tempfile.TemporaryDirectory() as folder:
            materials = pathlib.Path(folder) / "rt_materials.tsv"
            materials.write_text(table(row("airbubble", "LifeBubble_Mat")), encoding="utf-8")
            census = pathlib.Path(folder) / "census.tsv"
            for blend, code in ((1, 0), (0, 1)):
                census.write_text(record("airbubble", "LifeBubble_Mat", blend) + "\n", encoding="utf-8")
                with contextlib.redirect_stdout(io.StringIO()):
                    self.assertEqual(tool.main([str(census), "--materials", str(materials)]), code)
            census.write_text("", encoding="utf-8")
            with contextlib.redirect_stderr(io.StringIO()):
                self.assertEqual(tool.main([str(census), "--materials", str(materials)]), 2)


if __name__ == "__main__":
    unittest.main()
