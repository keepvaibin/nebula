"""The speed matrix (tools/measure/wave7_perf_matrix.py): what it accepts as a measured cell. The base is a real result of 2026-12-15 (4K
native, Ultra, Direct3D 12; the corpus) with its two small timing residues set to 0, so that nothing about it is flagged. No game starts."""
import contextlib
import io
import json
import os

from prove import probe

KEY, RENDERER = "4k-native-ultra", "d3d12"


class Matrix:
    def __init__(self, t):
        self.t, self.m = t, t.module("tools/measure/wave7_perf_matrix.py")
        self.base = json.loads((t.corpus / "benchmark-4k-native-ultra-d3d12.json").read_text(encoding="utf-8"))
        for scene in self.scenes(self.base):
            scene["measures"]["gpu_buckets_ms"]["untimed"] = 0.0
            scene["measures"]["frame_breakdown"]["unexplained_ms"] = 0.0
        self.out = t.work / "out"

    @staticmethod
    def scenes(result):
        return result["runs"][0]["scenes"]

    def cell(self, change=None, key=KEY, renderer=RENDERER, meta=None, out=None, log=""):
        """One finished cell's folder, the base result changed by `change`."""
        result = json.loads(json.dumps(self.base))
        result["backend"] = renderer
        if change:
            change(result)
        work = (out or self.out) / "cells" / ("%s-%s" % (key, renderer))
        work.mkdir(parents=True)
        (work / "benchmark.json").write_text(json.dumps(result))
        (work / "run.log").write_text(log)
        (work / "meta.json").write_text(json.dumps(dict({"exit": 0, "seconds": 60.0, "machine_busy_percent": 5, "command": []}, **(meta or {}))))

    def main(self, *args):
        """(exit code, matrix.json or None) of the program's own main."""
        out = io.StringIO()
        with contextlib.redirect_stdout(out), contextlib.redirect_stderr(out):
            code = self.m.main(list(args))
        path = self.out / "matrix.json"
        return code, json.loads(path.read_text(encoding="utf-8")) if path.is_file() else None

    def table(self):
        code, matrix = self.main("table", "--out", str(self.out), "--label", "x")
        flags = sorted({f.split(":")[0] for c in matrix["cells"] for f in c["flags"] + [g for r in c["rows"] for g in r["flags"]]})
        return code == 0, "exit %s, %d cells, %s stages, flags %s" % (code, len(matrix["cells"]), [len(c["rows"]) for c in matrix["cells"]], flags)

    def bins(self, name="bin", vulkan=True, text="a"):
        folder = self.t.work / name
        folder.mkdir()
        for n in ("Nebula.exe", "smg_game_plain.dll") + (("NebulaVk.exe",) if vulkan else ()):
            (folder / n).write_text(text)
        return folder

    def run(self, bins, pak, *more):
        """main's own `run` with this agent's lock in the probe's folder and no game: run_cell is refused, so only kept cells can answer."""
        lock = self.t.work / "gate.lock"
        lock.mkdir(exist_ok=True)
        (lock / "holder.json").write_text('{"agent": 10}')
        kept = self.m.GATE_LOCK, self.m.run_cell, os.environ.pop("WAVE7_LOCK_AGENT", None)
        played = []
        self.m.GATE_LOCK, self.m.run_cell = lock, lambda *a, **k: played.append(a[3].key + "-" + a[4])
        try:
            code, matrix = self.main("run", "--bin", str(bins), "--pak", str(pak), "--out", str(self.out), "--label", "x", *more)
        finally:
            self.m.GATE_LOCK, self.m.run_cell = kept[:2]
            if kept[2] is not None:
                os.environ["WAVE7_LOCK_AGENT"] = kept[2]
        return code, matrix, played


def flagged(what, text, change, kind="broken", **options):
    @probe("perf." + what, kind, "wave7_perf_matrix.read_cell", text)
    def run(t):
        m = Matrix(t)
        m.cell(change, **options)
        return m.table()
    return run


def settings(**values):
    return lambda result: result["settings"].update(values)


def each(**values):
    return lambda result: [s.update(values) for s in Matrix.scenes(result)]


