"""harness_menu_test.py: the runner's menu steps and its own look at a menu that holds the start, without the game.

python -X utf8 -I tools/lumacore/tests/harness_menu_test.py [--work <folder>]

- each menu step ({"menu"}, {"select"}, {"press"}, {"answer"}, {"wait"}, {"expect"}) gives the plan line the harness reads;
- a step with a frame, with no such screen, page, mod id or answer, or that waits past 10 s is refused when the test is read,
  and so is a text id that Nebula's word list does not have: a renamed word fails its tests at once, by name;
- the runner's screens are the menu's own (menu_steps.cpp), so neither can name one the other does not have;
- a timed end after a menu step may come later than its frame, never earlier, and without a menu step only at it;
- no mod UI test counts key presses: a test that opens the MODS page walks it by menu steps; menu_key_tests.json lists the few that
  press a key because the key is what they prove;
- a run whose start an open menu holds with nothing new ends at HELD_SECONDS and says so; one that goes on (a new line, a
  fact, the menu closed, frame 0) is left alone, and so is one that stands still for a speed measure.
Exit 0 when every case holds.
"""
import json
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

failed = []


def check(ok, what):
    if not ok:
        failed.append(what)


def steps(*given):
    return luma_test.read_steps({"steps": list(given) + [{"at": 30, "end": True}]}, False, None)


def plan(*given):
    test = {"bare": False, "has_stage": False, "setup": ["setup done"], "steps": steps(*given)}
    return luma_test.plan_text(test, "out").splitlines()


def refused(step, words):
    try:
        steps(step)
    except luma_test.HarnessError as error:
        check(words in str(error), "%s is refused for its reason (%s): %s" % (step, words, error))
        return
    check(False, "%s is refused" % step)


def done(text):
    return text.replace("|", "\t").encode("utf-8").hex()


def plans():
    for step, words in (({"menu": "mods"}, "menu|5"), ({"select": {"mod": "com.example.hat"}}, "select|mod|com.example.hat"),
                        ({"select": {"row": "S.STATUS"}}, "select|row|S.STATUS"), ({"press": "S.BLOCK"}, "press|S.BLOCK"),
                        ({"answer": "no"}, "answer|no"),
                        ({"choose": {"row": "Permission.system.clipboard", "value": "Consent.Denied"}}, "choose|Permission.system.clipboard|Consent.Denied"),
                        ({"wait": {"screen": "import_result"}}, "wait|screen|import_result"),
                        ({"wait": {"row": "Mods.CrashedAskOnce"}}, "wait|row|Mods.CrashedAskOnce"),
                        ({"wait": {"button": "S.UNBLOCK"}}, "wait|button|S.UNBLOCK"), ({"wait": {"closed": True}}, "wait|closed")):
        check("step menu 4000 do " + done(words) in plan(step), "%s: %s" % (step, plan(step)))
    check("step menu 900 do " + done("press|S.BLOCK") in plan({"press": "S.BLOCK", "limit_ms": 900}), "a step's own limit")
    check("step menu 10000 do " + done("wait|screen|consent") in plan({"wait": {"screen": "consent", "limit_ms": 10000}}), "a wait's own limit")
    lines = plan({"expect": {"fact": "consent.answer.jc-net", "has": {"code": "yes"}, "limit_ms": 500}})
    at = lines.index("step menu 500 fact") if "step menu 500 fact" in lines else -1
    check(at >= 0 and lines[at + 1] == 'cond fact consent.answer.jc-net has - {"code":"yes"}' and not lines[at + 2].startswith("timeout"),
          "a fact waited for: %s" % lines)
    check(plan({"wait": True, "at": 5})[-2] == "step 5 wait", "wait at a frame is as before")


def refusals():
    refused({"at": 5, "press": "S.BLOCK"}, "it has no frame")
    refused({"after": {"fact": "a.b", "exists": True}, "menu": "mods"}, "it has no frame")
    refused({"menu": "mods", "press": "S.BLOCK"}, "one of menu")
    refused({"menu": "shop"}, "must name a page")
    refused({"select": {"mod": "Not An Id"}}, "a mod's id")
    refused({"select": {"mod": "a.mod", "row": "S.STATUS"}}, "names one of")
    refused({"press": "S.BLOK"}, "no text has the id S.BLOK")
    refused({"press": "Block"}, "S.BLOCK?")
    refused({"press": 3}, "a text id")
    refused({"choose": {"row": "Permission.system.clipboard"}}, "names a row and its value")
    refused({"choose": {"row": "Permission.system.clipboard", "value": "Consent.Deny"}}, "no text has the id Consent.Deny")
    refused({"answer": "maybe"}, "yes, no or other")
    refused({"wait": {"screen": "shop"}}, "must name a page, a screen or a window")
    refused({"wait": {"screen": "mods", "row": "S.STATUS"}}, "names one of")
    refused({"wait": {"closed": False}}, "takes true")
    refused({"wait": {"screen": "mods", "limit_ms": 10001}}, "at most 10000")
    refused({"wait": {"screen": "mods"}, "limit_ms": 50}, "limit_ms in it")
    refused({"expect": {"is": 3}}, "needs a fact")
    refused({"expect": {"fact": "a.b"}}, "exactly one of")
    # The SDK's copy of the runner has no word list: the run says what the menu shows instead.
    table = luma_test.TEXT_TABLE
    try:
        luma_test.TEXT_TABLE = pathlib.Path("no such list.tsv")
        check(len(steps({"press": "S.BLOK"})) == 2, "without the word list a text id is left to the run")
    finally:
        luma_test.TEXT_TABLE = table


