#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 keepvaibin
# SPDX-License-Identifier: GPL-3.0-only
"""live_judge.py RUN_FOLDER RECEIPT.json [--minutes 2]: one live gate run's times from its own log and timeline (--diagnostics timeline).
live_judge.py --all RECEIPT.json...: the gate as a whole, from its runs' receipts.
Told apart, never one for the other: the moments of Present, the moments of a NEW picture (the same picture held again is no
progress), the moments the display showed one (DXGI's statistics; with none, the run was not seen and is not the gate), and the
game's steps. Play is from the first step after the stage's load to the last. Blocking (exit 1):
  any gap over 33 ms, or p99 over 20 ms, between steps, Presents, new pictures or pictures shown on the display in play (each gap
  listed, with what the renderer waited in);
  fewer than 60 new pictures a second over play, or fewer than 60 a second shown while the display's statistics are whole;
  a device lost, NEB-N05, a hang, a wait never ended; ray tracing never started; under --minutes of play.
Not decided (exit 4, never a pass): the display's statistics are missing (a hidden run), or have a hole, at either end of play too.
The present's id tells a hole from a held picture: the ids went on through a hole (nobody can say what the screen did), while a
screen that held one picture shows the next id late, and that is blocking.

What was declared before the final runs, on 2026-12-20, and is the same for every run judged since:
  SMOOTH: the configuration that must hold 60. The Comet Observatory, ray traced at High, 3840 x 2160 without an upscaler, frame
  generation or dynamic resolution, limited to 60. A gate without one such run that passed is no gate (--all).
  RATE_REPORTED: two pairs of stage and settings the owner exempts from 60 pictures a second, because the card cannot draw them
  that fast: the Comet Observatory and Beach Bowl at Ultra, 3840 x 2160 without an upscaler or frame generation. For these alone
  the pictures a second and the p99 between pictures are reported and not judged. Everything else is judged as for any run: no gap
  over 33 ms between pictures, the game's steps and their p99, a lost device, a wait never ended, the display's own record.
  A run is one of the pair only by its own log: every ray tracing plan in it and the one stage played. No argument makes it so.

Exit 0 all inside and seen on a display all through; 1 blocking; 4 not decided; 2 bad input."""
import argparse
import hashlib
import json
import pathlib
import re
import sys

GAP = 33.0    # ms: no step, Present, new picture or shown picture later than this after the one before it
P99 = 20.0
HANG = 100.0  # ms: a wait still open this long before the timeline's end never ended
WAITS = {22: (23, "frame slot"), 34: (35, "swap image"), 36: (37, "present gate"), 40: (41, "render queue"), 42: (43, "history"),
         44: (45, "ring made"), 14: (15, "Present"), 1: (2, "submit")}
BAD = ("NEB-N05", "DEVICE REMOVED", "stopped responding", "made no frame for", "device lost")
RATE = 59.5   # pictures a second: 60 with the count's own error
NATIVE = [3840, 2160]
SMOOTH = ("AstroGalaxy", "high", "0x00FFF")
RATE_REPORTED = (("AstroGalaxy", "ultra", "0x3F1FFF"), ("HeavenlyBeachGalaxy", "ultra", "0x3F1FFF"))
TITLE = "FileSelect"


def stage_number(name):
    """A stage as the log numbers it (rt_stage.h): FNV-1a of its name in small letters."""
    h = 2166136261
    for c in name.lower().encode():
        h = ((h ^ c) * 16777619) & 0xFFFFFFFF
    return f"{h:08x}"


def configuration(log):
    """(stage, preset, parts) of a run that played one stage at one plan, drawn at the output's own 3840 x 2160; else None."""
    names = {stage_number(name): name for name in {SMOOTH[0], *(one[0] for one in RATE_REPORTED)}}
    stages = {number for number in re.findall(r"\[rt\] the stage ([0-9a-f]{8}):", log)} - {stage_number(TITLE)}
    plans = []
    for text in re.findall(r"\[rt\] plan: (\{.*\})", log):
        try:
            plans.append(json.loads(text))
        except ValueError:
            return None
    if len(stages) != 1 or not plans or "ray tracing is off" in log.split("ray tracing started", 1)[-1]:
        return None
    if any(p != plans[0] or p.get("internal") != NATIVE or p.get("output") != NATIVE or p.get("frame_generation") != "off" for p in plans):
        return None
    return names.get(stages.pop()), plans[0].get("mode"), plans[0].get("part_word")


def spread(values):
    if not values:
        return None
    v = sorted(values)
    at = lambda p: v[min(len(v) - 1, int(p * (len(v) - 1) + 0.5))]
    return {"n": len(v), "mean": sum(v) / len(v), "p50": at(0.5), "p95": at(0.95), "p99": at(0.99), "max": v[-1], "over_33": sum(x > GAP for x in v), "over_100": sum(x > 100.0 for x in v)}


def gaps(times, ms):
    return [(a, (b - a) * ms) for a, b in zip(times, times[1:])]


