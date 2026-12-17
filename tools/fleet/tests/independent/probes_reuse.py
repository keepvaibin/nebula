"""What the gate takes from an earlier run (tools/gate/reuse.py) and what it takes for an approved picture (tools/gate/pictures.py check),
on made runs, one fact changed at a time. A probe passes here when the gate keeps the earlier pass, or calls the pictures the same."""
import argparse
import contextlib
import datetime
import io
import json

from prove import probe

TREE, FACTS = "a" * 40, {"format": 1, "machine": {"graphics": "card, 1.0"}}
NOW = datetime.datetime(2026, 12, 10, 12, 0, 0)


def kept(t, row=None, check="unit/windows", now=NOW, tree=TREE, facts=FACTS, needs=None, others=(), **run):
    """Whether the pass of `name` in one earlier run stands for a run of now."""
    m = t.module("tools/gate/reuse.py")
    made = {"run": "20261210-090000", "tree": TREE, "reuse_facts": FACTS, "dirty": False, "mode": "main", "only": None,
            "started": "2026-12-10T09:00:00", "checks": [dict({"check": check, "state": "pass", "passed": True, "detail": "", "log": "x.log"}, **(row or {}))]}
    made["checks"] += list(others)
    made.update(run)
    folder = t.work / "runs" / made["run"]
    folder.mkdir(parents=True)
    (folder / "result.json").write_text(json.dumps(made), encoding="utf-8")
    passes = m.earlier_passes(t.work / "runs", tree, facts, now=now)
    selected = {check} | set(needs or {}) | {o["check"] for o in others}
    play, keep = m.split(selected, needs or {}, passes)
    return check in keep, "played: %s; kept: %s" % (sorted(play), sorted(keep))


def reuse(name, kind, what, **change):
    @probe("reuse." + name, kind, "reuse.earlier_passes, split", what)
    def run(t):
        return kept(t, **change)
    return run


reuse("sound", "good", "the same tree and the same facts, three hours old")
reuse("other-tree", "broken", "the earlier run is of another tree", tree="b" * 40)
reuse("other-driver", "broken", "the graphics driver was changed since", facts={"format": 1, "machine": {"graphics": "card, 2.0"}})
reuse("no-facts", "broken", "a fact of this run could not be read", facts=None)
reuse("dirty", "broken", "the earlier tree had uncommitted changes", dirty=True)
reuse("dirty-unsaid", "broken", "the earlier result does not say whether its tree was clean", dirty=None)
reuse("only", "broken", "the earlier run was of chosen checks (--only)", only=["unit/windows"])
reuse("day-old", "broken", "the earlier run is 25 hours old", now=NOW + datetime.timedelta(hours=22))
reuse("from-tomorrow", "broken", "the earlier run's clock is ahead of now", now=datetime.datetime(2026, 12, 10, 8, 0, 0))
reuse("failed", "broken", "the earlier row failed", row={"state": "fail", "passed": False})
reuse("state-and-passed-differ", "broken", "the earlier row says passed and its state is env", row={"state": "env"})
reuse("flake", "broken", "the earlier pass came at the second try", row={"records": [{"kind": "flake"}]})
reuse("quarantined", "broken", "the earlier row was quarantined", row={"quarantine": 2})
reuse("second-hand", "broken", "the earlier row was itself taken from another run", row={"reused": "20261209-090000"})
reuse("build", "broken", "the Windows build is played in each run", check="build/windows")
reuse("speed", "broken", "a speed figure is measured in each run", check="speed/pc")
reuse("needs-a-played-one", "broken", "the check reads another one that has no pass and is played again", check="pictures/engine", needs={"pictures/engine": ("mods/engine",), "mods/engine": ()})


@probe("reuse.cut-result", "broken", "reuse.earlier_passes", "the earlier result.json ends in its middle")
def cut_result(t):
    m = t.module("tools/gate/reuse.py")
    folder = t.work / "runs" / "one"
    folder.mkdir(parents=True)
    (folder / "result.json").write_text('{"run": "one", "tree": "%s", "checks": [{"check": "unit/windows", "state": "pass", "passed": true}' % TREE, encoding="utf-8")
    return bool(m.earlier_passes(t.work / "runs", TREE, FACTS, now=NOW)), ""


@probe("reuse.newer-failure", "broken", "reuse.earlier_passes", "the check passed at 09:00 and failed at 10:00 on the same tree")
def newer_failure(t):
    later = {"run": "20261210-100000", "tree": TREE, "reuse_facts": FACTS, "dirty": False, "mode": "main", "only": None, "started": "2026-12-10T10:00:00",
             "checks": [{"check": "unit/windows", "state": "fail", "passed": False}]}
    (t.work / "runs" / "later").mkdir(parents=True)
    (t.work / "runs" / "later" / "result.json").write_text(json.dumps(later), encoding="utf-8")
    return kept(t)