flagged("clean", "a real finished result with nothing wrong in it", None, kind="good")
flagged("aborted", "the result says aborted", lambda r: r.update(status="aborted"))
flagged("lost-card", "the log says the card was lost", None, log="[Renderer] DEVICE REMOVED reason=0x887a0006\n")
flagged("other-backend", "the result says vulkan in the d3d12 cell", lambda r: r.update(backend="vulkan"))
flagged("game-crashed-at-its-end", "a complete result and the game ended with an access violation (meta.json's exit)", None, meta={"exit": 3221225477})
flagged("game-timed-out", "a complete result and the game had to be ended at the limit", None, meta={"exit": "timeout"})
flagged("stages-missing", "three of the five stages are in the result", lambda r: Matrix.scenes(r).__delitem__(slice(3, None)))
flagged("stage-twice", "one stage is there twice and another is missing", lambda r: Matrix.scenes(r).__setitem__(4, json.loads(json.dumps(Matrix.scenes(r)[3]))))
flagged("upscaled-native", "a native cell that the result says ran with DLSS (settings.upscaler 3)", settings(upscaler=3))
flagged("fewer-pixels", "a native 4K cell drawn at a quarter of the pixels and shown at 3840x2160", each(pixels=2073600.0))
flagged("frame-generation", "the result says frame generation was on", settings(frame_generation=1))
flagged("settings-not-held", "the game says that the settings changed during the stage (settings_held false)", each(settings_held=False))
flagged("output-moved", "the window changed its size during the stage (output_moved true)", each(output_moved=True))
flagged("software-adapter", "the figures are Microsoft Basic Render Driver's", lambda r: r["device"].update(gpu="Microsoft Basic Render Driver", vendor_id=5140))
flagged("other-adapter", "the figures are the processor's own graphics, not the RTX 5090's", lambda r: r["device"].update(gpu="AMD Radeon(TM) Graphics", vendor_id=4098))
flagged("no-frame-time", "a stage has frames and no frame time", each(frame_ms=None))
flagged("no-tracer-pass", "a ray-traced cell in which the tracer ran no pass", each(tracer_passes={}))


@probe("perf.no-cell", "broken", "wave7_perf_matrix.collect", "a matrix of no cell at all")
def no_cell(t):
    m = Matrix(t)
    m.out.mkdir()
    return m.table()


@probe("perf.vulkan-not-built", "broken", "wave7_perf_matrix.main", "both renderers asked, and the bin folder has no NebulaVk.exe")
def no_vulkan(t):
    m = Matrix(t)
    pak = t.work / "pak" / "game.pak"
    pak.parent.mkdir()
    pak.write_bytes(b"one")
    code, matrix, played = m.run(m.bins(vulkan=False), pak, "--configs", KEY, "--renderers", "vulkan")
    return code == 0, "exit %s, %d cells, played %s" % (code, len(matrix["cells"]) if matrix else -1, played)


@probe("perf.keep-other-build", "broken", "wave7_perf_matrix.main --keep",
       "--keep after the programs changed: the old build's figures stand under the new build's hash")
def keep_other(t):
    m = Matrix(t)
    pak = t.work / "pak" / "game.pak"
    pak.parent.mkdir()
    pak.write_bytes(b"one")
    m.run(m.bins("old", text="old"), pak, "--configs", KEY, "--renderers", "d3d12")
    m.cell()
    code, matrix, played = m.run(m.bins("new", text="new"), pak, "--configs", KEY, "--renderers", "d3d12", "--keep")
    return code == 0 and not played, "exit %s, played %s, the table names the build %s" % (code, played, matrix["about"]["bin_hash"][:10])


@probe("perf.stale-cell", "broken", "wave7_perf_matrix.collect", "a cell of an earlier run that this run did not ask for is in its table")
def stale_cell(t):
    m = Matrix(t)
    pak = t.work / "pak" / "game.pak"
    pak.parent.mkdir()
    pak.write_bytes(b"one")
    m.cell(key="1080p-native-high", change=each(output=[1920, 1080]))
    m.cell(key=KEY)
    code, matrix, _ = m.run(m.bins(), pak, "--configs", KEY, "--renderers", "d3d12")
    keys = [c["config"] for c in matrix["cells"]]
    return code == 0 and "1080p-native-high" in keys, "asked for %s, the table has %s" % (KEY, keys)


@probe("perf.pak-same-size", "broken", "wave7_perf_matrix.stage_folder",
       "the pak was cooked again with the same size (trailing bytes differ): the run must not use the old copy under the new name")
def same_size(t):
    m = Matrix(t)
    pak = t.work / "pak" / "game.pak"
    pak.parent.mkdir()
    pak.write_bytes(b"pak one")
    m.m.stage_folder(pak, t.work / "o", "x")
    pak.unlink()
    pak.write_bytes(b"pak two")
    used = m.m.stage_folder(pak, t.work / "o", "x").read_bytes()
    return used != b"pak two", "the run would read %r" % used


@probe("perf.compare-slower", "broken", "wave7_perf_matrix.compare", "every stage is twice as slow after the change")
def slower(t):
    m = Matrix(t)
    for name, factor in (("before", 1.0), ("after", 2.0)):
        m.out = t.work / name
        m.cell(lambda r: [s["frame_ms"].update(average=s["frame_ms"]["average"] * factor) for s in Matrix.scenes(r)])
        m.table()
    code, _ = m.main("compare", "--before", str(t.work / "before"), "--after", str(t.work / "after"), "--out", str(t.work / "c.md"))
    return code == 0, "exit %s" % code


@probe("perf.compare-nothing-before", "broken", "wave7_perf_matrix.compare", "no cell of the new matrix is in the old one: nothing was compared")
def nothing_before(t):
    m = Matrix(t)
    m.out = t.work / "before"
    m.cell(key="4k-native-high")
    m.table()
    m.out = t.work / "after"
    m.cell()
    m.table()
    code, _ = m.main("compare", "--before", str(t.work / "before"), "--after", str(t.work / "after"), "--out", str(t.work / "c.md"))
    return code == 0, "exit %s" % code
