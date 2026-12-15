"""nebula_text_prose.py's own checks: tables written here, each with one planted fault, and a host source with a planted
phrase. The tree's own table passes; each fault is refused by its rule and by no other; an OWED row is printed and not
counted while it still needs mending, and is refused once it does not."""
import os
import pathlib
import shutil
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import nebula_text_prose as prose  # noqa: E402

HEADER = 'id\tUsEnglish\tEuEnglish\tUsFrench'


def table(folder, *lines):
    path = os.path.join(folder, 'NebulaText.tsv')
    with open(path, 'w', encoding='utf-8', newline='\n') as f:
        f.write('\n'.join((HEADER,) + lines) + '\n')
    return path


class Rules(unittest.TestCase):
    def setUp(self):
        self.folder = tempfile.mkdtemp()
        self.said = []

    def tearDown(self):
        shutil.rmtree(self.folder)

    def faults(self, *lines, owed=None):
        return prose.faults(table(self.folder, *lines), owed={} if owed is None else owed, say=self.said.append)

    def test_the_tree_passes(self):
        self.assertEqual(prose.faults(say=self.said.append), [])
        self.assertEqual(prose.host_faults(), [])

    def test_plain_rows_pass(self):
        self.assertEqual(self.faults('S.A\tSmooths edges. Costs GPU time.\t\tAdoucit les contours.',
                                     'S.B\tColor filter\tColour filter\tFiltre de couleur',
                                     'S.C\tReady', 'S.D\tSaved. Restart to use it (2 files).'), [])

    def test_wording(self):
        for planted in ("Uses the game's own filters.", 'Note that it restarts.', 'This option allows you to pick one.',
                        'Simply press Apply.', 'This is still a work in progress.', 'Its folder is deleted for good.',
                        'Faster — and sharper.', 'TODO'):
            with self.subTest(planted=planted):
                found = self.faults('S.X\t%s\t\tx' % planted)
                self.assertEqual(len(found), 1, found)
                self.assertTrue(found[0].startswith('wording: line 2 S.X UsEnglish'), found)
        found = self.faults("S.X\tUses the original filters.\tUses the game's own filters.\tx")
        self.assertEqual([line.split(' "')[0] for line in found], ['wording: line 2 S.X EuEnglish'])

    def test_us_spelling(self):
        for planted in ('Colour filter', 'Minimised', 'Setup cancelled', 'The centre', 'Licence'):
            with self.subTest(planted=planted):
                found = self.faults('S.X\t%s\t%s\tx' % (planted, planted))
                self.assertEqual([line.split(' "')[0] for line in found], ['us: line 2 S.X UsEnglish'])

    def test_uk_cell_beside_us_spelling(self):
        found = self.faults('S.X\tColor filter\t\tx')
        self.assertEqual([line.split(' "')[0] for line in found], ['uk: line 2 S.X UsEnglish'])
        self.assertEqual(self.faults('S.X\tColor filter\tColour filter\tx'), [])

    def test_sentences_end(self):
        found = self.faults('S.X\tThis mod has errors. Its log says why\t\tx')
        self.assertEqual(found, ['stop: line 2 S.X UsEnglish has sentences and ends without a full stop'])
        self.assertEqual(self.faults('S.X\tThis mod has errors. Its log says why.\t\tx'), [])
        self.assertEqual(self.faults('S.X\tFiles: {0}. First: {1}\t\tx'), [])  # a placeholder may end it

    def test_owed_rows(self):
        owed = {'S.X': 'a document quotes it'}
        self.assertEqual(self.faults("S.X\tUses the game's own form.\t\tx", owed=owed), [])
        self.assertEqual(len(self.said), 1)
        self.assertTrue(self.said[0].startswith('owed (a document quotes it): wording'), self.said)
        found = self.faults('S.X\tUses the original form.\t\tx', owed=owed)
        self.assertEqual(found, ['owed: line 2 S.X has nothing left to mend: take it out of OWED'])

    def test_host_source(self):
        root = pathlib.Path(self.folder) / 'tree'
        (root / 'tools').mkdir(parents=True)
        shutil.copy(HERE / 'nebula_text.py', root / 'tools' / 'nebula_text.py')
        page = root / 'runtime' / 'src' / 'ui' / 'settings_x_page.cpp'
        page.parent.mkdir(parents=True)
        page.write_text('rows.push_back({"LOOK", "ON", nullptr, "THE GAME\'S OWN LIGHT"});\n', encoding='utf-8')
        found = prose.host_faults(str(root))
        self.assertEqual(len(found), 1, found)
        self.assertTrue(found[0].startswith('source: "THE GAME\'S OWN LIGHT"'), found)
        page.write_text('rows.push_back({"LOOK", "ON", nullptr, "THE ORIGINAL LIGHTING"});\n', encoding='utf-8')
        self.assertEqual(prose.host_faults(str(root)), [])


if __name__ == '__main__':
    unittest.main()
