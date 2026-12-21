#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""live_judge.py on made timelines: a clean run passes, a hidden one is told apart, and each planted fault is refused.
The display cases are the independent audit's of 2026-12-19: both false passes of the judge before it, and each limit from both sides."""
import pathlib
import sys
sys.path.insert(0, str(pathlib.Path(__file__).resolve().parents[1] / "live_gate"))
import live_judge  # noqa: E402

F = 10_000_000
LOG = "[rt] ray tracing started\n"


def run(seconds=130, hold=None, stall=None, rate=60.0, shown=True, repeat=None, stuck=False, late=None, uneven=None, show=None):
    """60 steps and pictures a second; stall (at, for): nothing at all; hold (at, for): Presents go on with the same picture.
    late (picture n, ms): one gap of that length; uneven ms: every 40th gap that long and the next one shorter by as much;
    show (n, t): whether the display's statistics for picture n, at t seconds, are there, or the time in seconds they give instead."""
    out, n, picture, t = [], 0, 0, 0.0
    while t < seconds:
        if stall and stall[0] <= t < stall[0] + stall[1]:
            t = stall[0] + stall[1]
        q = int(t * F) + 1000
        if not (repeat and n % repeat == 0):
            picture += 1 if not (hold and hold[0] <= t < hold[0] + hold[1]) else 0
        out += [(q, 26, n, 0, 1), (q + 100, 22, 0, 0, 2), (q + 200, 23, 0, 0, 2), (q + 1000, 14, n, 0, 2), (q + 1500, 15, n, 0, 2), (q + 1600, 25, n, picture, 2)]
        at = show(n, t) if show else shown
        if at is not False:
            out.append(((q if at is True else int(at * F) + 1000) + 1700, 16, ((n + 1) << 32) | (n + 1), 0, 2))
        n += 1
        step = 1.0 / rate
        if late and n == late[0]:
            step = late[1] / 1000.0
        if uneven and n % 40 in (0, 1):
            step = uneven / 1000.0 if n % 40 == 0 else 2.0 / rate - uneven / 1000.0
        t += step
    if stuck:
        out.append((out[-30][0] - F, 22, 0, 0, 7))
    return sorted(out, key=lambda r: r[0])


CASES = [("clean", run(), LOG, 0, "PASS"), ("hidden", run(shown=False), LOG, 4, "INCONCLUSIVE"),
         ("stall of 150 ms", run(stall=(60, 0.15)), LOG, 1, "between steps"),
         ("picture held 300 ms while Presents go on", run(hold=(60, 0.3)), LOG, 1, "between new_pictures"),
         ("picture held to the end", run(hold=(128, 99)), LOG, 1, "between new_pictures"),
         ("every fifth picture repeated", run(repeat=5), LOG, 1, "new pictures a second"),
         ("30 a second", run(rate=30.0), LOG, 1, "new pictures a second"), ("a wait never ended", run(stuck=True), LOG, 1, "a wait never ended: frame slot"),
         ("ray tracing never started", run(), "[rt] x\n", 1, "never started"), ("NEB-N05", run(), LOG + "NEB-N05\n", 1, "NEB-N05"),
         ("too short", run(seconds=60), LOG, 1, "minutes of play"),
         # the audit's two: the display's statistics gone for seconds 50 to 55 (5,017 ms), and only odd present ids (33.3 ms apart)
         ("audit: 5.017 s without display statistics", run(show=lambda n, t: not 50 <= t < 55), LOG, 4, "INCONCLUSIVE"),
         ("audit: only odd display ids", run(show=lambda n, t: (n + 1) % 2 == 1), LOG, 1, "between displayed"),
         ("the screen held one picture for 5 s", run(show=lambda n, t: True if t < 50 else (t + 5 if t < 120 else False)), LOG, 1, "between displayed"),
         ("no display statistics in the first second", run(show=lambda n, t: t >= 1), LOG, 4, "INCONCLUSIVE"),
         ("no display statistics in the last second", run(show=lambda n, t: t < 129), LOG, 4, "INCONCLUSIVE"),
         ("one display sample alone", run(show=lambda n, t: n == 3000), LOG, 4, "INCONCLUSIVE"),
         ("a fault on a hidden run is still a fault", run(shown=False, stall=(60, 0.15)), LOG, 1, "between steps"),
         ("one gap of 32.9 ms", run(late=(3000, 32.9)), LOG, 0, "PASS"), ("one gap of 33.2 ms", run(late=(3000, 33.2)), LOG, 1, "between steps"),
         ("one gap of 50 ms", run(late=(3000, 50.0)), LOG, 1, "between presents"),
         ("p99 of 19.9 ms", run(uneven=19.9), LOG, 0, "PASS"), ("p99 of 20.2 ms", run(uneven=20.2), LOG, 1, "p99")]
# The two exempt pairs, and what comes near one and is not. 41.5 pictures a second beside 60 steps: the Observatory's own at Ultra.
PLAN = ('[rt] plan: {"mode": "%s", "integrator": "real-time", "part_word": "0x%s", "internal": [%d, %d], "output": [3840, 2160], '
        '"reconstruction": "built-in", "frame_generation": "%s"}\n')


def said(stage, mode="ultra", word="3F1FFF", size=(3840, 2160), fg="off", more=""):
    title, one = live_judge.stage_number("FileSelect"), live_judge.stage_number(stage)
    return f"[rt] the stage {title}: its row (sun 0)\n" + LOG + f"[rt] the stage {one}: its row (sun 0)\n" + PLAN % (mode, word, *size, fg) + more


