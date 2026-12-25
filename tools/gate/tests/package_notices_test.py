"""package_notices_test.py: tools/package_notices.py on a small tree made here (D-35, D-37).

Every package carries the notices with the license texts under third_party/ they name, and the license lists under
docs/licenses/ they link to; --check refuses a package that does not hold one of them; the first form refuses notices that
lag a pinned version. No build, no network.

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
        for path, text in {"LICENSE": "GPL", "NOTICE": "Kept by every copy", "THIRD-PARTY-NOTICES.md": NOTICES, "third_party/a/LICENSE": "A license",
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
        self.assertEqual((self.out / "NOTICE").read_text(encoding="utf-8"), "Kept by every copy")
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
        shutil.copyfile(self.tree / "NOTICE", self.out / "NOTICE")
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

    def test_planted_a_package_without_the_attribution_notice_fails_the_check(self):
        self.assertEqual(package_notices.write(self.out, self.tree), [])
        (self.out / "NOTICE").unlink()
        self.assertEqual(package_notices.check(self.out), ["NOTICE"])

    def test_planted_a_repository_without_the_attribution_notice_is_refused(self):
        (self.tree / "NOTICE").unlink()
        self.assertEqual(package_notices.write(self.out, self.tree), ["NOTICE"])
        self.assertFalse(self.out.exists())

    def pinned_tree(self, vendor_version="1.4", notice="## libfoo 1.4 (MIT)\n\nlibfoo 1.4 reads things.\n", sdl=None):
        (self.tree / "third_party").mkdir(exist_ok=True)
        (self.tree / "third_party/vendor.tsv").write_text(
            "path\tlibrary\tversion\tsha256\nthird_party/libfoo\tlibfoo (reader)\t%s\tab\n" % vendor_version, encoding="utf-8")
        (self.tree / "THIRD-PARTY-NOTICES.md").write_text(NOTICES + "\n" + notice + "\n## SDL (Zlib)\n\nSDL 3.4.18.\n", encoding="utf-8")
        if sdl is not None:
            (self.tree / "tools").mkdir(exist_ok=True)
            (self.tree / "tools/fetch_build_deps.sh").write_text("#!/bin/sh\n%s\n" % sdl, encoding="utf-8")

    def test_notices_that_give_every_pinned_version_pass(self):
        self.pinned_tree(sdl="SDL=3.4.18")
        self.assertEqual(package_notices.pins(self.tree), [("libfoo", "1.4", "third_party/vendor.tsv"),
                                                           ("SDL", "3.4.18", "tools/fetch_build_deps.sh")])
        self.assertEqual(package_notices.stale_pins(self.tree), [])

    def test_planted_a_vendored_library_updated_without_its_notice_is_refused(self):
        self.pinned_tree(vendor_version="1.5")
        self.assertEqual(package_notices.stale_pins(self.tree),
                         ["third_party/vendor.tsv pins libfoo 1.5; the notices' section on libfoo does not give 1.5"])

    def test_planted_a_build_pin_moved_without_its_notice_is_refused(self):
        self.pinned_tree(sdl="SDL=3.5.0")
        self.assertEqual(package_notices.stale_pins(self.tree),
                         ["tools/fetch_build_deps.sh pins SDL 3.5.0; the notices' section on SDL does not give 3.5.0"])

    def test_planted_a_longer_version_in_the_notice_does_not_meet_the_pin(self):
        self.pinned_tree(notice="## libfoo 1.4.1 (MIT)\n\nlibfoo 1.4.1, see 1.4x.\n")
        self.assertEqual(package_notices.stale_pins(self.tree),
                         ["third_party/vendor.tsv pins libfoo 1.4; the notices' section on libfoo does not give 1.4"])

    def test_planted_a_pin_file_whose_version_line_changed_form_is_refused(self):
        self.pinned_tree(sdl="SDL_VERSION=3.4.18")
        self.assertEqual(package_notices.stale_pins(self.tree),
                         ["tools/fetch_build_deps.sh: no version found where SDL used to pin it"])

    def test_planted_stale_notices_stop_the_command_before_a_package_is_written(self):
        real = package_notices.stale_pins
        package_notices.stale_pins = lambda root=package_notices.ROOT: ["x pins libfoo 2; the notices' section on libfoo does not give 2"]
        self.addCleanup(setattr, package_notices, "stale_pins", real)
        self.assertEqual(package_notices.main(["package_notices.py", str(self.out)]), 1)
        self.assertFalse(self.out.exists())

    def test_the_repository_notices_give_every_pinned_version(self):
        found = package_notices.pins()
        self.assertEqual(package_notices.stale_pins(), [])
        for name in ("libarchive", "xz", "zlib", "libwebp", "dav1d", "FidelityFX SDK", "Agility SDK", "BoringSSL", "Streamline",
                     "XeSS", "SDL", "bcdec"):
            self.assertTrue(any(n == name and v for n, v, _ in found), name)

    def test_the_repository_notices_name_only_files_it_holds(self):
        text, missing = package_notices.notices_text()
        self.assertEqual(missing, [])
        self.assertIn("### third_party/boringssl/LICENSE", text)
        self.assertIn("docs/licenses/rust-dependencies.txt", package_notices.linked(text))


if __name__ == "__main__":
    unittest.main(argv=[sys.argv[0]])      # the gate gives every self-test --work
