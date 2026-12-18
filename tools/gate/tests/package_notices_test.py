"""package_notices_test.py: tools/package_notices.py on a small tree made here (D-35, D-37).

Every package carries the notices with the license texts under third_party/ they name, and the license lists under
docs/licenses/ they link to; --check refuses a package that does not hold one of them. No build, no network.

    python -X utf8 -I tools/gate/tests/package_notices_test.py
"""
import pathlib
import shutil
import subprocess
import sys
import tempfile
import unittest

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parents[1] / "package_notices.py"
sys.path.insert(0, str(TOOL.parent))
import package_notices  # noqa: E402

NOTICES = """# Third-party notices

## Library A

License: `third_party/a/LICENSE`; patent grant: `third_party/a/PATENTS`; source: `third_party/a/a.c`.

## Rust crates

Their texts: [docs/licenses/rust.txt](docs/licenses/rust.txt).
"""


class PackageNoticesTest(unittest.TestCase):
    def setUp(self):
        self.root = pathlib.Path(tempfile.mkdtemp(prefix="notices-"))
        self.addCleanup(shutil.rmtree, self.root, True)
        self.tree = self.root / "tree"
        for path, text in {"LICENSE": "GPL", "THIRD-PARTY-NOTICES.md": NOTICES, "third_party/a/LICENSE": "A license",
                           "third_party/a/PATENTS": "A patents", "third_party/a/a.c": "int a;",
                           "docs/licenses/rust.txt": "crate texts"}.items():
            (self.tree / path).parent.mkdir(parents=True, exist_ok=True)
            (self.tree / path).write_text(text, encoding="utf-8")
        self.out = self.root / "package"

    def test_the_package_holds_every_text_and_list_and_passes_the_check(self):
        self.assertEqual(package_notices.write(self.out, self.tree), [])
        text = (self.out / "THIRD-PARTY-NOTICES.md").read_text(encoding="utf-8")
        self.assertIn("### third_party/a/LICENSE\n\n```text\nA license\n```", text)
        self.assertIn("### third_party/a/PATENTS\n\n```text\nA patents\n```", text)
        self.assertNotIn("### third_party/a/a.c", text, "a source file is no license text")
        self.assertEqual((self.out / "docs/licenses/rust.txt").read_text(encoding="utf-8"), "crate texts")
        self.assertEqual((self.out / "LICENSE").read_text(encoding="utf-8"), "GPL")
        self.assertEqual(package_notices.check(self.out), [])

    def test_planted_a_list_the_repository_lacks_is_refused_before_anything_is_written(self):
        (self.tree / "docs/licenses/rust.txt").unlink()
        self.assertEqual(package_notices.write(self.out, self.tree), ["docs/licenses/rust.txt"])
        self.assertFalse(self.out.exists())

    def test_planted_a_text_the_repository_lacks_is_refused(self):
        (self.tree / "third_party/a/PATENTS").unlink()
        self.assertEqual(package_notices.write(self.out, self.tree), ["third_party/a/PATENTS"])

    def test_planted_the_notices_copied_as_they_are_fail_the_check(self):
        # What the Linux and Windows packages did before (D-37): the repository's notices alone.
        self.out.mkdir()
        shutil.copyfile(self.tree / "LICENSE", self.out / "LICENSE")
        shutil.copyfile(self.tree / "THIRD-PARTY-NOTICES.md", self.out / "THIRD-PARTY-NOTICES.md")
        self.assertEqual(package_notices.check(self.out),
                         ["third_party/a/LICENSE", "third_party/a/PATENTS", "docs/licenses/rust.txt"])

    def test_planted_a_package_without_its_list_fails_the_check_through_the_command(self):
        self.assertEqual(package_notices.write(self.out, self.tree), [])
        (self.out / "docs/licenses/rust.txt").unlink()
        done = subprocess.run([sys.executable, "-X", "utf8", "-I", str(TOOL), "--check", str(self.out)],
                              capture_output=True, text=True)
        self.assertEqual(done.returncode, 1, done.stdout)
        self.assertIn("docs/licenses/rust.txt", done.stdout)

    def test_planted_a_package_without_license_or_notices_fails_the_check(self):
        self.assertEqual(package_notices.write(self.out, self.tree), [])
        (self.out / "LICENSE").unlink()
        self.assertEqual(package_notices.check(self.out), ["LICENSE"])
        (self.out / "THIRD-PARTY-NOTICES.md").unlink()
        self.assertEqual(package_notices.check(self.out), ["THIRD-PARTY-NOTICES.md"])

    def test_the_repository_notices_name_only_files_it_holds(self):
        text, missing = package_notices.notices_text()
        self.assertEqual(missing, [])
        self.assertIn("### third_party/boringssl/LICENSE", text)
        self.assertIn("docs/licenses/rust-dependencies.txt", package_notices.linked(text))


if __name__ == "__main__":
    unittest.main()