def screens():
    source = (TREE / "runtime" / "src" / "ui" / "menu_steps.cpp").read_text(encoding="utf-8")
    names = set()
    for array in ("kWindows", "kScreens", "kPages"):
        body = re.search(r"%s = \{(.*?)\};" % array, source, re.S).group(1)
        names |= set(re.findall(r'"(\w+)"', body)) - {"none"}
    check(names == luma_test.MENU_SCREENS, "the runner's screens are the menu's: %s" % sorted(names ^ luma_test.MENU_SCREENS))


def pages():
    """Every page of the settings menu opens by its number and is known by its name."""
    source = (TREE / "runtime" / "include" / "galaxy" / "ui" / "settings_tabs.h").read_text(encoding="utf-8")
    count = int(re.search(r"kSettingsTabCount = (\d+)u", source).group(1))
    check(sorted(luma_test.SETTINGS_PAGES.values()) == list(range(count)), "the runner's pages are the menu's %d: %s" % (count, luma_test.SETTINGS_PAGES))
    for name, constant in (("mods", "kSettingsTabMods"), ("advanced", "kSettingsTabAdvanced"), ("accessibility", "kSettingsTabAccessibility")):
        check(luma_test.SETTINGS_PAGES[name] == int(re.search(constant + r" = (\d+)u", source).group(1)), "%s is %s" % (name, constant))
    check("step 5 settings 8" in plan({"at": 5, "settings": "accessibility"}), "the accessibility page opens: %s" % plan({"at": 5, "settings": "accessibility"}))
    check("step menu 4000 do " + done("menu|8") in plan({"menu": "accessibility"}), "a menu step opens it: %s" % plan({"menu": "accessibility"}))
    check("step menu 4000 do " + done("wait|screen|accessibility") in plan({"wait": {"screen": "accessibility"}}), "and waits for it")


def ends(work):
    for name, given, frame, ok in (("after_menu_late", [{"menu": "mods"}], 900, True), ("after_menu_early", [{"menu": "mods"}], 29, False),
                                   ("timed_late", [{"at": 5, "wait": True}], 900, False), ("timed", [{"at": 5, "wait": True}], 30, True)):
        folder = work / name
        (folder / "run").mkdir(parents=True)
        (folder / "test.json").write_text(json.dumps({"harness": 1, "name": name, "about": "ends", "bare": True,
                                                      "steps": given + [{"at": 30, "end": True}], "expect": []}), encoding="utf-8")
        test = luma_test.read_test(folder)
        (folder / "run" / "run.log").write_text("[loss] draws-no-material=0\n", encoding="utf-8")
        (folder / "run" / "facts.jsonl").write_text(json.dumps({"frame": frame, "key": "harness.end", "value": {"frame": frame}}) + "\n",
                                                    encoding="utf-8")
        _, _, checks, _ = luma_test.evaluate(test, "d3d12", folder / "run", {"code": 0, "seconds": 1.0, "mods": []})
        said = {c["check"]: c["result"] for c in checks}.get("the run ended at its end step")
        check(said == ("pass" if ok else "fail"), "%s: an end at frame %d for 30: %s" % (name, frame, said))


# The tests a key itself is the subject of, and how many each presses: Escape is Not now, Escape leaves a page and the menu, Space opens
# a log entry, Space lifts a mod, the arrows carry it and Space puts it down. None walks to a row by counting presses: the next
# change of the page that moves a row would break it (M-178).
COUNTED_KEYS = json.loads((HERE / "menu_key_tests.json").read_text(encoding="utf-8"))


