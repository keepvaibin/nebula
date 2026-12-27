"""harness_rt_probe_controls_test.py: faults handed to tools/rt_verify/rt_probe.py in logs that the game's own printf formats make.

    python -X utf8 -I tools/lumacore/tests/harness_rt_probe_controls_test.py [RUN.LOG ...]

Nothing here uses the probe's patterns: a log is written from the format strings in runtime/src/render/core/rt_glue.cpp and rt_walk.cpp, so a
line the game writes another way than the probe reads is red here (A4-84: the drawn water, the largest item, was left out of every answer).
Each whole log must be answered, and each log with one fact changed must be refused. With RUN.LOGs of real census runs: the same faults in those.
Exit 0 when every case holds.
"""
import importlib.util
import pathlib
import re
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
spec = importlib.util.spec_from_file_location("rt_probe", TREE / "tools" / "rt_verify" / "rt_probe.py")
probe = importlib.util.module_from_spec(spec)
spec.loader.exec_module(probe)
problems = []


def check(ok, what):
    print("%s  %s" % ("holds" if ok else "FAILS", what))
    problems.extend([] if ok else [what])


def formats(name):
    """Every C string of a source, with neighbours joined as the compiler joins them."""
    text = re.sub(r'"\s*\n\s*"', "", (TREE / "runtime" / "src" / "render" / "core" / name).read_text(encoding="utf-8"))
    return [m.replace("\\n", "\n").replace('\\"', '"') for m in re.findall(r'"((?:[^"\\\n]|\\.)*)"', text)]


def the(found, part):
    hits = [f for f in found if part in f]
    assert len(hits) == 1, "%d format strings with %r" % (len(hits), part)
    return hits[0]


def said(form, *values):
    """`form` with the values in their order, and 0 for every one after them."""
    left = list(values)

    def one(m):
        kind = m.group(2)
        value = left.pop(0) if left else "" if kind == "s" else 0
        return ("%" + m.group(1) + ("d" if kind == "u" else kind)) % value
    return re.sub(r"%([0-9.]*)(?:ll|z|l)?([uXxfgsd])", one, form)


def no_answer(read, log):
    try:
        read(probe.checked(log))
    except probe.NoAnswer:
        return True
    return False


def without(log, number):
    """The log with its last item line but `number` taken out."""
    lines = log.splitlines(keepends=True)
    at = [i for i, l in enumerate(lines) if l.startswith("[rt]   item ")][-1 - number]
    return "".join(lines[:at] + lines[at + 1:])


glue, walk = formats("rt_glue.cpp"), formats("rt_walk.cpp")
HEAD, ITEM, SUMMARY = the(glue, "items on screen ("), the(glue, "[rt]   item %u"), the(glue, "passes (%u refused)")
NONE, WATER = the(glue, "(no item: "), the(glue, " [sea kind %u")
STARTED = the(glue, "[rt] ray tracing started")
# What the game names a draw of its own code (rt_glue.cpp: std::string name = site_water ? "code-drawn water" : ...), with spaces and commas in it.
DRAWN = sorted({f for f in glue if f.startswith("code-drawn ") and len(f) < 40})
NAMES = ["code-drawn water" + said(WATER), *(d + said(WATER) for d in DRAWN if d != "code-drawn water"), "stone_v(4) (set 3, 2 lights, unlit) [record, values live]", NONE, "?"]


def summary(frame, scene="built", passes=38, refused=0):
    return said(SUMMARY, frame, 396, 79, 0, scene, passes, refused, "applied")


def census(frame, names):
    return said(HEAD, frame, 1280, 720, len(names)) + "".join(said(ITEM, n + 1, 900 - n, 640, 360, name) for n, name in enumerate(names))


whole = STARTED + summary(21, "none", 0) + census(32, NAMES[:2]) + summary(321) + census(352, NAMES)
try:
    got = probe.materials(probe.checked(whole))
except probe.NoAnswer as no:
    check(False, "a whole log is answered: %s" % no)
    got = {"items": [{"material": ""}], "frame": 0}
check(len(got["items"]) == len(NAMES) and got["frame"] == 352, "every item the game can name is in the answer: %s" % [r["material"] for r in got["items"]])
check(got["items"][0] == {"material": "code-drawn water", "pixels": 900, "at": [640, 360], "item": 1}, "the drawn water is, with its pixels")
for n in range(len(NAMES)):
    check(no_answer(probe.materials, without(whole, n)), "the census without its line of %r" % NAMES[-1 - n].split(" [")[0])
check(no_answer(probe.materials, STARTED + summary(321) + census(352, NAMES) + said(HEAD, 384, 1280, 720, 4)), "a newer census of which only the first line came")
check(no_answer(probe.materials, whole[:-3]), "a log cut inside its last line")
for n in (1, 2, 38):
    check(no_answer(probe.materials, whole.replace("38 passes (0 refused)", "%d passes (%d refused)" % (38 - n, n))), "%d passes refused" % n)
check(no_answer(probe.materials, STARTED + summary(321, refused=1) + summary(621) + census(640, NAMES)), "a pass refused early and none later")
check(no_answer(probe.materials, STARTED + summary(321) + summary(621, "none", 0) + census(640, NAMES)), "a scene that was built and then was not")
check(no_answer(probe.materials, STARTED + census(640, NAMES)), "a log in which nobody says that the passes ran")
for part, values in (("the driver refused its pipeline", ()),):
    backend = (TREE / "runtime" / "src" / "render" / "rt" / "rt_backend_d3d12.cpp").read_text(encoding="utf-8")
    line = next(m for m in re.findall(r'"(\[rt\] pass %u[^"]*)"', backend) if part in m).replace("\\n", "\n")
    check(no_answer(probe.materials, whole + said(line, 12, 0x80070057)), "a pipeline the driver refused, told between two summaries")
for part in ("the setting is turned on again (the tracer gave up)", "could not all be recorded", "no pass could be recorded", "did not start the tracer"):
    line = next(f for f in glue + walk if part in f)
    check(no_answer(probe.materials, whole + "[rt] ray tracing is off" * ("gave up" in part) + "[rt] " * (not line.startswith("[rt]") and "gave up" not in part) + line.rstrip("\n") + "\n"),
          "the game's words %r" % part)

given = sys.argv[1:]
if "--work" in given:     # the gate gives every self-test a folder; this one writes nothing
    at = given.index("--work")
    del given[at:at + 2]
for path in given:
    log = pathlib.Path(path).read_text(encoding="utf-8", errors="replace")
    items = probe.materials(probe.checked(log))["items"]
    missed = [n for n in range(len(items)) if not no_answer(probe.materials, without(log, n))]
    check(items and not missed, "%s: %d items; each of its %d lines taken out, one at a time, is refused" % (pathlib.Path(path).parent.parent.name, len(items), len(items)))
print("harness_rt_probe_controls: %s" % ("holds" if not problems else "FAILS: %d" % len(problems)))
sys.exit(1 if problems else 0)