def display(start, end, ms, shown, ids, back, out, why, unsure, rate_judged=True):
    """What the screen showed in play. A hole in the statistics leaves the run undecided; a picture held too long is a fault."""
    if back:
        unsure.append(f"the display's present ids went back {back} times: not one unbroken record")
    inside = [i for i, t in enumerate(shown) if start <= t <= end]
    out["displayed"] = spread([(shown[b] - shown[a]) * ms for a, b in zip(inside, inside[1:])])
    if out["displayed"] is None:
        unsure.append("no display statistics in play (a hidden run is not the gate)")
        return
    holes, held = [], []
    for a, b in zip(inside, inside[1:]):
        gap = (shown[b] - shown[a]) * ms
        if gap > GAP:
            # More than two ids on: the presents between were counted by the display's own record and their times are not here.
            (holes if ids[b] - ids[a] > 2 else held).append({"at_s": (shown[a] - start) * ms / 1000.0, "ms": gap, "ids": ids[b] - ids[a]})
    # The first and last picture in play: the sample just outside play closes the edge when there is one.
    first, last = inside[0], inside[-1]
    before = shown[first - 1] if first else start
    after = shown[last + 1] if last + 1 < len(shown) else end
    for at, gap in ((start, (shown[first] - max(before, start)) * ms), (shown[last], (min(after, end) - shown[last]) * ms)):
        if gap > GAP:
            holes.append({"at_s": (at - start) * ms / 1000.0, "ms": gap, "ids": None})
    if held:
        out["displayed"]["long"] = sorted(held, key=lambda x: -x["ms"])[:20]
        why.append(f"{len(held)} gaps over {GAP:.0f} ms between displayed pictures, the longest {max(x['ms'] for x in held):.0f} ms")
    if holes:
        out["displayed"]["holes"] = sorted(holes, key=lambda x: -x["ms"])[:20]
        unsure.append(f"{len(holes)} holes in the display's statistics, the longest {max(x['ms'] for x in holes):.0f} ms")
    if out["displayed"]["p99"] > P99 and rate_judged:
        why.append(f"p99 {out['displayed']['p99']:.1f} ms between displayed pictures, {P99:.0f} the most")
    rate = len(inside) / max(1e-9, (end - start) * ms / 1000.0)
    out["displayed"]["per_second"] = rate
    if rate < RATE and not holes and rate_judged:
        why.append(f"{rate:.1f} pictures a second on the display, 60 wanted (59.5 with the count's own error)")


def judge(freq, records, log, minutes):
    ms = 1000.0 / freq
    steps = [r[0] for r in records if r[1] == 26]
    if len(steps) < 120:
        return {"verdict": "REFUSED", "why": ["under 120 game steps in the timeline"]}, 2
    start, end = steps[0], steps[-1]
    pictures, last = [], None
    for r in records:
        if r[1] == 25 and r[3] != last:
            pictures.append(r[0])
            last = r[3]
    presents = [r[0] for r in records if r[1] == 14]
    shown, ids, back, last = [], [], 0, None  # when the display showed each new present, and the present's id
    for r in records:
        if r[1] == 16:
            one = r[2] >> 32
            if last is not None and one < last:
                back += 1
            if one != last:
                shown.append(r[0])
                ids.append(one)
            last = one
    # Ray tracing's own moments have no event: the log's lines carry no time of their own either, so the judged part starts where
    # live-switch asks for it (--after steps), and the log says that it started.
    why, unsure, out = [], [], {}
    config = configuration(log)
    rate_judged = config not in RATE_REPORTED
    begun = re.search(r"\[rt\] ray tracing started", log) is not None
    if not begun:
        why.append("ray tracing never started")
    for word in BAD:
        if word in log:
            why.append(f"the log says {word!r}")
    minutes_played = (end - start) * ms / 60000.0
    waits, going = [], {}  # every wait once: begun, over (None: never), in what
    closes = {done: begin for begin, (done, _) in WAITS.items()}
    for r in records:
        if r[1] in WAITS:
            going.setdefault((r[4], r[1]), []).append(len(waits))
            waits.append([r[0], None, WAITS[r[1]][1]])
        elif r[1] in closes:
            for n in going.pop((r[4], closes[r[1]]), ()):
                waits[n][1] = r[0]
    if minutes_played < minutes:
        why.append(f"{minutes_played:.2f} minutes of play, {minutes} needed")
    for name, times in (("steps", steps), ("presents", presents), ("new_pictures", pictures)):
        inside = [t for t in times if start <= t <= end]
        found = gaps(inside, ms)
        out[name] = spread([g for _, g in found])
        if out[name] is None:
            why.append(f"no {name} in play")
            continue
        # Both ends of play count too: a picture held to the end has no next one to make a gap with.
        for at, gap in ((start, (inside[0] - start) * ms), (inside[-1], (end - inside[-1]) * ms)):
            if gap > GAP:
                found.append((at, gap))
        long = [{"at_s": (at - start) / freq, "ms": gap, "at": at} for at, gap in found if gap > GAP]
        # The game's own steps are judged in every run; only the pictures' rate is a matter of the pair.
        if out[name]["p99"] > P99 and (rate_judged or name == "steps"):
            why.append(f"p99 {out[name]['p99']:.1f} ms between {name}, {P99:.0f} the most")
        if long:
            why.append(f"{len(long)} gaps over {GAP:.0f} ms between {name}, the longest {max(x['ms'] for x in long):.0f} ms")
            out[name]["long"] = sorted(long, key=lambda x: -x["ms"])[:20]
            for x in out[name]["long"]:  # what the renderer waited in: begun before the gap's end and not over before it, 60 s back at most
                at = x.pop("at")
                x["waits_open_or_begun"] = sorted({what for begun, over, what in waits if at - freq * 60 <= begun <= at + x["ms"] / ms
                                                   and (over is None or over > at)})[:6]
    if out.get("new_pictures"):
        rate = out["new_pictures"]["n"] / max(1e-9, (end - start) / freq)
        out["new_pictures"]["per_second"] = rate
        if rate < RATE and rate_judged:
            why.append(f"{rate:.1f} new pictures a second, 60 wanted (59.5 with the count's own error)")
    out["steps_per_second"] = (len(steps) - 1) / max(1e-9, (end - start) / freq)
    if out["steps_per_second"] < RATE:
        why.append(f"{out['steps_per_second']:.1f} game steps a second, 60 wanted (59.5 with the count's own error)")
    display(start, end, ms, shown, ids, back, out, why, unsure, rate_judged)
    open_waits = {}
    closing = {done: begin for begin, (done, _) in WAITS.items()}
    for r in records:
        if r[1] in WAITS:
            open_waits[(r[4], r[1])] = r[0]
        elif r[1] in closing:
            open_waits.pop((r[4], closing[r[1]]), None)
    stuck = [f"{WAITS[ev][1]} for {(records[-1][0] - t) * ms:.0f} ms" for (_, ev), t in open_waits.items() if (records[-1][0] - t) * ms > HANG]
    if stuck:
        why.append("a wait never ended: " + ", ".join(stuck))
    out.update(minutes=minutes_played, seen_on_display=not unsure, display_samples=len(shown), why=why, unsure=unsure,
               limits={"gap_ms": GAP, "p99_ms": P99, "per_second": RATE, "minutes": minutes},
               configuration=list(config) if config else None, rate_judged=rate_judged,
               verdict="FAIL" if why else "INCONCLUSIVE: not a pass, " + "; ".join(unsure) if unsure else "PASS")
    if not rate_judged:
        pictures = out.get("new_pictures") or {}
        out["reported"] = (f"{config[0]} at Ultra, native 4K, not judged on its rate: {pictures.get('per_second', 0.0):.1f} new pictures a second, "
                           f"p50 {pictures.get('p50', 0.0):.1f} ms, p95 {pictures.get('p95', 0.0):.1f} ms, p99 {pictures.get('p99', 0.0):.1f} ms")
    return out, 1 if why else 4 if unsure else 0