def no_counted_keys():
    found = {}
    for file in sorted((TREE / "tests" / "mods").glob("*/*/test.json")):
        test = json.loads(file.read_text(encoding="utf-8"))
        given = [s for s in test.get("steps", []) if isinstance(s, dict)] if isinstance(test.get("steps"), list) else []
        mods = any(s.get("settings") == "mods" or s.get("menu") == "mods" for s in given)
        keys = sum(1 for s in given if "key" in s and s["key"] not in ("f1", "home"))
        if mods and keys:
            found[file.parent.relative_to(TREE / "tests" / "mods").as_posix()] = keys
    for name, keys in found.items():
        check(keys <= COUNTED_KEYS.get(name, 0), "%s walks the MODS page by %d counted key presses: use menu steps (luma_test.py read_menu_step)" % (name, keys))
    for name in COUNTED_KEYS:
        check(name in found, "menu_key_tests.json lists %s, which presses no keys on the MODS page: take its line out" % name)


class Game:
    """A process that writes a log by a script of its own, {second: text}, on a clock that moves as the runner waits."""

    def __init__(self, run, script, ends_at):
        self.run, self.script, self.ends_at = run, dict(script), ends_at
        self.now, self.killed, self.pid = 0.0, False, 1

    def clock(self):
        return self.now

    def wait(self, timeout=None):
        if self.killed:
            return 1
        if self.now >= self.ends_at:
            return 0
        self.now += timeout or 0.0
        if timeout:
            for second in [s for s in self.script if s <= self.now]:
                name, text = self.script.pop(second)
                with open(self.run / name, "ab") as f:
                    f.write(text.encode("utf-8"))
        raise subprocess.TimeoutExpired("game", timeout)

    def kill(self):
        self.killed = True


def beat(second):
    return "[%9.3f] host: frame %d, file reads 5\n[%9.3f] host: jaudio rate=48000\n" % (second, second * 60, second)


def held(work):
    heartbeat = {float(s): ("run.log", beat(s)) for s in range(1, 60)}
    opened = {0.5: ("run.log", "[    0.500] boot: main at 1\n[settings] overlay open\n")}
    cases = (
        ("held", {**heartbeat, **opened}, 15, None),
        ("no_menu", {**heartbeat, 0.5: ("run.log", "[    0.500] boot: main at 1\n")}, None, None),
        ("closed", {**heartbeat, **opened, 8.5: ("run.log", "[settings] overlay closed\n")}, None, None),
        ("begun", {**heartbeat, **opened, 8.5: ("run.log", "[    8.500] extension: harness: frame 0 is game frame 9\n")}, None, None),
        ("news_then_held", {**heartbeat, **opened, 10.5: ("run.log", "[settings] : DONE\n")}, 25, None),
        ("a_fact_is_news", {**heartbeat, **opened, 10.5: ("facts.jsonl", "{}\n")}, 25, None),
        ("inside_the_driver", {**{s: b for s, b in heartbeat.items() if s < 5 or s > 28}, **opened, 28.5: ("run.log", "[   28.500] boot: up\n"),
                               35.5: ("run.log", "[   35.500] extension: harness: frame 0 is game frame 9\n")}, None, None),
    )
    for name, script, at, _ in cases:
        run = work / ("held_" + name)
        run.mkdir()
        game = Game(run, script, 40.0)
        code, _, _, ran = luma_test.watch_run(game, run, "game", 100.0, clock=game.clock, dump=lambda *_: [])
        if at is None:
            check(ran["held"] is None and code == 0, "%s: left alone: %s %s" % (name, code, ran))
        else:
            check(ran["held"] is not None and code is None and at <= game.now <= at + 2.5, "%s: ended %d s in: %s at %.1f" % (name, at, ran, game.now))
    look = luma_test.HeldStart(work / "held_held", lambda: clock[0])
    clock = [0.0]
    look.poll()
    clock[0] = 100.0
    look.excuse(95.0)
    with open(work / "held_held" / "run.log", "ab") as f:
        f.write(beat(100).encode("utf-8"))
    check(look.poll() == 5.0, "the time it stood for a speed measure is not counted")
    test = {"folder": work, "ends": "end", "limit": 100, "starts": None, "steps": steps(), "bare": True, "faults": [], "expect": [], "name": "held"}
    folder = work / "after_menu_late"
    verdict, reason, _, _ = luma_test.evaluate(dict(luma_test.read_test(folder), **{k: test[k] for k in ("limit",)}), "d3d12", work / "held_held",
                                               {"code": None, "seconds": 16.0, "mods": [], "held": 15})
    check(verdict == "fail" and "held the game's start for 15 s" in reason, "the verdict says so: %s %s" % (verdict, reason))


def main():
    work = pathlib.Path(sys.argv[sys.argv.index("--work") + 1]) if "--work" in sys.argv else pathlib.Path(tempfile.mkdtemp())
    work.mkdir(parents=True, exist_ok=True)
    plans()
    refusals()
    screens()
    pages()
    ends(work)
    no_counted_keys()
    held(work)
    for what in failed:
        print("FAIL: " + what)
    print("harness_menu_test: %s" % ("%d failed" % len(failed) if failed else "pass"))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
