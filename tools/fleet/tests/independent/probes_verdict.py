"""The release verdict (tools/fleet/verdict.py) against a small complete candidate made here: a traced game run on the PC, one on the tablet and one
unit test report. Whole and sound it must be green. Then one thing at a time is wrong, as the six-device plan's rejection list has it and as
this project has seen it, and it must be red. Everything goes through the program's own command line."""
import contextlib
import hashlib
import io
import json
import os
import re
import struct
import time
import zlib

from prove import probe

COMMIT = "ab" * 20
EXE, PAK, APK = "11" * 32, "22" * 32, "33" * 32
PC, TABLET, UNIT = "game/pc/d3d12/shore", "game/tablet/vulkan/shore", "unit/windows"


def digest(data):
    return hashlib.sha256(data).hexdigest()


def png(width, height, seed=1, flat=None, blank_rows=0):
    rows, state = [], seed
    for y in range(height):
        row = bytearray([0])
        for x in range(width):
            state = (state * 1103515245 + 12345) & 0x7FFFFFFF
            row += bytes(flat) if flat else bytes((state >> 8 & 255, state >> 12 & 255, state >> 16 & 255))
        rows.append(bytes(row) if y < height - blank_rows else bytes(len(row)))
    part = lambda kind, data: struct.pack(">I", len(data)) + kind + data + struct.pack(">I", zlib.crc32(kind + data))
    return (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", struct.pack(">IIBBBBB", width, height, 8, 2, 0, 0, 0)) + part(b"IDAT", zlib.compress(b"".join(rows)))
            + part(b"IEND", b""))


def frames(count=240, hz=240.0):
    return [{"present": i, "step": i, "t_ms": 1000.0 + i * 1000.0 / hz, "picture": "p%03d" % i, "camera": "c%03d" % i, "generated": 0} for i in range(count)]