def slow(rate=41.5, seconds=130, steps=60.0, hold=None):
    """The game's steps at `steps` a second, the pictures at `rate`: a card that cannot draw 60."""
    out, n = [], 0
    for i in range(int(seconds * steps)):
        out.append((int(i / steps * F) + 1000, 26, i, 0, 1))
    while n / rate < seconds - 0.02:
        q = int(n / rate * F) + 1500
        if not (hold and hold[0] <= n / rate < hold[0] + hold[1]):
            out += [(q, 14, n, 0, 2), (q + 500, 15, n, 0, 2), (q + 600, 25, n, n + 1, 2), (q + 700, 16, ((n + 1) << 32) | (n + 1), 0, 2)]
        n += 1
    return sorted(out, key=lambda r: r[0])


CASES += [
    ("exempt: the Observatory at Ultra", slow(), said("AstroGalaxy"), 0, "PASS"),
    ("exempt: Beach Bowl at Ultra", slow(36.8), said("HeavenlyBeachGalaxy"), 0, "PASS"),
    ("the same pictures at High are judged", slow(), said("AstroGalaxy", "high", "00FFF"), 1, "new pictures a second"),
    ("another stage at Ultra is judged", slow(), said("OceanFloaterLandGalaxy"), 1, "new pictures a second"),
    ("a run that also played another stage", slow(), said("AstroGalaxy", more=f"[rt] the stage {live_judge.stage_number('EggStarGalaxy')}: its row\n"), 1,
     "new pictures a second"),
    ("a run that also had another plan", slow(), said("AstroGalaxy", more=PLAN % ("high", "00FFF", 3840, 2160, "off")), 1, "new pictures a second"),
    ("a part turned down is not Ultra", slow(), said("AstroGalaxy", "custom", "3F1FEF"), 1, "new pictures a second"),
    ("an upscaled picture is judged", slow(), said("AstroGalaxy", size=(2560, 1440)), 1, "new pictures a second"),
    ("with frame generation it is judged", slow(), said("AstroGalaxy", fg="dlss"), 1, "new pictures a second"),
    ("no stage told is judged", slow(), LOG + PLAN % ("ultra", "3F1FFF", 3840, 2160, "off"), 1, "new pictures a second"),
    ("exempt, but a picture held 150 ms", slow(hold=(60, 0.15)), said("AstroGalaxy"), 1, "gaps over 33 ms between new_pictures"),
    ("exempt, but below 30 a second", slow(29.0), said("AstroGalaxy"), 1, "gaps over 33 ms between new_pictures"),
    ("exempt, but the game slows down", slow(steps=50.0), said("AstroGalaxy"), 1, "50.0 game steps a second"),
    ("exempt, but every 40th step late", [r for r in slow() if r[1] != 26] + [r for r in run(uneven=24.0) if r[1] == 26], said("AstroGalaxy"), 1, "between steps"),
    ("exempt, but the device lost", slow(), said("AstroGalaxy", more="DEVICE REMOVED\n"), 1, "DEVICE REMOVED"),
    ("exempt, but not seen on a display", [r for r in slow() if r[1] != 16], said("AstroGalaxy"), 4, "INCONCLUSIVE")]
CASES = [(name, sorted(records, key=lambda r: r[0]), *rest) for name, records, *rest in CASES]
ids = run()
back = [(q, e, (a & 0xFFFFFFFF) | ((a >> 32) - 3000 << 32) if e == 16 and (a >> 32) > 4000 else a, b, t) for q, e, a, b, t in ids]
CASES.append(("the display's ids went back", back, LOG, 4, "INCONCLUSIVE"))
bad = 0
for name, records, log, want, words in CASES:
    out, code = live_judge.judge(F, records, log, 2.0)
    told = out["verdict"] + " " + " ".join(out["why"])
    ok = code == want and words in told and (out.get("reported") is not None) == name.startswith("exempt")
    bad += not ok
    print("ok  " if ok else "BAD ", name, "exit", code, "" if ok else told)

# The gate as a whole: the declared configuration must be among the runs and hold its rate.
smooth = live_judge.judge(F, run(), said("AstroGalaxy", "high", "00FFF"), 2.0)[0]
astro = live_judge.judge(F, slow(), said("AstroGalaxy"), 2.0)[0]
beach = live_judge.judge(F, slow(36.8), said("HeavenlyBeachGalaxy"), 2.0)[0]
failed = live_judge.judge(F, slow(), said("AstroGalaxy", "high", "00FFF"), 2.0)[0]
for name, runs, want in (("the whole gate", (smooth, astro, beach), None), ("without the declared configuration", (astro, beach), "declared configuration"),
                         ("the declared configuration slow", (failed, astro, beach), "declared configuration"),
                         ("without Beach Bowl's rate", (smooth, astro), "HeavenlyBeachGalaxy"),
                         ("one failed run beside good ones", (smooth, astro, beach, failed), "FAIL")):
    why = live_judge.whole([(str(i), one) for i, one in enumerate(runs)])
    ok = not why if want is None else any(want in line for line in why)
    bad += not ok
    print("ok  " if ok else "BAD ", name, "" if ok else why)
sys.exit(1 if bad else 0)
