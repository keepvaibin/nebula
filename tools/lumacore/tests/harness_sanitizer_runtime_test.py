"""harness_sanitizer_runtime_test.py: a run's own copy of the bin folder holds the sanitizer runtime that the game modules of a sanitizer
build import (B5, N-1062; luma_test.py copy_sanitizer_runtime), else the host cannot load the module: "cannot load the game module".

python -X utf8 -I tools/lumacore/tests/harness_sanitizer_runtime_test.py

  copied      a runtime DLL of the bin folder is in the run's bin folder, with the bytes it had, and is frozen under its name
  others      a file that is no runtime is not copied by this function (the runner copies the others by name)
  none        a bin folder of a build without sanitizers: nothing is copied, nothing is frozen
  finds       a test whose "sanitizers_find" names a sanitizer the bin folder's sanitize.txt names is left out of that build's run
              (mod_tests.sanitizer_finds), the sanitizer named; a build without that one, a plain build, or a test without the key
              keeps it
  read        luma_test.read_test takes "sanitizers_find" as a list of known sanitizers and refuses any other value
Exit 0 when it holds.
"""
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402
import mod_tests  # noqa: E402

failures = []
work = pathlib.Path(tempfile.mkdtemp())

bin_folder, target = work / "bin", work / "run-bin"
bin_folder.mkdir()
target.mkdir()
(bin_folder / "clang_rt.asan_dynamic-x86_64.dll").write_bytes(b"runtime bytes")
(bin_folder / "smg_game.dll").write_bytes(b"module")
(bin_folder / "sanitize.txt").write_text("address\n", encoding="ascii")
frozen = {}
luma_test.copy_sanitizer_runtime(bin_folder, target, frozen)
if (target / "clang_rt.asan_dynamic-x86_64.dll").read_bytes() != b"runtime bytes":
    failures.append("the runtime is not in the run's bin folder with its bytes")
if set(frozen) != {"clang_rt.asan_dynamic-x86_64.dll"} or frozen["clang_rt.asan_dynamic-x86_64.dll"] != luma_test.sha256(target / "clang_rt.asan_dynamic-x86_64.dll"):
    failures.append("the runtime is not frozen under its name: %s" % frozen)
if sorted(p.name for p in target.iterdir()) != ["clang_rt.asan_dynamic-x86_64.dll"]:
    failures.append("something other than the runtime was copied: %s" % sorted(p.name for p in target.iterdir()))

plain_bin, plain_target = work / "plain-bin", work / "plain-run-bin"
plain_bin.mkdir()
plain_target.mkdir()
(plain_bin / "smg_game.dll").write_bytes(b"module")
frozen = {}
luma_test.copy_sanitizer_runtime(plain_bin, plain_target, frozen)
if frozen or list(plain_target.iterdir()):
    failures.append("a build without sanitizers: something was copied or frozen")

# finds: the bins of a build with address and undefined, one with address only, and a plain one.
both_bin, address_bin = work / "both-bin", work / "address-bin"
both_bin.mkdir()
address_bin.mkdir()
(both_bin / "sanitize.txt").write_text("address,undefined\n", encoding="ascii")
(address_bin / "sanitize.txt").write_text("address\n", encoding="ascii")
planted = {"name": "null-actor", "sanitizers_find": ["undefined"]}
why = mod_tests.sanitizer_finds(planted, both_bin)
if "undefined" not in why:
    failures.append("finds: a build with undefined keeps a test undefined stops first: %r" % why)
for label, test, folder in (("a build without undefined", planted, address_bin), ("a plain build", planted, plain_bin),
                            ("a test without the key", {"name": "plain"}, both_bin)):
    if mod_tests.sanitizer_finds(test, folder) != "":
        failures.append("finds: %s leaves the test out: %r" % (label, mod_tests.sanitizer_finds(test, folder)))

# read: the key's values.
def read_with(value):
    folder = pathlib.Path(tempfile.mkdtemp(dir=work))
    (folder / "test.json").write_text(json.dumps({"harness": 1, "name": "t", "about": "a", "steps": [{"at": 1, "end": True}],
                                                  "expect": [], "sanitizers_find": value}), encoding="utf-8")
    try:
        luma_test.read_test(folder)
    except luma_test.HarnessError as error:
        return str(error)
    return ""
if read_with(["undefined"]) != "":
    failures.append("read: [\"undefined\"] is refused: %s" % read_with(["undefined"]))
for value in (["memory"], "undefined", [], [3]):
    if "sanitizers_find" not in read_with(value):
        failures.append("read: %r is taken" % (value,))

if failures:
    print("harness_sanitizer_runtime_test.py: FAILED:\n  " + "\n  ".join(failures))
    sys.exit(1)
print("harness_sanitizer_runtime_test.py: pass")
