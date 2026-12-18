#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
"""verdict_test.py: one small whole release that is green, and every way it was seen or could be made to lie, each of which is red.

Each fault changes one thing of the green release and names the words its reason must hold, so a fault that is red for another reason
than its own is a failed test. `python -X utf8 -I tools/fleet/tests/verdict_test.py`
"""
import contextlib
import copy
import io
import json
import os
import pathlib
import shutil
import sys
import tempfile
import unittest
import zlib

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import verdict  # noqa: E402

COMMIT, EXE, PAK = "ab" * 20, "cd" * 32, "ef" * 32
SIZE = (64, 36)
LOG = ('[gpu] adapter="NVIDIA GeForce RTX 5090" vram-mb=32187 software=0 vendor=0x10de\n[post-process] aa=2 smaa-quality=2 upscaler=0 sharpness=0\n'
       "[Renderer] internal resolution 1280x720 -> 64x36\n[rt] parts: preset ultra sun ultra\n[   83.578] host: the game ended\n")


def png(width, height, colour, depth=8, rows=None, pack=zlib.compress):
    def part(kind, data):
        return len(data).to_bytes(4, "big") + kind + data + zlib.crc32(kind + data).to_bytes(4, "big")
    lines = b"".join(b"\0" + b"".join(bytes(colour(x, y)) for x in range(width)) for y in range(rows or height))
    return (b"\x89PNG\r\n\x1a\n" + part(b"IHDR", width.to_bytes(4, "big") + height.to_bytes(4, "big") + bytes([depth, 2, 0, 0, 0]))
            + part(b"IDAT", pack(lines)) + part(b"IEND", b""))


def scene(x, y):
    return x * 3 % 256, y * 5 % 256, (x + y) % 256


def frames(**change):
    """240 different pictures a second over one second, the camera moving."""
    rows = [{"present": n, "step": n, "t_ms": n * 1000 / 240, "picture": "p%d" % n, "camera": "c%d" % n, "generated": 0} for n in range(241)]
    for r in rows:
        for name, of in change.items():
            r[name] = of(r["present"])
    return rows


def table(rows):
    return "\t".join(verdict.FRAMES) + "\n" + "".join("\t".join(str(r[c]) for c in verdict.FRAMES) + "\n" for r in rows)


def game(renderer):
    return {"id": "shore/" + renderer, "target": "pc", "renderer": renderer, "runner": "luma_test", "selector": "rt/shore", "required": True,
            "mode": {"quality": "ultra", "aa": 2, "frame_generation": "off"}, "builds": {"Nebula.exe": EXE, "game.pak": PAK}, "needs": ["unit"],
            "artifacts": ["run.log", "result.json", "test.json", "shore.png", "frames.tsv"],
            "expect": {"facts": {"adapter": "NVIDIA GeForce RTX 5090", "internal": [64, 36], "pack": "r12"},
                       "pictures": {"names": ["shore.png"], "size": list(SIZE)},
                       "frames": {"count": 241, "max_gap_ms": 8, "rate": 239, "camera_moves": True}}}