def whole(receipts):
    """The gate from its runs' receipts, (name, receipt) each: every run passed, the declared configuration among them with its rate
    judged, and both exempt pairs' rates reported."""
    why = [f"{name}: {one.get('verdict')}" for name, one in receipts if one.get("verdict") != "PASS"]
    if not any(one.get("verdict") == "PASS" and one.get("rate_judged") is True and one.get("configuration") == list(SMOOTH) for _, one in receipts):
        why.append("no run of the declared configuration (the Observatory, High, native 4K, 60) passed")
    for pair in RATE_REPORTED:
        if not any(one.get("configuration") == list(pair) and one.get("reported") for _, one in receipts):
            why.append(f"no rate is reported for {pair[0]} at Ultra, native 4K")
    return why


def main():
    if len(sys.argv) > 2 and sys.argv[1] == "--all":
        receipts = [(pathlib.Path(p).stem, json.loads(pathlib.Path(p).read_text(encoding="utf-8"))) for p in sys.argv[2:]]
        why = whole(receipts)
        print("FAIL" if why else "PASS", *why, *(one["reported"] for _, one in receipts if one.get("reported")), sep="\n  ")
        return 1 if why else 0
    ap = argparse.ArgumentParser()
    ap.add_argument("run")
    ap.add_argument("receipt")
    ap.add_argument("--minutes", type=float, default=2.0)
    args = ap.parse_args()
    sys.path.append(str(pathlib.Path(__file__).resolve().parents[2] / "perf"))
    import timeline_digest
    run = pathlib.Path(args.run)
    for name in ("run.log", "timeline.bin"):
        if not (run / name).is_file():
            print(f"live_judge: no {run / name}")
            return 2
    freq, _, pid, records = timeline_digest.load(run / "timeline.bin")
    out, code = judge(freq, records, (run / "run.log").read_text(encoding="utf-8", errors="replace"), args.minutes)
    out.update(run=str(run), pid=pid, sha256={n: hashlib.sha256((run / n).read_bytes()).hexdigest() for n in ("run.log", "timeline.bin")})
    pathlib.Path(args.receipt).write_text(json.dumps(out, indent=1) + "\n", encoding="utf-8", newline="\n")
    print(out["verdict"], *out["why"], *out.get("unsure", ()), *([out["reported"]] if out.get("reported") else []), sep="\n  ")
    return code


if __name__ == "__main__":
    sys.exit(main())
