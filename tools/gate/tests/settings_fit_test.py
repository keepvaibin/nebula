"""settings_fit_test.py: tools/settings_fit.py finds what does not fit, in each place it checks.

The tree's own texts fit; a wording made too long for its place is refused, by its place, its language and its words:
an answer of a question with four, the name of a row before its own button, a page name, a value between its arrows.
No game, no build, no network.

    python -X utf8 -I tools/gate/tests/settings_fit_test.py
"""
import contextlib
import io
import pathlib
import shutil
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
ROOT = HERE.parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import nebula_text  # noqa: E402
import settings_fit  # noqa: E402


class SettingsFitTest(unittest.TestCase):
    def found(self, changes=()):
        """What the check says with the cells `changes` (id, column, text) in place of the table's."""
        folder = pathlib.Path(tempfile.mkdtemp(prefix="settings-fit-"))
        self.addCleanup(shutil.rmtree, folder, True)
        lines = pathlib.Path(nebula_text.TABLE).read_text(encoding="utf-8").split("\n")
        header = lines[0].rstrip("\r").split("\t")
        for name, column, text in changes:
            at = next(i for i, line in enumerate(lines) if line.startswith(name + "\t"))
            cells = lines[at].split("\t")
            cells[header.index(column)] = text
            lines[at] = "\t".join(cells)
        (folder / "NebulaText.tsv").write_text("\n".join(lines), encoding="utf-8")
        kept, nebula_text.TABLE = nebula_text.TABLE, str(folder / "NebulaText.tsv")
        said = io.StringIO()
        try:
            with contextlib.redirect_stdout(said):
                count = settings_fit.check()
        finally:
            nebula_text.TABLE = kept
        self.assertEqual(count, len(said.getvalue().splitlines()))
        return said.getvalue()

    def test_the_trees_texts_fit(self):
        self.assertEqual(self.found(), "")

    def test_an_answer_too_long_for_its_question(self):
        said = self.found([("S.SEND_TO_DEVELOPER", "EuDutch", "Naar de ontwikkelaar sturen")])
        self.assertIn("the answers of BENCHMARK_RESULTS (EuDutch, a window 480 wide)", said)

    def test_a_name_too_long_for_its_row(self):
        said = self.found([("S.EXPORT_SAVES", "EuGerman", "Alle Spielstände dieses Computers in eine einzige Datei exportieren und sichern. " * 3)])
        self.assertIn("the name of the row EXPORT SAVES before its buttons (EuGerman", said)

    def test_a_page_name_too_long(self):
        said = self.found([("S.ACCESSIBILITY", "EuFrench", "Options d'accessibilité et de confort de lecture pour tous les joueurs, réglages de couleurs et de sous-titres")])
        self.assertIn("the page name ACCESSIBILITY (EuFrench", said)

    def test_a_value_too_long(self):
        said = self.found([("S.PERFORMANCE", "JpJapanese", "\u6027\u80fd" * 40)])
        self.assertIn("S.PERFORMANCE (JpJapanese, value", said)

    def test_the_tables_are_read(self):
        # A table the patterns no longer find would pass by checking nothing.
        self.assertGreaterEqual(len(settings_fit.questions()), 30)
        self.assertGreaterEqual(len(settings_fit.button_rows()), 20)
        self.assertEqual(len(settings_fit.page_names()), 9)


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])     # the gate gives every self-test --work