class Candidate:
    def __init__(self, t):
        t.need("tools/fleet/verdict.py")
        self.t, self.m = t, t.module("tools/fleet/verdict.py")
        log = (t.corpus / "rt-water-rings-d3d12.run.txt").read_text(encoding="utf-8").replace("preset high", "preset ultra")
        log = log.replace("[rt] ray tracing started", "[rt] ray tracing started\n[Renderer] internal resolution 1920x1080 -> 320x180")
        traced = {"quality": "ultra", "internal": [320, 180], "upscaler": 0, "aa": 0, "frame_generation": "off"}
        self.cases = [
            {"id": PC, "owner": 3, "runner": "luma_test", "selector": "engine/shore", "target": "goliath", "renderer": "d3d12", "mode": dict(traced), "required": True,
             "needs": [UNIT], "builds": {"Nebula.exe": EXE, "pak": PAK}, "artifacts": ["result.json", "test.json", "run.log", "frames.tsv", "pictures/shore.png"],
             "expect": {"facts": {"adapter": "NVIDIA GeForce RTX 5090", "output": [320, 180]}, "pictures": {"names": ["pictures/shore.png"], "size": [320, 180]},
                        "frames": {"count": 240, "max_gap_ms": 8.4, "rate": 239.0, "camera_moves": True}}},
            {"id": TABLET, "owner": 2, "runner": "luma_test", "selector": "engine/shore", "target": "tablet", "renderer": "vulkan", "mode": {}, "required": True,
             "builds": {"nebula.apk": APK}, "artifacts": ["result.json", "test.json", "run.log"], "expect": {"facts": {"adapter": "Adreno (TM) 740"}}},
            {"id": UNIT, "owner": 1, "runner": "ctest", "selector": "build/windows", "target": "host", "renderer": "", "mode": {}, "required": True,
             "builds": {"tests": EXE}, "artifacts": ["ctest.xml"], "tests": ["galaxy_a_tests", "galaxy_b_tests", "galaxy_c_tests"]},
        ]
        self.require = {"schema": "nebula-require/1", "ids": [UNIT], "cells": [{"target": "goliath", "renderer": "d3d12", "quality": "ultra"}, {"target": "tablet", "renderer": "vulkan"}]}
        harness = {"harness": 1, "test": "shore", "renderer": "d3d12", "verdict": "pass", "kind": "pass", "reason": "", "exit": 0, "frames": 600,
                   "checks": [{"check": "the run ended at its end step", "result": "pass", "actual": 600}], "binaries": {"Nebula.exe": EXE}, "gpu": "x"}
        tablet_log = '[gpu] adapter="Adreno (TM) 740" api=vulkan vendor=0x5143 device=0x43050a01\n[loss] draws-no-material=0\n'
        test = json.dumps({"runner": "1.0", "test": {"harness": 1, "name": "shore", "steps": [{"at": 420, "picture": "shore"}, {"at": 600, "end": True}], "expect": []}})
        names = ["galaxy_a_tests", "galaxy_b_tests", "galaxy_c_tests"]
        self.files = {
            PC: {"result.json": json.dumps(harness), "test.json": test, "run.log": log, "frames.tsv": frames(), "pictures/shore.png": png(320, 180)},
            TABLET: {"result.json": json.dumps(dict(harness, renderer="vulkan", binaries={"nebula.apk": APK})), "test.json": test, "run.log": tablet_log},
            UNIT: {"ctest.xml": '<?xml version="1.0"?>\n<testsuite name="Windows" tests="3" failures="0" disabled="0" skipped="0">\n%s</testsuite>\n'
                   % "".join('<testcase name="%s" classname="%s" time="0.1" status="run"/>\n' % (n, n) for n in names)},
        }
        observed = {PC: {"renderer": "d3d12", "adapter": "NVIDIA GeForce RTX 5090", "output": [320, 180], **traced}, TABLET: {"renderer": "vulkan", "adapter": "Adreno (TM) 740"}, UNIT: {}}
        self.results = {i: {"schema": "nebula-result/1", "id": i, "attempt": "a1-%d" % n, "commit": COMMIT, "dirty": False, "state": "pass", "raw_status": "pass", "exit": 0,
                            "target": self.case(i)["target"], "observed": observed[i], "inputs": dict(self.case(i)["builds"]), "artifacts": {},
                            "spans": {"request": 0.0, "grant": 1.2, "launch": 1.3, "frame_zero": 9.0, "end": 12.0, "released": 12.1, "verdict": 12.4}}
                        for n, i in enumerate((PC, TABLET, UNIT))}
        self.commit, self.after = COMMIT, []

    def case(self, ident):
        return next(c for c in self.cases if c["id"] == ident)

    def folder(self, ident, attempt="a1"):
        return self.t.work / "results" / ident / attempt

    def judge(self):
        """(green, words) of the program's own command line: freeze, the runs, judge."""
        work = self.t.work
        (work / "cases.json").write_text(json.dumps({"schema": "nebula-manifest/1", "candidate": {"commit": self.commit, "dirty": False}, "cases": self.cases}))
        (work / "require.json").write_text(json.dumps(self.require))
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = self.m.main(["freeze", "--manifest", str(work / "cases.json"), "--require", str(work / "require.json"), "--out", str(work / "frozen.json")])
        if code:
            return False, "freeze: exit %s, %s" % (code, err.getvalue().strip()[:150])
        seal = out.getvalue().strip()
        for ident, files in self.files.items():
            folder = self.folder(ident)
            for name, data in files.items():
                if name == "frames.tsv" and isinstance(data, list):
                    names = list(data[0]) if data else ["present"]
                    data = "\t".join(names) + "\n" + "".join("\t".join(str(r[n]) for n in names) + "\n" for r in data)
                data = data.encode() if isinstance(data, str) else data
                path = folder / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.write_bytes(data)
                if name in self.case(ident).get("artifacts", []):
                    self.results[ident]["artifacts"].setdefault(name, digest(data))
            self.results[ident].setdefault("manifest", seal)
            (folder / "nebula-result.json").write_text(json.dumps(self.results[ident]))
        for change in self.after:
            change(self)
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = self.m.main(["judge", "--frozen", str(work / "frozen.json"), "--seal", seal, "--require", str(work / "require.json"), "--results", str(work / "results"),
                                "--out", str(work / "verdict.json")])
        said = [l for l in out.getvalue().splitlines() if l]
        file = json.loads((work / "verdict.json").read_text(encoding="utf-8")) if (work / "verdict.json").is_file() else {}
        green = code == 0 or file.get("verdict") == "green"
        return green, "exit %s: %s" % (code, " | ".join(l[9:140] for l in (said[:2] if not green else said[-1:])))


_sound = {}


def verdict(name, what, change, kind="broken"):
    @probe("verdict." + name, kind, "verdict.py judge", what)
    def run(t):
        if kind == "broken" and t.tree not in _sound:
            # A verdict that refuses the sound candidate refuses everything: no broken one would prove anything.
            import tempfile
            from prove import Tools
            with tempfile.TemporaryDirectory(prefix="prove-", ignore_cleanup_errors=True) as folder:
                import pathlib
                _sound[t.tree] = Candidate(Tools(t.tree, pathlib.Path(folder))).judge()
        if kind == "broken":
            assert _sound[t.tree][0], "the sound candidate is refused, so this proves nothing: " + _sound[t.tree][1]
        c = Candidate(t)
        change(c)
        return c.judge()
    return run


