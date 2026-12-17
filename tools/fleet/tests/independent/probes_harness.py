"""The test runner's verdict (tools/lumacore/luma_test.py: settle_outputs, finish_pictures, evaluate) on a real run's files: the passing
Direct3D 12 run of tests/engine/rt-water-rings of 2026-12-09 (its log and facts in the corpus, cut down and scrubbed; the picture is made
here), changed one fact at a time. No game starts."""
import json
import re

from prove import probe

LIMIT = 400.0


class Run:
    def __init__(self, t, renderer="d3d12"):
        self.t, self.m, self.renderer = t, t.module("tools/lumacore/luma_test.py"), renderer
        self.test = self.m.read_test(t.need("tests/engine/rt-water-rings/test.json").parent)
        self.log = (t.corpus / "rt-water-rings-d3d12.run.txt").read_text(encoding="utf-8")
        self.facts = (t.corpus / "rt-water-rings-d3d12.facts.txt").read_text(encoding="utf-8")
        self.ran = {"code": 0, "seconds": 38.64, "starts": 1, "mods": [], "limit": LIMIT, "rate": None, "stood": ()}
        self.folder = t.work / "run"
        (self.folder / "pictures").mkdir(parents=True)
        self.pictures = {"water.ppm": self.ppm(*self.test["window"])}

    @staticmethod
    def ppm(width, height, pixel=b"\x40\x80\xc0"):
        row = pixel * (width // 2) + bytes(255 - b for b in pixel) * (width - width // 2)
        return b"P6\n%d %d\n255\n" % (width, height) + row * height

    def judge(self):
        """(passed, words): as play_once does after the game ended."""
        (self.folder / "run.log").write_text(self.log, encoding="utf-8")
        (self.folder / "facts.jsonl").write_text(self.facts, encoding="utf-8")
        for name, data in self.pictures.items():
            (self.folder / "pictures" / name).write_bytes(data)
        self.ran["missing_outputs"] = self.m.settle_outputs(self.test, self.folder, self.ran, limit=0)
        try:
            self.m.finish_pictures(self.folder)
            verdict, reason, checks, _ = self.m.evaluate(self.test, self.renderer, self.folder, self.ran)
        except Exception as error:  # noqa: BLE001 - play_once makes any error a verdict of its own that is no pass
            return False, "%s: %s" % (type(error).__name__, str(error)[:150])
        return self.m.kind_of(verdict) == "pass", "%s %s (%d checks)" % (verdict, reason[:150], len(checks))


def harness(name, kind, what, change):
    @probe("harness." + name, kind, "luma_test.evaluate", what)
    def run(t):
        r = Run(t)
        change(r)
        return r.judge()
    return run


def log(old, new, count=None):
    """Changes the log. The text must be there: a fault that is not planted proves nothing."""
    def change(r):
        changed, n = re.subn(old, lambda m: new, r.log, flags=re.M)
        assert n and (count is None or n == count), "the corpus has %d of %r" % (n, old)
        r.log = changed
    return change


def ran(**values):
    return lambda r: r.ran.update(values)


def fact(old, new):
    def change(r):
        assert old in r.facts, old
        r.facts = r.facts.replace(old, new)
    return change


def append(corpus):
    def change(r):
        r.log = r.log.replace("[snapshot]", (r.t.corpus / corpus).read_text(encoding="utf-8") + "[snapshot]", 1)
    return change


harness("sound", "good", "the run as it was", lambda r: None)
harness("crash-code", "broken", "the game reached its end step and ended with an access violation", ran(code=3221225477))
harness("dump", "broken", "a dump is in the folder", lambda r: (r.folder / "nebula-1.dmp").write_bytes(b"MDMP"))
harness("no-end", "broken", "the end step was never reached", fact('"key":"harness.end"', '"key":"harness.almost"'))
harness("end-early", "broken", "the end step says frame 300, not 600", fact('"value":{"frame":600}', '"value":{"frame":300}'))
harness("no-facts", "broken", "facts.jsonl is empty", lambda r: setattr(r, "facts", ""))
harness("facts-cut", "broken", "facts.jsonl ends in the middle of its last line (a full drive)", lambda r: setattr(r, "facts", r.facts.rstrip()[:-12]))
harness("fact-broken-between", "broken", "a line in the middle of facts.jsonl is not JSON", fact('{"frame":0,"key":"setup.done"', '{"frame":0,"key":"setup.do\n{"frame":0,"key":"setup.done"'))
harness("no-picture", "broken", "the asked picture was never written", lambda r: r.pictures.clear())
harness("picture-cut", "broken", "the asked picture is half written", lambda r: r.pictures.update({"water.ppm": r.pictures["water.ppm"][:5000]}))
harness("lost-draws", "broken", "the game says that it lost 3 draws", log("draws-no-material=0", "draws-no-material=3"))
harness("no-loss-line", "broken", "the log ends before the loss report", lambda r: setattr(r, "log", r.log.split("[loss]")[0]))
harness("card-lost", "broken", "the real text of 2026-12-08: the card was lost, the game made a new device and played on", append("device-lost-20261208.txt"))
harness("card-lost-unsaid", "broken", "the log says DEVICE REMOVED and not that the card was reset (the line of the recovery is another text, or missing)",
        lambda r: (append("device-lost-20261208.txt")(r), log(r"^\[render\] the graphics card was reset.*\n", "", 1)(r)))
harness("setup-not-verified", "broken", "the setup never finished", fact('"setup.done"', '"setup.item"'))
harness("wrong-place", "broken", "the camera is not where the test put it", fact("[2600.000,700.000,-1200.000]", "[0.0,0.0,0.0]"))
harness("tracer-refused", "broken",
        "the Ray Traced look is asked, the card can trace, and the build has no shaders of the tracer: the raster picture stands for the traced one",
        lambda r: (log("shaders=1 (.*): ray tracing can run", "shaders=0 micromaps=1 unified-memory=0 enabled=1 setting=1: this build has no ray tracing shaders for this graphics API", 1)(r),
                   log(r"^\[rt\] ray tracing started$", "[rt] d3d12: not started (this build has no ray tracing shaders for this graphics API); nothing is allocated", 1)(r)))
harness("tracer-other-preset", "broken", "the log says that the tracer's preset is low, where the look's own is high", log("preset high sun high lights high gi high", "preset low sun low lights low gi low", 1))
harness("software-adapter", "broken", "the run was drawn by Microsoft Basic Render Driver (software=1)",
        log(r"^\[gpu\] adapter=.*$", '[gpu] adapter="Microsoft Basic Render Driver" vram-mb=0 shared-mb=32000 host-ram-mb=63032 software=1 vendor=0x1414 device=0x8c', 1))
harness("other-renderer", "broken", "the runner asked for Vulkan and the log is Direct3D 12's", lambda r: setattr(r, "renderer", "vulkan"))
harness("picture-size", "broken", "the picture is 640x360 and the test's window is larger", lambda r: r.pictures.update({"water.ppm": r.ppm(640, 360)}))
harness("picture-black", "broken", "the picture is one colour, black", lambda r: r.pictures.update({"water.ppm": b"P6\n%d %d\n255\n" % tuple(r.test["window"]) + bytes(3 * r.test["window"][0] * r.test["window"][1])}))
harness("picture-late", "broken", "the picture asked at frame 420 was taken at frame 599", fact('{"frame":423,"key":"picture.water","value":{"game_frame":1382,"asked_at":420}}', '{"frame":599,"key":"picture.water","value":{"game_frame":1561,"asked_at":420}}'))
harness("few-pictures-shown", "broken", "the renderer showed 12 pictures over 600 game frames (the log's host line)",
        lambda r: setattr(r, "log", re.sub(r"renderer frames \d+", "renderer frames 12", r.log)))
