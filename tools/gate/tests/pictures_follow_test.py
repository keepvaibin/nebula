"""pictures_follow_test.py: a region disc's tour row that is the US tour's picture names the US row (tools/gate/pictures.py,
N-1063), so an approval of the US tour carries over to the discs.

python -X utf8 -I tools/gate/tests/pictures_follow_test.py [--work <folder>]

Runs written here, without the game: the US tour and the RMGP01 tour of two stops on Direct3D 12, one stop the same on both
discs and one whose RMGP01 picture differs (its text). The cases:
- approved together, the RMGP01 row of the stop that is the US picture is written as "tour", the other with its own hash, and
  a check of both tours passes;
- the US stop drawn anew (a renderer's change) and approved on the US tour alone: the RMGP01 rows that named it are its new
  picture, so the RMGP01 tour drawn with the change passes; the row with its own hash is unchanged, and the RMGP01 tour drawn
  without the change fails on the stop that followed;
- a region row set to a picture of its own leaves the US row; a "tour" row whose US row is missing, and "tour" on a US row,
  are refused when the list is read;
- rows written with their own hash that are the US picture (lists approved before this) read as following.
Exit 0 when every case holds.
"""
import json
import pathlib
import shutil
import subprocess
import sys
import tempfile

from PIL import Image

HERE = pathlib.Path(__file__).resolve().parent
TOOL = HERE.parent / "pictures.py"
sys.path.insert(0, str(HERE.parent))
import pictures  # noqa: E402


def make_run(work, test, colour, text=None):
    run = work / "runs" / "tour" / test / "d3d12"
    if run.exists():
        shutil.rmtree(run)
    (run / "pictures").mkdir(parents=True)
    (run / "result.json").write_text(json.dumps({"test": test, "renderer": "d3d12", "verdict": "pass",
                                                 "gpu": '"Test GPU" vram-mb=1', "driver": "1.2.3"}), encoding="utf-8")
    image = Image.new("RGB", (8, 4), colour)
    if text is not None:
        image.putpixel((2, 2), text)
    image.save(run / "pictures" / "arrive.png")


def tool(*args):
    r = subprocess.run([sys.executable, "-X", "utf8", "-I", str(TOOL)] + [str(a) for a in args], capture_output=True, text=True)
    return r.returncode, r.stdout + r.stderr


def rows_of(manifest):
    return {tuple(line.split("\t")[2:4]): line.split("\t")[8] for line in manifest.read_text(encoding="utf-8").splitlines()
            if line.startswith("picture\t")}