def result(ident, **values):
    return lambda c: c.results[ident].update(values)


def observed(ident, **values):
    """What the result claims of the run, changed; what the log says is left."""
    return lambda c: c.results[ident]["observed"].update(values)


def text(ident, name, old, new):
    def change(c):
        data = c.files[ident][name]
        assert re.search(old, data, re.M), old
        c.files[ident][name] = re.sub(old, lambda m: new, data, flags=re.M)
    return change


def rows(change):
    return lambda c: c.files[PC].update({"frames.tsv": change(c.files[PC]["frames.tsv"])})


def set_each(**values):
    return rows(lambda f: [dict(r, **{k: v(i, r) for k, v in values.items()}) for i, r in enumerate(f)])


def drop_case(ident):
    def change(c):
        c.cases = [x for x in c.cases if x["id"] != ident]
        c.files.pop(ident)
        c.results.pop(ident)
        for x in c.cases:
            x["needs"] = [n for n in x.get("needs", []) if n != ident]
    return change


def edit_case(ident, **values):
    return lambda c: c.case(ident).update(values)


def both(*changes):
    return lambda c: [f(c) for f in changes] and None


def asks(**values):
    """The test's own file, as the runner leaves it beside the result, with other words."""
    return lambda c: c.files[PC].update({"test.json": json.dumps({"runner": "1.0", "test": dict(json.loads(c.files[PC]["test.json"])["test"], **values)})})


def harness_word(ident, **values):
    return lambda c: c.files[ident].update({"result.json": json.dumps(dict(json.loads(c.files[ident]["result.json"]), **values))})


verdict("whole", "the complete and sound candidate", lambda c: None, kind="good")

verdict("started-warm", "the runner's result says that the start had an earlier run's pipeline library (`warm`)", harness_word(PC, warm=True))
verdict("started-cold", "the runner's result says that the start was cold", harness_word(PC, warm=False), kind="good")

# What is missing.
verdict("no-result", "one case has no result", lambda c: c.after.append(lambda c: (c.folder(TABLET) / "nebula-result.json").unlink()))
verdict("suite-item-removed", "the tablet's case was taken out of the cases", drop_case(TABLET))
verdict("no-case", "no case at all", both(drop_case(PC), drop_case(TABLET), drop_case(UNIT)))
verdict("ultra-case-became-high", "the case of the traced preset asks for high now, and ran high", both(
    lambda c: c.case(PC)["mode"].update(quality="high"), observed(PC, quality="high"), text(PC, "run.log", "preset ultra", "preset high")))
verdict("not-required-any-more", "the tablet's case is marked as not required", edit_case(TABLET, required=False))
verdict("same-id-twice", "two cases of one name", lambda c: c.cases.append(dict(c.case(UNIT))))
verdict("second-result", "a failed attempt and a passing one after it", lambda c: c.after.append(lambda c: second(c, "fail")))


def second(c, state):
    folder = c.folder(TABLET, "a0")
    folder.mkdir(parents=True)
    (folder / "nebula-result.json").write_text(json.dumps(dict(c.results[TABLET], attempt="a0", state=state, raw_status=state, exit=1)))


verdict("unknown-state", "the state is a word of no contract", result(TABLET, state="passed", raw_status="passed"))
verdict("raw-fail", "state pass, raw status fail: a failure that was set aside", result(TABLET, raw_status="fail"))
verdict("quarantined", "state pass and quarantine set", result(TABLET, quarantine=True))
verdict("exit-missing", "the result has no exit code", lambda c: c.results[TABLET].pop("exit"))

# Who it is about.
verdict("dirty", "the result is of a tree with changes", result(PC, dirty=True))
verdict("other-commit", "the result is of another commit", result(PC, commit="cd" * 20))
verdict("other-exe", "the program is another file than the candidate's", lambda c: c.results[PC]["inputs"].update({"Nebula.exe": "44" * 32}))
verdict("harness-other-exe", "the result claims the candidate's program, and the harness's own record names another hash", harness_word(PC, binaries={"Nebula.exe": "44" * 32}))
verdict("no-build-named", "a game case names no program at all, and its result has none", both(lambda c: c.case(TABLET).pop("builds"), result(TABLET, inputs={})))
verdict("local-only", "the program is a local_only build (nebula-build/1), and the result says so", result(PC, local_only=True))
verdict("other-day", "the result was made before the cases were frozen", lambda c: c.after.append(
    lambda c: os.utime(c.folder(PC) / "nebula-result.json", (time.time() - 9000,) * 2)))
