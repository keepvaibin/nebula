"""harness_loss_test.py: the every-test checks "nothing the game asked for was lost" and "the graphics card was reset
only where the test asked", without the game.

python -X utf8 -I tools/lumacore/tests/harness_loss_test.py [--work <folder>]

Judges run folders written here (run.log and facts.jsonl, as a run leaves them) with luma_test.evaluate:
- the host's [loss] line at its exit with every count 0: the check passes;
- one count that is not 0: the check fails and names the line;
- no [loss] line at all (the host did not report): the check fails;
- only the first-loss line ([loss] first ...) and no counts: the check fails;
- a later [loss] line wins over an earlier one;
- the game's line about notes it left out ("audio: no room for") fails the run, though every count is 0;
- a test that ends in a crash is not held to it;
- a reset card the test did not ask for fails, though the game played on and lost nothing; one lose_device step allows
  one reset and no more.
Exit 0 when every case holds.
"""
import json
import pathlib
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

NAME = "nothing the game asked for was lost"
ZERO = "[loss] draws-no-material=0 draws-no-pipeline=0 textures-blank=0 sound-reads-missing=0"


def judge(work, name, log_lines, ends="end", check=NAME, lose=0):
    folder = work / name
    folder.mkdir()
    steps = [{"at": 1 + i, "lose_device": True} for i in range(lose)] + [{"at": 10, "end": True}]
    (folder / "test.json").write_text(json.dumps({"harness": 1, "name": name, "about": "loss", "bare": True,
                                                  "ends": ends, "steps": steps,
                                                  "expect": [{"log": "crash: "}] if ends == "crash" else []}), encoding="utf-8")
    test = luma_test.read_test(folder)
    run = folder / "run"
    run.mkdir()
    (run / "run.log").write_text("\n".join(log_lines) + "\n", encoding="utf-8")
    (run / "facts.jsonl").write_text(json.dumps({"frame": 10, "key": "harness.end", "value": {"frame": 10}}) + "\n",
                                     encoding="utf-8")
    _, _, checks, _ = luma_test.evaluate(test, "d3d12", run, {"code": 0, "seconds": 1.0, "mods": []})
    return [c for c in checks if c["check"] == check]


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    def one(found, result, what):
        check(len(found) == 1 and found[0]["result"] == result, "%s: %s" % (what, found))

    one(judge(work, "zero", ["host: started", ZERO]), "pass", "every count 0 passes")
    lost = ZERO.replace("textures-blank=0", "textures-blank=3")
    found = judge(work, "lost", ["host: started", lost])
    one(found, "fail", "a count that is not 0 fails")
    check(bool(found) and found[0]["actual"] == lost, "the failure names the line: %s" % found)
    one(judge(work, "silent", ["host: started"]), "fail", "no [loss] line fails")
    one(judge(work, "first_only", ["[loss] first textures-blank: texture 12"]), "fail", "only the first-loss line fails")
    one(judge(work, "later_wins", [lost, ZERO]), "pass", "the last [loss] line is the one judged")
    one(judge(work, "first_then_zero", [ZERO, "[loss] first textures-blank: texture 12"]), "pass",
        "the first-loss line is not the count line")
    notes = ("[   13.078] game: audio: no room for a call or a loop of a Me phrase (at 0x2c of its program): "
             "notes are missing from it")
    found = judge(work, "notes", [notes, ZERO])
    one(found, "fail", "notes left out of a sound fail")
    check(bool(found) and found[0]["actual"] == [notes], "the failure names the line: %s" % found)
    found = judge(work, "notes_no_report", [notes])
    check(bool(found) and found[0]["actual"] == [notes], "lost notes are named with no report as well: %s" % found)
    one(judge(work, "other_audio", ["[   13.078] game: audio: the game mixes for stereo", ZERO]), "pass",
        "another line about the sound passes")
    check(judge(work, "crash", ["host: started"], ends="crash") == [], "a crash test is not held to the check")

    reset = "[render] the graphics card was reset: device removed while polling a GPU fence"
    by_reset = luma_test.RESET_CHECK
    one(judge(work, "no_reset", [ZERO], check=by_reset), "pass", "a card that was not reset passes")
    found = judge(work, "reset", [reset, ZERO], check=by_reset)
    one(found, "fail", "a reset the test did not ask for fails")
    check(bool(found) and found[0]["actual"] == [reset], "the failure names the line: %s" % found)
    one(judge(work, "asked", [reset, ZERO], check=by_reset, lose=1), "pass", "the reset the test asked for passes")
    one(judge(work, "one_more", [reset, reset, ZERO], check=by_reset, lose=1), "fail", "one more than it asked for fails")

    print("\n".join(failed) if failed else "harness loss: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