class Release:
    def __init__(self, root):
        self.root = pathlib.Path(root)
        self.manifest = {"schema": verdict.MANIFEST, "candidate": {"commit": COMMIT, "dirty": False},
                         "cases": [{"id": "unit", "target": "host", "runner": "ctest", "selector": "unit", "required": True, "tests": ["a", "b"],
                          "artifacts": ["ctest.xml"]},
                                   game("d3d12"), game("vulkan")]}
        self.require = {"schema": verdict.REQUIRE, "ids": ["unit", "shore/d3d12"],
                        "cells": [{"renderer": "vulkan", "pack": "r12"}, {"renderer": "d3d12", "quality": "ultra"}]}
        self.results = self.root / "results"

    def freeze(self):
        for name in ("manifest", "require"):
            (self.root / (name + ".json")).write_text(json.dumps(getattr(self, name)))
        out, err = io.StringIO(), io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(err):
            code = verdict.main(["freeze", "--manifest", str(self.root / "manifest.json"), "--require", str(self.root / "require.json"), "--out",
                                 str(self.root / "frozen.json")])
        self.seal, self.said = out.getvalue().strip(), err.getvalue()
        return code

    def play(self):
        for case in json.loads(json.dumps(self.manifest["cases"])):
            folder = self.results / case["id"].replace("/", "-")
            folder.mkdir(parents=True)
            observed = {}
            if case["target"] == "host":
                (folder / "ctest.xml").write_text('<testsuite><testcase name="a" status="run"/><testcase name="b" status="run"/></testsuite>')
            else:
                (folder / "run.log").write_text(LOG)
                (folder / "shore.png").write_bytes(png(*SIZE, scene))
                (folder / "test.json").write_text(json.dumps({"runner": "1.0", "test": {"name": "shore", "steps": [{"at": 241, "end": True}]}}))
                (folder / "frames.tsv").write_text(table(frames()))
                (folder / "result.json").write_text(json.dumps({
                    "test": "shore", "renderer": case["renderer"], "verdict": "pass", "kind": "pass", "reason": "", "exit": 0, "frames": 241,
                    "checks": [{"check": "the run ended at its end step", "result": "pass"}], "binaries": {"Nebula.exe": EXE}}))
                observed = {"renderer": case["renderer"], "frame_generation": "off", "pack": "r12"}
            self.sign(folder, {"schema": verdict.RESULT, "id": case["id"], "attempt": case["id"] + "-1", "manifest": self.seal, "commit": COMMIT,
                               "dirty": False, "state": "pass", "raw_status": "pass", "exit": 0, "target": case["target"], "observed": observed,
                               "spans": {"request": 0.0, "launch": 1.0, "end": 9.0}, "inputs": case.get("builds", {}),
                               "artifacts": {n: "" for n in case["artifacts"]}})

    def sign(self, folder, r):
        r["artifacts"] = {n: verdict.sha(folder / n) for n in r["artifacts"] if (folder / n).exists()}
        (folder / "nebula-result.json").write_text(json.dumps(r))

    def edit(self, name, change):
        path = self.results / name / "nebula-result.json"
        r = json.loads(path.read_text())
        change(r)
        path.write_text(json.dumps(r))

    def drop(self, name, span):
        self.edit(name, lambda r: r["spans"].pop(span))

    def unname(self, name, file):
        self.edit(name, lambda r: r["artifacts"].pop(file))

    def change(self, name, resign=True, **values):
        folder = self.results / name
        r = json.loads((folder / "nebula-result.json").read_text())
        for key, value in values.items():
            r[key] = {**r[key], **value} if isinstance(value, dict) else value
        self.sign(folder, r) if resign else (folder / "nebula-result.json").write_text(json.dumps(r))

    def harness(self, name, **values):
        path = self.results / name / "result.json"
        path.write_text(json.dumps({**json.loads(path.read_text()), **values}))
        self.change(name)

    def put(self, name, file, data):
        path = self.results / name / file
        path.write_bytes(data) if isinstance(data, bytes) else path.write_text(data)
        self.change(name)

    def judge(self):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            code = verdict.main(["judge", "--frozen", str(self.root / "frozen.json"), "--seal", self.seal, "--require",
                                 str(self.root / "require.json"), "--results", str(self.results), "--out", str(self.root / "verdict.json")])
        said = json.loads((self.root / "verdict.json").read_text()) if (self.root / "verdict.json").exists() else {}
        return code, " | ".join(w for r in said.get("red", []) for w in r["why"]), said