verdict("other-seal", "the result answers another list of cases", result(PC, manifest="55" * 32))

# What the machine drew.
verdict("log-says-high", "the result claims ultra and the log says high", text(PC, "run.log", "preset ultra", "preset high"))
verdict("log-silent-on-preset", "the result claims ultra and the log names no preset", text(PC, "run.log", r"^\[rt\] parts: .*\n", ""))
verdict("tracer-not-started", "the result claims ultra; the log says that the tracer did not start and names no preset", both(
    text(PC, "run.log", r"^\[rt\] parts: .*\n", ""), text(PC, "run.log", r"^\[rt\] ray tracing started", "[rt] d3d12: not started (this build has no ray tracing shaders for this graphics API); nothing is allocated")))
verdict("other-adapter", "the log names the processor's graphics", text(PC, "run.log", 'adapter="[^"]*"', 'adapter="AMD Radeon(TM) Graphics"'))
verdict("software-adapter-unasked", "a case that names no adapter was drawn by the software adapter", both(
    lambda c: c.case(TABLET)["expect"]["facts"].clear(), observed(TABLET, adapter="llvmpipe"), text(TABLET, "run.log", r'^\[gpu\] adapter=.*$', '[gpu] adapter="llvmpipe (LLVM 19)" software=1')))
verdict("log-of-other-renderer", "the Vulkan case's log is a Direct3D 12 run's", lambda c: c.files[TABLET].update({"run.log": c.files[TABLET]["run.log"].replace("api=vulkan", "api=d3d12")}))
verdict("fallback-aa", "another antialiasing than asked ran (the log)", text(PC, "run.log", "aa=0", "aa=2"))
verdict("lower-resolution", "the log says half of the asked internal resolution", text(PC, "run.log", "-> 320x180", "-> 160x90"))
verdict("preset-changed-in-the-run", "the preset was ultra first and low later", lambda c: c.files[PC].update({"run.log": c.files[PC]["run.log"] + "[rt] parts: preset low sun low\n"}))
verdict("device-lost", "the card was lost in the run", lambda c: c.files[PC].update({"run.log": c.files[PC]["run.log"] + "[Renderer] DEVICE REMOVED reason=0x887a0006\n"}))
verdict("device-lost-other-runner", "the card was lost in a run of another program than luma_test", both(
    edit_case(PC, runner="visual_loop"), lambda c: c.files[PC].update({"run.log": c.files[PC]["run.log"] + "[Renderer] DEVICE REMOVED reason=0x887a0006\n"})))
verdict("harness-failed", "the harness's own result.json says crashed", harness_word(PC, verdict="crashed", kind="fail"))
verdict("harness-failed-check", "the harness says pass and one of its checks failed", harness_word(PC, checks=[{"check": "a", "result": "pass"}, {"check": "b", "result": "fail"}]))