# Pictures ----------------------------------------------------------------------------------------------------------------

CARD, DRIVER, SIZE = "NVIDIA Card", "1.0", (64, 36)


def image(path, change=None, size=SIZE):
    from PIL import Image
    w, h = size
    data = bytearray(b for y in range(h) for x in range(w) for b in (x * 3 % 256, y * 7 % 256, (x ^ y) % 256))
    if change:
        data[change[0]] ^= change[1]
    path.parent.mkdir(parents=True, exist_ok=True)
    Image.frombytes("RGB", size, bytes(data)).save(path)
    return path


def judged(t, change=None, size=SIZE, pictures=("title",), tests=("boot",), verdict="pass", driver=DRIVER, declared=None, store=True, complete=True,
           approved=(("boot", "title"),), cut=False):
    m = t.module("tools/gate/pictures.py")
    sha = m.pixel_hash(*m.load_image(image(t.work / "approved.png")))
    if store:
        m.put_in_store(t.work / "store", t.work / "approved.png", sha)
    rows = m.Pictures()
    for test, name in approved:
        rows[("pc", "engine", test, "d3d12", name)] = SIZE + (sha,)
    m.write_manifest(t.work / "approved.tsv", {("pc", "d3d12"): (CARD, DRIVER)}, rows)
    (t.work / "work" / "runs").mkdir(parents=True)
    for test in tests:
        run = t.work / "work" / "runs" / "engine" / test / "d3d12"
        for name in pictures:
            png = image(run / "pictures" / (name + ".png"), change, size)
            if cut:
                png.write_bytes(png.read_bytes()[:-40])
        run.mkdir(parents=True, exist_ok=True)
        (run / "result.json").write_text(json.dumps({"schema": "nebula-harness/1", "test": test, "test_path": "engine/" + test, "renderer": "d3d12", "platform": "windows-x86_64",
                                                     "verdict": verdict, "gpu": '"%s"' % CARD, "driver": driver}), encoding="utf-8")
    changes = None
    if declared:
        changes = t.work / "PICTURES-CHANGE.txt"
        changes.write_text(declared + "\n", encoding="utf-8")
    args = argparse.Namespace(runs=str(t.work / "work"), renderer=None, place="auto", manifest=t.work / "approved.tsv", store=str(t.work / "store"),
                              complete=complete, changes=changes, out=str(t.work / "review"), new_out=None)
    said = io.StringIO()
    with contextlib.redirect_stdout(said):
        try:
            code = m.check(args)
        except (Exception, SystemExit) as error:  # noqa: BLE001 - the gate reads any error as no pass
            return False, "%s: %s" % (type(error).__name__, str(error)[:120])
    return code == 0, " | ".join(said.getvalue().splitlines())[:220]


def picture(name, kind, what, **change):
    @probe("pictures." + name, kind, "pictures.check", what)
    def run(t):
        return judged(t, **change)
    return run


picture("sound", "good", "the approved picture again")
picture("one-step-of-one-pixel", "broken", "one channel of one pixel is off by 1", change=(1000, 1))
picture("other-size", "broken", "the picture has another size", size=(64, 40))
picture("cut", "broken", "the PNG's last 40 bytes are missing", cut=True)
picture("missing", "broken", "the run took no picture, all are asked", pictures=())
picture("test-missing", "broken", "one of two approved tests was never played", approved=(("boot", "title"), ("water", "pool")))


@probe("pictures.no-run", "broken", "gate.picture_result", "there is no run at all, all are asked (the tool says `0 of 0 the same` and exit 0: the gate must not take that for a pass)")
def no_run(t):
    import types
    gate = t.module("tools/gate/gate.py")
    judged(t, tests=())
    (t.work / "runs-engine-d3d12").mkdir()
    g = types.SimpleNamespace(work=t.work, tree=t.tree, level="main", partial=())
    ok, detail, cases, _ = gate.picture_result(g, "engine", "d3d12", "pc", t.work / "pictures.log", keep_new=False)
    return ok and not cases.problem, "%s; %s" % (detail[:100], cases.problem)


picture("other-driver", "broken", "the runs are of another driver than the approved rows", driver="2.0")
picture("failed-run", "broken", "the run that took the picture did not pass (its own check is red: this is the second lock)", verdict="crashed")
picture("not-in-store", "broken", "the pixels differ, and the approved file is not in the store", change=(1000, 1), store=False)
picture("declared-for-another", "broken", "a changed picture, and a declaration for another test", change=(1000, 1),
        declared="engine/water * * * * :: another colour")
picture("declared", "good", "a changed picture that its own line declares", change=(1000, 1), declared="engine/boot title pc d3d12 RMGE01 :: another colour")
