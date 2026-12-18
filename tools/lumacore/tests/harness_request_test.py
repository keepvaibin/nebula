# SPDX-License-Identifier: GPL-3.0-only
"""harness_request_test.py: a run that was not the one asked for is no pass (luma_test.py request_checks, audit D-38).

    python -X utf8 -I tools/lumacore/tests/harness_request_test.py

One run folder as a good run leaves it passes; then one thing of it is made wrong at a time, and the check of that thing alone fails."""
import json
import pathlib
import sys
import tempfile

sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1]))
import luma_test  # noqa: E402

CARD = '[gpu] adapter="NVIDIA GeForce RTX 5090" api=%s'
STEPS = [{"at": 60, "picture": "a"}, {"at": 70, "window": [640, 360]}, {"at": 90, "picture": "b"}, {"at": 100, "end": True}]


def play(work, name, card=CARD % "d3d12", preset="high", shown=200, late=2, sizes=((1280, 720), (640, 360)), colours=2, settings=(), software=False,
         steps=STEPS, screen=(3840, 2160), system="windows", expect=(), mode=None):
    """The checks of the run that fail."""
    folder = work / name
    (folder / "run" / "pictures").mkdir(parents=True)
    run = folder / "run"
    (folder / "test.json").write_text(json.dumps({"harness": 1, "name": name, "about": "request", "bare": True, "settings": list(settings), "steps": steps,
                                                  "expect": list(expect)}), encoding="utf-8")
    lines = [card] + (["[rt] parts: preset %s" % preset] if preset else [])
    if mode:   # render_config.cpp log_rt_mode
        lines.append("[rt] mode: asked %s, runs %s (integrator %s)%s" % (mode[0], mode[1], mode[2], ": " + mode[3] if mode[3] else ""))
    lines += ["[    1.700] host: frame 100, file reads 1, renderer frames %d" % shown,
              "[loss] draws-no-material=0 draws-no-pipeline=0 textures-blank=0 sound-reads-missing=0"]
    (run / "run.log").write_text("\n".join(l for l in lines if l) + "\n", encoding="utf-8")
    facts = [{"frame": at + late, "key": "picture." + n, "value": {"asked_at": at}} for n, at in (("a", 60), ("b", 90))]
    facts.append({"frame": 100, "key": "harness.end", "value": {"frame": 100}})
    (run / "facts.jsonl").write_text("".join(json.dumps(f) + "\n" for f in facts), encoding="utf-8")
    for n, (w, h) in zip("ab", sizes):
        row = bytes([0, 0, 0] * (w - 1) + [0, 0, 0 if colours == 1 else 9])
        luma_test.write_png(run / "pictures" / (n + ".png"), w, h, row * h)
    was, luma_test.HOST_SYSTEM = luma_test.HOST_SYSTEM, system
    try:
        checks = luma_test.evaluate(luma_test.read_test(folder), "d3d12", run,
                                    {"code": 0, "seconds": 1.0, "mods": [], "software": software, "screen": screen})[2]
    finally:
        luma_test.HOST_SYSTEM = was
    return [c["check"] for c in checks if c["result"] != "pass"]