# Evidence.
verdict("log-cut", "run.log ends in its middle: no loss report, no end line", lambda c: c.files[PC].update({"run.log": c.files[PC]["run.log"][:len(c.files[PC]["run.log"]) // 2]}))
verdict("artifact-changed", "run.log is not the file the result was made with", lambda c: c.results[PC]["artifacts"].update({"run.log": "66" * 32}))
verdict("picture-missing", "the asked picture is not there", lambda c: c.after.append(lambda c: (c.folder(PC) / "pictures/shore.png").unlink()))
verdict("picture-cut", "the picture's file is cut", lambda c: c.files[PC].update({"pictures/shore.png": c.files[PC]["pictures/shore.png"][:-40]}))
verdict("picture-clipped", "the lowest 20 rows are black", lambda c: c.files[PC].update({"pictures/shore.png": png(320, 180, blank_rows=20)}))
verdict("picture-clipped-small", "the lowest 6 rows are black", lambda c: c.files[PC].update({"pictures/shore.png": png(320, 180, blank_rows=6)}))
verdict("picture-small", "the picture is of another size", lambda c: c.files[PC].update({"pictures/shore.png": png(160, 90)}))
verdict("picture-old", "a picture of an earlier day, which the case does not list as an artifact", both(
    lambda c: c.case(PC)["artifacts"].remove("pictures/shore.png"),
    lambda c: c.after.append(lambda c: os.utime(c.folder(PC) / "pictures/shore.png", (time.time() - 9000,) * 2))))
verdict("harness-result-old", "the harness's result.json is of an earlier day and the case does not list it", both(
    lambda c: c.case(TABLET).update(artifacts=["run.log", "test.json"]), lambda c: c.after.append(lambda c: os.utime(c.folder(TABLET) / "result.json", (time.time() - 9000,) * 2))))
verdict("no-evidence", "a game case that asks for no artifact, and a result that has none", both(
    edit_case(TABLET, runner="other", artifacts=[], expect={}), lambda c: c.files[TABLET].clear(), lambda c: c.after.append(lambda c: None),
    lambda c: c.files.update({TABLET: {"nothing.txt": "x"}})))

# The unit tests' report.
verdict("unit-failure", "the CTest report has a failed test and the result says pass", text(UNIT, "ctest.xml", '<testcase name="galaxy_b_tests"[^>]*/>',
        '<testcase name="galaxy_b_tests" time="0.1" status="fail"><failure message="Failed"/></testcase>'))
verdict("unit-none", "the CTest report has no test", text(UNIT, "ctest.xml", r"<testcase [^>]*/>\n", ""))
verdict("unit-not-run", "a test is disabled in the CTest report", text(UNIT, "ctest.xml", 'name="galaxy_c_tests"([^>]*)status="run"', 'name="galaxy_c_tests" status="disabled"'))

# The pictures shown over time.
verdict("last-frame-dropped", "the last shown picture is missing", rows(lambda f: f[:-1]))
verdict("frame-missing", "one picture in the middle is missing", rows(lambda f: f[:100] + f[101:]))
verdict("same-picture-twice", "each picture is shown twice: 240 shown, 120 different", set_each(picture=lambda i, r: "p%03d" % (i // 2), step=lambda i, r: i // 2, camera=lambda i, r: "c%03d" % (i // 2)))
verdict("generated-unasked", "every second picture is a generated one", set_each(generated=lambda i, r: i % 2))
verdict("generated-hidden", "every second picture is a generated one that its row does not say: its step is the one before", set_each(step=lambda i, r: i // 2))
verdict("camera-frozen", "the camera stands still in a moving shot", set_each(camera=lambda i, r: "c"))
verdict("camera-frozen-in-the-middle", "the camera stands still for 20 pictures", set_each(camera=lambda i, r: "c%03d" % (100 if 100 <= i < 120 else i)))
verdict("time-gap", "40 ms without a picture", set_each(t_ms=lambda i, r: r["t_ms"] + (40 if i > 120 else 0)))
verdict("time-backwards", "a time runs back", set_each(t_ms=lambda i, r: r["t_ms"] - (20 if i == 120 else 0)))
verdict("frames-empty", "frames.tsv holds its heading alone", lambda c: c.files[PC].update({"frames.tsv": "present\tstep\tt_ms\tpicture\tcamera\tgenerated\n"}))

# The release's own list.
verdict("require-asks-nothing", "the release's list is one cell with nothing in it", both(lambda c: c.require.update(ids=[], cells=[{}]), drop_case(TABLET)))
verdict("spans-impossible", "the run ended before it was started", lambda c: c.results[PC]["spans"].update(end=0.5))


# Sound results that must not be refused.
def harness_alone(name, what, change):
    @probe("verdict.harness." + name, "good", "verdict.py harness", what)
    def run(t):
        c = Candidate(t)
        change(c)
        folder = t.work / "one"
        folder.mkdir()
        for n in ("result.json", "run.log", "test.json"):
            (folder / n).write_text(c.files[PC][n], encoding="utf-8")
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = c.m.main(["harness", str(folder / "result.json")])
        return code == 0, "exit %s: %s" % (code, out.getvalue().strip().splitlines()[0][:150])
    return run


harness_alone("device-lost-on-purpose", "tests/engine/device-lost: the test takes the card away itself (lose_device), and passed",
              lambda c: (harness_word(PC, test="device-lost")(c), asks(steps=[{"at": 300, "lose_device": True}, {"at": 600, "end": True}])(c), c.files[PC].update({"run.log": c.files[PC]["run.log"] + "[Renderer] DEVICE REMOVED reason=0x887a0005\n"})))
harness_alone("crash-on-purpose", "tests/mods aftercrash/6701-start-crash: the test must end in a crash (exit 4, no frame drawn), and passed",
              both(harness_word(PC, test="6701-start-crash", exit=4, frames=None, checks=[{"check": "the game ended in a crash before its end step", "result": "pass"}]),
                   asks(ends="crash", steps=[{"end": True}])))
