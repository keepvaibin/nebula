"""plan_refs_test.py: every file and line the plan's documents name (docs/plan/native/*.md) is in the tree.

    python -X utf8 -I tools/gate/tests/plan_refs_test.py [--work FOLDER]

The same check as plan_test.py's `the_plan_tool_reads_its_own_documents_without_a_bad_reference`, by itself and in seconds: a
step that deletes or shortens a file a card names breaks it. A landing that does not take harness/self runs it on Icarus for any
changed file a card may name (tools/gate/icarus.py SELF_SEES, mend M-043).

  the_cards_name_only_what_is_there   tools/verify/doc_refs.py passes on them, with its allow list
  a_name_that_is_not_there_is_found   a document that names a missing file of the tree is refused
Exit 0 when both cases hold.
"""
import argparse
import pathlib
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(TREE / "tools" / "verify"))
import doc_refs  # noqa: E402

WORK = None


class TheCards(unittest.TestCase):
    def setUp(self):
        self.allow = doc_refs.read_allow(TREE / "tools" / "verify" / "doc_refs_allow.txt")

    def test_the_cards_name_only_what_is_there(self):
        names = sorted((TREE / "docs" / "plan" / "native").glob("*.md"))
        self.assertTrue(names)
        self.assertEqual(doc_refs.check_files(names, TREE, self.allow), [])

    def test_a_name_that_is_not_there_is_found(self):
        card = pathlib.Path(tempfile.mkdtemp(dir=WORK)) / "card.md"
        card.write_text("The fix is in `tools/gate/no_such_file_of_the_tree.py`.\n", encoding="utf-8")
        bad = doc_refs.check_files([card], TREE, self.allow)
        self.assertEqual(len(bad), 1, bad)
        self.assertIn("no_such_file_of_the_tree.py", bad[0])


def main():
    global WORK
    p = argparse.ArgumentParser()
    p.add_argument("--work", default=None)
    WORK = p.parse_args().work
    if WORK:
        pathlib.Path(WORK).mkdir(parents=True, exist_ok=True)
    result = unittest.main(argv=[sys.argv[0]], exit=False, verbosity=1).result
    print("plan_refs_test: %s (%d tests)" % ("pass" if result.wasSuccessful() else "FAIL", result.testsRun))
    return 0 if result.wasSuccessful() else 1


if __name__ == "__main__":
    sys.exit(main())