SOFT = '[gpu] adapter="Microsoft Basic Render Driver" api=d3d12'
BLACK_A = {"picture": "a", "box": [0, 0, 1280, 720], "mean_rgb": [0, 0, 0], "within": 3, "one_colour": True}
BLACK_B = {"picture": "b", "box": [0, 0, 640, 360], "mean_rgb": [0, 0, 0], "within": 3, "one_colour": True}
# The same averages with nothing saying the pictures are of one colour: a blank frame that only matches an average.
AVERAGE_A = {k: v for k, v in BLACK_A.items() if k != "one_colour"}
AVERAGE_B = {k: v for k, v in BLACK_B.items() if k != "one_colour"}
WHOLE = [{"at": 60, "picture": "a"}, {"at": 90, "picture": "b"}, {"at": 100, "end": True}]
CASES = [       # name, the start of the one check that fails (None: the run passes), what is other than in the good run
    ("good", None, {}),
    ("other-renderer", "the game ran on d3d12", {"card": CARD % "vulkan"}),
    ("no-renderer-named", "the game ran on d3d12", {"card": ""}),
    ("fell-back", "the game ran on d3d12", {"card": CARD % "d3d12" + "\n" + CARD % "d3d11"}),
    ("software", "a graphics card drew it", {"card": SOFT}),
    ("software-told", "a graphics card drew it", {"card": '[gpu] adapter="Card" api=d3d12 software=1'}),
    ("software-asked", None, {"card": SOFT, "software": True}),
    ("software-asked-not-had", "a software device drew it", {"software": True}),
    ("other-preset", "the tracer's preset is high", {"preset": "low"}),
    ("preset-asked", None, {"preset": "low", "settings": ["GALAXY_RT_PRESET=low"]}),
    ("preset-not-had", "the tracer's preset is ultra", {"settings": ["GALAXY_RAY_TRACING_QUALITY=3"]}),
    ("no-tracer", None, {"preset": None}),
    # The fifth preset (render_config.h RtPreset 4): asked by name or id; it holds only where it ran, not where Ultra ran instead.
    ("path-traced-ran", None, {"preset": "ultra", "settings": ["GALAXY_RT_PRESET=path_traced"], "mode": ("path_traced", "path_traced", "path", None)}),
    ("path-traced-by-id", None, {"preset": "ultra", "settings": ["GALAXY_RT_PRESET=4"], "mode": ("path_traced", "path_traced", "path", None)}),
    ("path-traced-fell-back", "the tracer runs path_traced", {"preset": "ultra", "settings": ["GALAXY_RT_PRESET=path_traced"],
                                                                "mode": ("path_traced", "ultra", "real-time", "this renderer does not path trace, Ultra runs")}),
    ("path-traced-parts-high", "the tracer's preset is path_traced", {"preset": "high", "settings": ["GALAXY_RT_PRESET=path_traced"],
                                                                        "mode": ("path_traced", "path_traced", "path", None)}),
    ("mode-asked-other", "the preset asked is low", {"preset": "low", "settings": ["GALAXY_RT_PRESET=low"], "mode": ("high", "low", "real-time", None)}),
    ("ultra-ran", None, {"preset": "ultra", "settings": ["GALAXY_RT_PRESET=ultra"], "mode": ("ultra", "ultra", "real-time", None)}),
    ("no-preset-id", None, {"preset": "high", "settings": ["GALAXY_RT_PRESET=9"]}),
    ("few-shown", "a picture was shown", {"shown": 99}),
    ("late", "every picture was taken", {"late": 61}),
    ("early", "every picture was taken", {"late": -1}),
    ("one-colour", "no picture is one colour", {"colours": 1}),
    # A picture a mean_rgb check says is of one colour ("one_colour": true) may be; the other may not, nor one whose
    # average alone is checked (a blank frame of the right average shows none of the structure the scene has).
    ("one-colour-asked", None, {"colours": 1, "expect": [BLACK_A, BLACK_B]}),
    ("one-colour-one-asked", "no picture is one colour", {"colours": 1, "expect": [BLACK_A]}),
    ("one-colour-average-only", "no picture is one colour", {"colours": 1, "expect": [AVERAGE_A, AVERAGE_B]}),
    ("one-colour-one-average-only", "no picture is one colour", {"colours": 1, "expect": [BLACK_A, AVERAGE_B]}),
    ("other-size", "every picture has its window's size", {"sizes": ((1280, 720), (1280, 720))}),
    ("as-large-as-the-screen", None, {"sizes": ((3840, 2130), (3840, 2130)), "steps": [{"at": 0, "window": [3840, 2160]}] + WHOLE}),
    ("half-of-the-screen", "every picture has its window's size", {"sizes": ((3840, 1080), (3840, 2130)), "steps": [{"at": 0, "window": [3840, 2160]}] + WHOLE}),
    ("a-screen-of-a-tablet", None, {"sizes": ((2960, 1848), (2960, 1848)), "system": "android"}),
]


def main():
    bad = []
    with tempfile.TemporaryDirectory() as work:
        for name, check, change in CASES:
            failed = play(pathlib.Path(work), name, **change)
            if not (failed == [] if check is None else len(failed) == 1 and failed[0].startswith(check)):
                bad.append("%s: %s wanted, %s failed" % (name, check or "a pass", failed))
    print("\n".join(bad) if bad else "harness request: every case holds (%d)" % len(CASES))
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