def main():
    given = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    root = given / "pictures-follow-case"
    if root.exists():
        shutil.rmtree(root)
    us, eu, manifest, store = root / "us", root / "eu", root / "approved.tsv", root / "store"
    failed = []

    def check(ok, what, out=""):
        if not ok:
            failed.append("%s\n%s" % (what, out))

    def common(work):
        return ["--runs", work, "--store", store, "--manifest", manifest]

    make_run(us, "001-A-1", (10, 20, 30))
    make_run(us, "002-B-1", (40, 50, 60))
    make_run(eu, "RMGP01-001-A-1", (10, 20, 30))
    make_run(eu, "RMGP01-002-B-1", (40, 50, 60), text=(255, 255, 255))
    for work in (us, eu):
        code, out = tool("approve", *common(work))
        check(code == 0, "approve %s" % work.name, out)
    rows = rows_of(manifest)
    check(rows.get(("tour-RMGP01", "RMGP01-001-A-1")) == "tour", "the RMGP01 stop that is the US picture names the US row", rows)
    own = rows.get(("tour-RMGP01", "RMGP01-002-B-1"), "")
    check(len(own) == 64, "the RMGP01 stop with its own text keeps its hash", rows)
    for work in (us, eu):
        code, out = tool("check", *common(work), "--complete")
        check(code == 0 and "2 of 2 the same" in out, "both tours pass as approved (%s)" % work.name, out)

    # A renderer's change, approved on the US tour alone (a landing plays only the US stops).
    make_run(us, "001-A-1", (11, 20, 30))
    code, out = tool("approve", *common(us))
    check(code == 0 and "approved 1 picture" in out, "the US stop approved anew", out)
    rows = rows_of(manifest)
    check(rows.get(("tour-RMGP01", "RMGP01-001-A-1")) == "tour", "the RMGP01 row still names the US row", rows)
    check(rows.get(("tour-RMGP01", "RMGP01-002-B-1")) == own, "the row with its own hash is unchanged", rows)
    code, out = tool("check", *common(eu), "--complete")
    check(code == 1 and "changed  tour-RMGP01/RMGP01-001-A-1/d3d12/arrive" in out,
          "the RMGP01 tour drawn without the change fails on the stop that follows the US row", out)
    make_run(eu, "RMGP01-001-A-1", (11, 20, 30))
    code, out = tool("check", *common(eu), "--complete")
    check(code == 0 and "2 of 2 the same" in out, "the RMGP01 tour drawn with the change passes, nothing approved on it", out)

    # In memory: setting rows keeps the rule.
    machines, rows = pictures.read_manifest(manifest)
    us_row = ("pc", "tour", "001-A-1", "d3d12", "arrive")
    eu_row = ("pc", "tour-RMGP01", "RMGP01-001-A-1", "d3d12", "arrive")
    check(eu_row in getattr(rows, "follows", ()) and rows[eu_row] == rows[us_row], "read: the row that names the US row is its picture")
    rows[eu_row] = (8, 4, "f" * 64)
    check(eu_row not in getattr(rows, "follows", ()), "a region row set to its own picture leaves the US row")
    rows[us_row] = (8, 4, "e" * 64)
    check(rows[eu_row] == (8, 4, "f" * 64), "and a later US change does not move it")
    rows[eu_row] = (8, 4, "e" * 64)
    check(eu_row in getattr(rows, "follows", ()), "set to the US row's picture, it names it again")
    pictures.write_manifest(root / "again.tsv", machines, rows)
    check(rows_of(root / "again.tsv").get(("tour-RMGP01", "RMGP01-001-A-1")) == "tour", "and is written so")

    # Lists that cannot be read.
    text = manifest.read_text(encoding="utf-8")
    lone = root / "lone.tsv"
    lone.write_text("".join(line + "\n" for line in text.splitlines()
                            if not line.startswith("picture\tpc\ttour\t001-A-1\t")), encoding="utf-8")
    try:
        pictures.read_manifest(lone)
        check(False, "a region row naming a missing US row was read")
    except SystemExit as e:
        check("which the list does not have" in str(e), "a missing US row is named", str(e))
    lines = text.splitlines()
    us_line = next(line for line in lines if line.startswith("picture	pc	tour	001-A-1	"))
    eu_line = next(line for line in lines if line.startswith("picture	pc	tour-RMGP01	RMGP01-001-A-1	"))
    bad = root / "bad.tsv"
    bad.write_text(text.replace(us_line, us_line.rsplit("	", 1)[0] + "	tour"), encoding="utf-8")
    try:
        pictures.read_manifest(bad)
        check(False, "a US row naming itself was read")
    except SystemExit as e:
        check("only a region disc's tour row" in str(e), "\"tour\" on a US row is refused", str(e))

    # Rows approved before this: the region row written with the US row's hash.
    old = root / "old.tsv"
    old.write_text(text.replace(eu_line, eu_line.rsplit("	", 1)[0] + "	" + us_line.rsplit("	", 1)[1]), encoding="utf-8")
    check("RMGP01-001-A-1	d3d12	arrive	8	4	tour" not in old.read_text(encoding="utf-8"), "the old list has the hash")
    machines, rows = pictures.read_manifest(old)
    check(eu_row in getattr(rows, "follows", ()), "a region row with the US row's hash reads as following it")

    if failed:
        print("pictures_follow_test.py: FAILED:\n" + "\n".join(failed))
        return 1
    print("pictures_follow_test.py: pass")
    return 0


if __name__ == "__main__":
    sys.exit(main())