D3D, VK = "shore-d3d12", "shore-vulkan"
# Before the cases are frozen: freeze itself must refuse.
BEFORE = {
    "a tree with changes": (lambda r: r.manifest["candidate"].update(dirty=True), "not a clean commit"),
    "a short commit": (lambda r: r.manifest["candidate"].update(commit="abab"), "whole commit"),
    "an empty set": (lambda r: r.manifest.update(cases=[]), "there is no case"),
    "a list that asks for nothing": (lambda r: r.require.update(ids=[], cells=[]), "asks for nothing"),
    "a suite item taken out": (lambda r: r.manifest["cases"].pop(1), "shore/d3d12: the release asks for it"),
    "an item made optional": (lambda r: r.manifest["cases"][0].update(required=False), "unit: the release asks for it"),
    "a renderer taken out": (lambda r: r.manifest["cases"].pop(2), "no required case of the kind"),
    "the r12 pack taken out": (lambda r: [c["expect"]["facts"].update(pack="r11") for c in r.manifest["cases"][1:]], '"pack": "r12"'),
    "one name twice": (lambda r: r.manifest["cases"].append(copy.deepcopy(r.manifest["cases"][1])), "more than one case"),
    "a pack named by a prefix": (lambda r: r.manifest["cases"][1]["builds"].update({"game.pak": PAK[:16]}), "whole SHA-256"),
    "a list of another form": (lambda r: r.require.update(schema="nebula-require/0"), "of another form"),
    "cases of another form": (lambda r: r.manifest.update(schema="x"), "of another form"),
    "a case with no target": (lambda r: r.manifest["cases"][1].update(target=""), "shore/d3d12: no target"),
    "a case with no runner": (lambda r: r.manifest["cases"][1].pop("runner"), "shore/d3d12: no runner"),
    "a case with no renderer": (lambda r: r.manifest["cases"][1].pop("renderer"), "shore/d3d12: no renderer"),
    "a case asked no times": (lambda r: r.manifest["cases"][1].update(runs=0), "runs is not a count"),
    "a case asked some times": (lambda r: r.manifest["cases"][1].update(runs="1"), "runs is not a count"),
    "a runner nobody reads": (lambda r: r.manifest["cases"][1].update(runner="gate"), "reads no runner gate"),
    "evidence not listed": (lambda r: r.manifest["cases"][1]["artifacts"].remove("shore.png"), "does not list shore.png"),
    "frames not listed": (lambda r: r.manifest["cases"][1]["artifacts"].remove("frames.tsv"), "does not list frames.tsv"),
    "the harness's result not listed": (lambda r: r.manifest["cases"][1]["artifacts"].remove("result.json"), "does not list result.json"),
    "unit tests with no report": (lambda r: r.manifest["cases"][0].update(artifacts=["x"]), "does not list ctest.xml"),
    "no evidence": (lambda r: r.manifest["cases"].append({"id": "x", "target": "host", "runner": "command", "required": True}), "does not list anything"),
    "unit tests with no names": (lambda r: r.manifest["cases"][0].pop("tests"), "it names no test"),
    "a game with no program": (lambda r: r.manifest["cases"][1].pop("builds"), "it names no program"),
    "a game with no adapter": (lambda r: r.manifest["cases"][1]["expect"]["facts"].pop("adapter"), "it names no adapter"),
    "a cell that asks for nothing": (lambda r: r.require["cells"].append({}), "asks for nothing"),
    "a need that is no case": (lambda r: r.manifest["cases"][1].update(needs=["gone"]), "which is no case"),
}
# After a whole green play.
AFTER = {
    "a result that is missing": (lambda r: shutil.rmtree(r.results / VK), "0 results, 1 asked"),
    "a test that failed": (lambda r: r.change(D3D, state="fail", raw_status="fail"), "state fail"),
    "a failure under a pass word": (lambda r: r.change(D3D, raw_status="fail"), "raw status fail"),
    "a failure set aside": (lambda r: r.change(D3D, quarantine=["ran fail"]), "quarantine is set"),
    "a stress failure": (lambda r: r.change(D3D, state="stress"), "state stress"),
    "a word nobody knows": (lambda r: r.change(D3D, state="mostly"), "state mostly"),
    "an exit that is not 0": (lambda r: r.change(D3D, exit=3), "exit 3"),
    "an exit nobody saw": (lambda r: r.change(D3D, exit=None), "exit None"),
    "a pass after a failure": (lambda r: (shutil.copytree(r.results / D3D, r.results / "again"), r.change("again", attempt="2"),
                                          r.change(D3D, state="fail", raw_status="fail")), "2 results, 1 asked"),
    "one result twice": (lambda r: shutil.copytree(r.results / D3D, r.results / "copy"), "two results name one attempt"),
    "a result of no case": (lambda r: (shutil.copytree(r.results / D3D, r.results / "x"), r.change("x", id="shore/d3d11")), "which is no case"),
    "another commit": (lambda r: r.change(D3D, commit="12" * 20), "it was made from 1212"),
    "a build with changes": (lambda r: r.change(D3D, dirty=True), "not a clean commit"),
    "a result of another list": (lambda r: r.change(D3D, manifest="00" * 32), "answers another list"),
    "an old result": (lambda r: os.utime(r.results / D3D / "nebula-result.json", (1e9, 1e9)), "older than the list"),
    "old evidence": (lambda r: os.utime(r.results / D3D / "shore.png", (1e9, 1e9)), "shore.png is older"),
    "a pack of the same beginning": (lambda r: r.change(D3D, inputs={"game.pak": PAK[:60] + "0000"}), "game.pak is another file"),
    "evidence changed later": (lambda r: (r.results / D3D / "run.log").write_text(LOG + "x"), "not the file the result was made with"),
    "evidence that is gone": (lambda r: (r.results / D3D / "run.log").unlink(), "run.log is not there"),
    "empty evidence": (lambda r: r.put(D3D, "run.log", ""), "run.log is not there or is empty"),
    "half a result": (lambda r: (r.results / D3D / "nebula-result.json").write_text('{"schema": "nebula-res'), "cannot be read"),
    "a number that is none": (lambda r: r.change(D3D, resign=False, spans={"end": float("nan")}), "which is no number"),
    "a number too large": (lambda r: (r.results / D3D / "nebula-result.json").write_text(
        (r.results / D3D / "nebula-result.json").read_text().replace("9.0", "1e999")), "which is no number"),
    "the cases changed later": (lambda r: (r.root / "frozen.json").write_text((r.root / "frozen.json").read_text() + " "), "changed after it was frozen"),
    "another machine": (lambda r: r.change(D3D, target="tablet"), "ran on tablet, not pc"),
    "the wrong adapter": (lambda r: r.put(D3D, "run.log", LOG.replace("NVIDIA GeForce RTX 5090", "Microsoft Basic Render Driver")), "adapter is"),
    "another renderer": (lambda r: r.change(VK, observed={"renderer": "d3d12"}), "renderer is"),
    "High in the place of Ultra": (lambda r: r.put(D3D, "run.log", LOG.replace("preset ultra", "preset high")), 'quality is "high", "ultra" asked'),
    "Ultra that fell to High": (lambda r: r.put(D3D, "run.log", LOG + "[rt] parts: preset high sun high\n"), "quality is"),
    "the fallback smoothing": (lambda r: r.put(D3D, "run.log", LOG.replace("aa=2", "aa=1")), "aa is 1, 2 asked"),
    "a smaller picture made large": (lambda r: r.put(D3D, "run.log", LOG.replace("-> 64x36", "-> 32x18")), "internal is [32, 18]"),
    "a mode nobody observed": (lambda r: r.put(D3D, "run.log", LOG.replace("[rt] parts", "[xx] parts")), "quality was not observed"),
    "a fact of another type": (lambda r: r.change(D3D, observed={"pack": ["r12"]}), "pack is"),
    "a failure before the launch": (lambda r: (shutil.copytree(r.results / D3D, r.results / "x"), r.change("x", attempt="0", state="fail"),
                                               r.drop("x", "launch")), "2 results, 1 asked"),
    "an attempt of no name": (lambda r: r.change(D3D, attempt=""), "or one names none"),
    "a result of another form": (lambda r: r.change(D3D, schema="nebula-result/0"), "of another form"),
    "a result that is a list": (lambda r: (r.results / D3D / "nebula-result.json").write_text("[]"), "is not an object"),
    "a key given twice": (lambda r: (r.results / D3D / "nebula-result.json").write_text(
        (r.results / D3D / "nebula-result.json").read_text().replace('"exit": 0', '"exit": 1, "exit": 0')), "gives a key twice"),
    "a result of wrong parts": (lambda r: r.change(D3D, spans=[1]), "not of the form"),
    "a time before the start": (lambda r: r.change(D3D, spans={"end": -1.0}), "a time in spans"),
    "a time in words": (lambda r: r.change(D3D, spans={"end": "9"}), "a time in spans"),
    "evidence the result does not name": (lambda r: r.unname(D3D, "run.log"), "run.log is not in the result"),
    "the game ended badly": (lambda r: r.harness(D3D, exit=1), "the game ended with 1"),
    "no frame drawn": (lambda r: r.harness(D3D, frames=0), "drew no frame"),
    "no program named": (lambda r: r.harness(D3D, binaries={}), "names no program"),
    "a harness kind": (lambda r: r.harness(D3D, kind="tool"), "the harness says pass (tool)"),
    "a harness word": (lambda r: r.harness(D3D, verdict="fail"), "the harness says fail (pass)"),
    "the harness on another renderer": (lambda r: r.harness(D3D, renderer="vulkan"), "it ran on vulkan"),
    "a picture that is none": (lambda r: r.put(D3D, "shore.png", b"P6 64 36"), "is not a PNG"),
    "a picture of 16 bits": (lambda r: r.put(D3D, "shore.png", png(*SIZE, scene, depth=16)), "does not read"),
    "a picture with rows missing": (lambda r: r.put(D3D, "shore.png", png(*SIZE, scene, rows=30)), "bytes of pixels for a size"),
    "a picture not packed": (lambda r: r.put(D3D, "shore.png", png(*SIZE, scene, pack=lambda b: b)), "damaged pixels"),
    "rows of pictures of other columns": (lambda r: r.put(D3D, "frames.tsv", table(frames()).replace("t_ms", "time")), "other columns"),
    "a unit test that failed": (lambda r: r.put("unit", "ctest.xml", '<t><testcase name="a" status="run"/><testcase name="b" status="fail"/></t>'), "b: fail"),
    "a unit test that is gone": (lambda r: r.put("unit", "ctest.xml", '<t><testcase name="a" status="run"/></t>'), "b: it is not in the report"),
    "a claim the log does not state": (lambda r: (r.put(D3D, "run.log", LOG.replace("[rt] parts", "[rt] d3d12: not started")),
                                                  r.change(D3D, observed={"quality": "ultra"})), "quality was not observed"),
    "a program for a card": (lambda r: r.put(D3D, "run.log", LOG.replace("software=0", "software=1")), "not a graphics card"),
    "the log of another renderer": (lambda r: r.put(D3D, "run.log", LOG + "[rt] caps vulkan: ray-queries=1\n"), 'renderer is "vulkan"'),
    "the harness ran another program": (lambda r: r.harness(D3D, binaries={"Nebula.exe": "00" * 32}), "another Nebula.exe than the candidate's"),
    "a build for this PC only": (lambda r: r.change(D3D, local_only=True), "local_only is set"),
    "work that was left behind": (lambda r: r.change(D3D, outlived=["x.exe 4"]), "outlived is set"),
    "times that run backwards": (lambda r: r.change(D3D, spans={"end": 0.5}), "run backwards"),
    "a warm start": (lambda r: r.harness(D3D, warm=True), "cold start"),
    "a log cut in its middle": (lambda r: r.put(D3D, "run.log", LOG.split("[   83")[0]), "stops before the game's own last line"),
    "a lost device": (lambda r: r.put(D3D, "run.log", LOG + "[d3d12] DEVICE REMOVED 0x887a0006\n"), "device was lost"),
    "no test controller": (lambda r: r.harness(D3D, checks=[]), "made no check"),
    "a failed check in a pass": (lambda r: r.harness(D3D, checks=[{"check": "c", "result": "fail"}]), "check failed: c"),
    "a setup that failed": (lambda r: r.harness(D3D, verdict="setup-failed", kind="tool"), "the harness says setup-failed"),
    "the harness played again": (lambda r: r.harness(D3D, retried={"verdict": "harness-error"}), "played again"),
    "another test's result": (lambda r: r.harness(D3D, test="pipe"), "it is the test pipe"),
    "a cut picture": (lambda r: r.put(D3D, "shore.png", png(*SIZE, scene)[:-30]), "cut short or damaged"),
    "a damaged picture": (lambda r: r.put(D3D, "shore.png", png(*SIZE, scene).replace(b"IDATx", b"IDATy")), "cut short or damaged"),
    "a smaller picture": (lambda r: r.put(D3D, "shore.png", png(32, 18, scene)), "is 32 x 18"),
    "a clipped view": (lambda r: r.put(D3D, "shore.png", png(*SIZE, lambda x, y: scene(x, y) if y < 28 else (0, 0, 0))), "along its bottom edge"),
    "a black picture": (lambda r: r.put(D3D, "shore.png", png(*SIZE, lambda x, y: (0, 0, 0))), "one flat colour"),
    "the last picture dropped": (lambda r: r.put(D3D, "frames.tsv", table(frames()[:-1])), "240 pictures were shown, 241 asked"),
    "a picture dropped within": (lambda r: r.put(D3D, "frames.tsv", table(frames(present=lambda n: n + (n > 100)))), "missing from frames.tsv"),
    "a pause": (lambda r: r.put(D3D, "frames.tsv", table(frames(t_ms=lambda n: n * 1000 / 240 + 20 * (n > 100)))), "without a picture"),
    "time that stands": (lambda r: r.put(D3D, "frames.tsv", table(frames(t_ms=lambda n: 5.0))), "time stands still"),
    "a time that is none": (lambda r: r.put(D3D, "frames.tsv", table(frames(t_ms=lambda n: "nan"))), "is no number"),
    "each picture shown twice": (lambda r: r.put(D3D, "frames.tsv", table(frames(
        picture=lambda n: "p%d" % (n // 2), step=lambda n: n // 2, camera=lambda n: "c%d" % (n // 2)))), "120.0 different pictures a second"),
    "twice with another hash": (lambda r: r.put(D3D, "frames.tsv", table(frames(step=lambda n: n // 2, camera=lambda n: "c%d" % (n // 2)))),
                                "120.0 different pictures a second"),
    "generated pictures named": (lambda r: r.put(D3D, "frames.tsv", table(frames(generated=lambda n: n % 2))), "generated ones"),
    "a camera that stands": (lambda r: r.put(D3D, "frames.tsv", table(frames(camera=lambda n: "c"))), "the camera stands still"),
    "no rows of pictures": (lambda r: r.put(D3D, "frames.tsv", "\t".join(verdict.FRAMES) + "\n"), "0 pictures were shown"),
    "what it needs failed": (lambda r: r.change("unit", exit=8), "what it needs is not green"),
}


class Judged(unittest.TestCase):
    def test_rt_mode_is_what_ran(self):
        """The mode the log says ran is the fact: a path traced run that fell back to Ultra reads ultra; no mode line, no fact."""
        fell = LOG + "[rt] mode: asked path_traced, runs ultra (integrator real-time): this renderer does not path trace, Ultra runs\n"
        ran = LOG + "[rt] mode: asked path_traced, runs path_traced (integrator path)\n"
        self.assertEqual(verdict.log_facts(fell)["rt_mode"], "ultra")
        self.assertEqual(verdict.log_facts(ran)["rt_mode"], "path_traced")
        self.assertNotIn("rt_mode", verdict.log_facts(LOG))
        self.assertEqual(verdict.log_facts(ran + fell.splitlines()[-1] + "\n")["rt_mode"], {"changed": ["path_traced", "ultra"]})

    def setUp(self):
        folder = tempfile.TemporaryDirectory(prefix="verdict-test-")
        self.addCleanup(folder.cleanup)
        self.release = Release(folder.name)

    def played(self):
        self.assertEqual(self.release.freeze(), 0, self.release.said)
        self.release.play()

    def test_a_whole_release_is_green(self):
        self.played()
        self.assertEqual(self.release.judge()[:2], (0, ""))

    def test_a_tablet_that_was_away_first_is_set_aside(self):
        self.played()
        shutil.copytree(self.release.results / D3D, self.release.results / "away")
        self.release.change("away", attempt="0", state="env")
        path = self.release.results / "away" / "nebula-result.json"
        r = json.loads(path.read_text())
        self.assertEqual(self.release.judge()[0], 1)        # it had started the game: it counts
        del r["spans"]["launch"]
        path.write_text(json.dumps(r))
        code, why, said = self.release.judge()
        self.assertEqual((code, why, said["rows"][1]["set_aside"]), (0, "", [["away", "env"]]))

    def test_what_a_test_asks_of_its_own_end(self):
        """A crash, a lost card and an end before the first picture are right only where the test itself asks for them."""
        self.played()
        steps = [{"at": 241, "end": True}]
        for test, harness, log, green in (
                ({"ends": "crash", "steps": steps}, {"exit": 4}, LOG, True), ({"ends": "crash", "steps": steps}, {"exit": 0}, LOG, False),
                ({"steps": steps}, {"exit": 4}, LOG, False), ({"steps": [{"at": 9, "lose_device": True}, *steps]}, {}, LOG + "DEVICE REMOVED\n", True),
                ({"steps": [{"after": {"fact": "x"}, "end": True}]}, {"frames": 0}, LOG, True), ({"steps": steps}, {"frames": 0}, LOG, False)):
            self.release.put(D3D, "test.json", json.dumps({"runner": "1.0", "test": test}))
            self.release.put(D3D, "run.log", log)
            self.release.harness(D3D, **{"exit": 0, "frames": 241, **harness})
            self.assertEqual(self.release.judge()[0], 0 if green else 1, (test, harness))

    def test_an_earlier_verdict_never_stands_for_this_one(self):
        self.played()
        self.assertEqual(self.release.judge()[0], 0)
        (self.release.root / "require.json").write_text("{")
        self.assertEqual(self.release.judge(), (2, "", {}))

    def test_a_list_never_frozen(self):
        self.played()
        path = self.release.root / "frozen.json"
        path.write_text(json.dumps({k: v for k, v in json.loads(path.read_text()).items() if k != "frozen_at"}))
        self.release.seal = verdict.sha(path)
        self.assertIn("never frozen", self.release.judge()[1])

    def test_a_case_played_twice_needs_both(self):
        self.release.manifest["cases"][1]["runs"] = 2
        self.played()
        self.assertIn("1 results, 2 asked", self.release.judge()[1])
        shutil.copytree(self.release.results / D3D, self.release.results / "second")
        self.release.change("second", attempt="second")
        self.assertEqual(self.release.judge()[0], 0)
        self.release.change("second", exit=1)
        self.assertIn("exit 1", self.release.judge()[1])

    def test_generated_pictures_may_be_asked_for(self):
        for case in self.release.manifest["cases"][1:]:
            case["mode"]["frame_generation"] = "x2"
            case["expect"]["frames"].pop("rate")
        self.played()
        for name in (D3D, VK):
            self.release.change(name, observed={"frame_generation": "x2"})
            self.release.put(name, "frames.tsv", table(frames(generated=lambda n: n % 2)))
        self.assertEqual(self.release.judge()[:2], (0, ""))

    def test_a_flat_edge_may_be_allowed_and_a_flat_picture_not(self):
        for case in self.release.manifest["cases"][1:]:
            case["expect"]["pictures"]["border"] = True
        self.played()
        self.release.put(D3D, "shore.png", png(*SIZE, lambda x, y: scene(x, y) if y < 28 else (0, 0, 0)))
        self.assertEqual(self.release.judge()[0], 0)
        self.release.put(D3D, "shore.png", png(*SIZE, lambda x, y: (9, 9, 9)))
        self.assertIn("is one flat colour", self.release.judge()[1])

    def test_a_decoder_that_reads_wrong_stops_the_judge(self):
        self.played()
        real = verdict.picture
        for broken in (lambda p: real(p)[::-1], lambda p: real(p) * 0):
            verdict.picture = broken
            try:
                self.assertIn("known picture wrong", self.release.judge()[1])
            finally:
                verdict.picture = real

    def test_a_frozen_list_is_not_written_twice(self):
        self.played()
        self.assertEqual(self.release.freeze(), 2)


def before(fault, words):
    def test(self):
        fault(self.release)
        self.assertEqual(self.release.freeze(), 1)
        self.assertIn(words, self.release.said)
    return test


def after(fault, words):
    def test(self):
        self.played()
        fault(self.release)
        code, why, _ = self.release.judge()
        self.assertEqual(code, 1)
        self.assertIn(words, why)
    return test


for make, faults in ((before, BEFORE), (after, AFTER)):
    for name, (fault, words) in faults.items():
        setattr(Judged, "test_red_" + name.replace(" ", "_"), make(fault, words))


class Old(unittest.TestCase):
    """Results the development gate wrote."""
    ROW = {"check": "mods/tablet", "state": "pass", "passed": True, "detail": "632 of 632 pass", "records": []}
    GATE = {"mode": "final", "dirty": False, "only": None, "passed": True, "verdict": "pass"}

    def gate(self, row=None, **run):
        with tempfile.TemporaryDirectory(prefix="verdict-test-") as folder:
            path = pathlib.Path(folder) / "result.json"
            path.write_text(json.dumps({**self.GATE, "checks": [{**self.ROW, **(row or {})}], **run}))
            return "; ".join(verdict.gate_faults(path))

    def test_the_gate(self):
        self.assertEqual(self.gate(), "")
        self.assertEqual(self.gate({"quarantine": {"ran": "pass"}}), "")
        for words, row, run in (("says fail", {}, {"verdict": "fail"}), ("the gate says pass", {}, {"passed": False}), ("part of the gate (main", {}, {"mode": "main"}),
                                ("mods/tablet: pass", {"passed": False}, {}), ("set aside", {"quarantine": {"passes": 0, "needed": 5, "ran": "fail"}}, {}), ("580 of 632", {"detail": "580 of 632 pass"}, {}),
                                ("owed", {"state": "owed"}, {}), ("clean", {}, {"dirty": True}), ("a part of the gate", {}, {"only": "mods/tablet"}),
                                ("no check", {}, {"checks": []}), ("kind tool", {"records": [{"kind": "tool", "test": "x"}]}, {})):
            self.assertIn(words, self.gate(row, **run))

    def test_ctest(self):
        with tempfile.TemporaryDirectory(prefix="verdict-test-") as folder:
            path = pathlib.Path(folder) / "t.xml"

            def faults(text, expected=("a", "b")):
                path.write_text("<testsuite>%s</testsuite>" % text)
                return verdict.ctest_faults(path, expected)
            a, b = ('<testcase name="%s" status="run"/>' % n for n in "ab")
            self.assertEqual(faults(a + b), {})
            self.assertEqual(list(faults(a)), ["b"])
            self.assertEqual(list(faults(a + b + b)), ["b"])
            self.assertEqual(list(faults("", ())), ["(all)"])
            for bad in ('<testcase name="b" status="run"><error/></testcase>', '<testcase name="b" status="run"><failure/></testcase>',
                        '<testcase name="b" status="run"><skipped/></testcase>','<testcase name="b" status="fail"><failure message="Timeout"/></testcase>', '<testcase name="b" status="disabled"/>',
                        '<testcase name="b" status="notrun"><skipped message="BAD_COMMAND"/></testcase>'):
                self.assertEqual(list(faults(a + bad)), ["b"])
            self.assertRaises(verdict.Bad, faults, "<")


if __name__ == "__main__":
    unittest.main(argv=[a for a in sys.argv if a != "--work" and sys.argv[sys.argv.index(a) - 1] != "--work"])      # the gate names a folder
