"""What the game does with "nobody sees it", rule by rule. A thing a player broke, drowned or drew away comes back while
its place is off the player's screen. Asked as the step the thing leaves the view, that is missed for good when the step
finds a cutscene, a group still in view or a sleeping actor; asked of the volume actors run in (155 by 120 degrees round
the camera, the same on every screen), it is hardly ever true near a small planet. So a rule that brings something back
asks, on every step it waits, whether the place is out of the picture (MR::isOutOfPicture).

Every function of native/petari/src/Game that asks what is seen, and every startClipped that does more than put parts and
effects to sleep, has a line here with its kind. A new one fails the check until it has been read and given a line, and
so does a line whose function is gone.

An actor that puts its parts to sleep with itself is seen by them. Past its distance and in view every model stays drawn
(ClippingActorInfo::isDrawnWhileClipped); a host that draws nothing itself says MR::setDrawnPastDistance, or its parts
vanish in plain view where a model beside them stays. PARTS names the hosts that draw something themselves.

    python -X utf8 -I tools/verify/come_back_rules.py [TREE]
    python -X utf8 -I tools/verify/come_back_rules.py --self-test
"""
import pathlib
import re
import sys
import tempfile

ASKS = ("isSeen", "isJudgedUnseen", "isJudgedUnseen100m", "isSeenOnScreen", "isOutOfPicture", "isJudgedToClipFrustum",
        "isJudgedToClipFrustum100m", "isJudgedToClipFrustum300m", "isJudgedToNearClip")
ASK = re.compile(r"\bMR::(%s)\(" % "|".join(ASKS))
EDGE = re.compile(r"\bmSeenEdge\.update\(")
HEAD = re.compile(r"^[A-Za-z_][^\n;{}=]*?\b(?P<name>~?\w+(?:::~?\w+)*)\([^;{}]*\)[^;{}\n]*\{", re.M)
# What a startClipped may do and need no line: put itself, its parts and its effects to sleep.
SLEEPS = re.compile(r"(\w+(::|->|\.|\[[^\]]*\]->|\)->)+startClipped\(\)|MR::(forceD|d)eleteEffect(All)?\([^;]*\)|"
                    r"MR::(in)?validateClipping\([^;]*\)|deleteEffect\w*\(\)|tryDeleteMyEffect\(\)|tryEmitWaitEffect\(\)|"
                    r"MR::StageEffect::stopShakingCameraMoving\([^;]*\))")
STATE = re.compile(r"\b(setNerve|kill|makeActorDead|appear|hideModel\w*|resetPosition|\w*Nerve\w*(?<!isNerve)|try\w+|leave\w+|catch\w+)\(")

# The kinds. "back" is the one that must ask MR::isOutOfPicture on each step it waits.
KINDS = {
    "back": "brings something back or sends it home, only while nobody sees it: MR::isOutOfPicture, asked on every step it waits",
    "shown": "hides and shows a model or an effect by the same question on every step: nothing to miss",
    "asks": "the player's look is part of the game's rule, asked on every step",
    "removes": "takes something away once it is out of the way; nothing waits to come back",
    "leaves": "the step it leaves the view starts something else: the line says what brings it back, which is never that step alone",
}

# Game/FILE (no .cpp) | function | kind | what it does
RULES = """
Boss/Dodoryu | Dodoryu::control | leaves | the test switch's startClipped: stops the camera shake of its second level, which its next burrowing starts again
Boss/Dodoryu | Dodoryu::startClipped | leaves | stops the camera shake of its second level, which its next burrowing starts again; it never sleeps in the fight
Boss/SkeletalFishGuard | SkeletalFishGuard::isInScreen | asks | a guard shoots only from where the player can see it
Boss/TripodBoss | TripodBoss::clippingModel | shown | the boss's parts, hidden and shown by one question
Boss/TripodBossFixPartsBase | TripodBossFixPartsBase::updateTripodMatrix | shown | a part on the boss, hidden and shown by one question
Demo/AstroDomeDemoStarter | AstroDomeDemoStarter::movePlayer | shown | the player, hidden while nearer the camera than its near distance
Enemy/BasaBasa | BasaBasa::tryClippingAndResetPos | back | a bat that has been out of sight and away from the player a while goes home
Enemy/BegomanSpring | BegomanSpring::control | back | one that hides goes back into its hiding place
Enemy/BombBird | BombBird::startClipped | leaves | one flying off for good is gone; nothing waits
Enemy/BombBird | BombBird::control | leaves | the test switch's startClipped: one flying off for good is gone; nothing waits
Enemy/Gesso | Gesso::clipAndInitPos | back | a Blooper out of sight for five seconds goes home
Enemy/HomingKiller | HomingKiller::control | shown | a torpedo's light, hidden and shown by one question
Enemy/HomingKiller | HomingKiller::isValidShowModel | shown | the bullet, hidden and shown by one question
Enemy/Kameck | Kameck::control | leaves | the test switch's startClipped: far from the player it waits unseen, and comes back by the player's distance, asked on every step
Enemy/Kameck | Kameck::startClipped | leaves | far from the player it waits unseen, and comes back by the player's distance, asked on every step
Enemy/Meramera | Meramera::tryRecovery | back | one far from the player and from its home starts over at home
Enemy/MogucchiHill | MogucchiHillPiece::crumble | asks | a molehill trodden down out of sight goes without its crumbling
Enemy/Petari | Petari::tryShiftJumpOut | asks | a Piranha jumps out only where the player sees it
Enemy/WaterBazooka | WaterBazooka::switchShowOrHide | shown | the cannon's model, hidden and shown by one question
Map/FishGroup | Fish::control | shown | a fish's model, hidden and shown by one question
Map/SeaGull | SeaGull::control | shown | a gull's model, hidden and shown by one question
MapObj/AstroDomeBlueStar | AstroDomeBlueStar::control | shown | the pointer's hint, by one question
MapObj/BreakableCage | BreakableCage::exeBreak | removes | the scene stops for the break only where the player sees it
MapObj/Candlestand | Candlestand::makeActorAppeared | asks | lit at once if it is awake; one asleep is lit as it wakes
MapObj/CocoNut | CocoNut::startClipped | leaves | a broken or drowned nut starts waiting; tryComeBack brings it back
MapObj/CocoNut | CocoNut::control | leaves | the test switch's startClipped: starts waiting; tryComeBack brings it back
MapObj/CocoNut | CocoNut::tryComeBack | back | a waiting nut stands at its place again
MapObj/CrystalCage | CrystalCage::forceBreak | asks | a cage opened out of sight goes without its breaking
MapObj/GCaptureTarget | GCaptureTarget::exePointable | asks | a Pull Star in the picture can be touched
MapObj/LavaGeyser | LavaGeyser::startClipped | leaves | starts its cycle over as it wakes
MapObj/LavaProminence | LavaProminence::startClipped | leaves | starts its cycle over as it wakes
MapObj/LavaProminence | LavaProminence::updateEffectClipping | shown | its drops, by one question with a margin
MapObj/LavaProminenceTriple | LavaProminenceTriple::updateEffectClippingIndividual | shown | its drops, by one question with a margin
MapObj/MeteorStrike | MeteorStrike::isInScreen | removes | a background meteor goes once it is past the view
MapObj/MeteorStrikeLauncher | MeteorStrikeLauncher::create | back | the next meteor starts where nobody sees it start
MapObj/PhantomTorch | PhantomTorch::makeActorAppeared | asks | lit at once if it is awake; one asleep is lit as it wakes
MapObj/PowerStar | PowerStar::processWait | shown | a comet star's light, by one question with a margin
MapObj/Rock | Rock::isUnseen | removes | a rock that breaks out of sight goes without its pieces
MapObj/Rock | Rock::isInClippingRange | shown | the rock's model, hidden and shown by one question
MapObj/SpaceShipStep | SpaceShipStep::updateResetToInitPosCheck | back | a platform that broke or ran off stands at its start again
MapObj/StarPiece | StarPiece::startClipped | leaves | one lying on the ground is gone; nothing waits
MapObj/StarPiece | StarPiece::control | leaves | the test switch's startClipped: one lying on the ground is gone; nothing waits
NPC/StrayTico | StrayTico::updateWarp | back | a Luma left behind comes after the player
NPC/TicoFat | TicoFat::updateGuidance | shown | the pointer's hint, by one question
Ride/BigBubble | BigBubble::control | shown | the bubble's mesh, by one question
"""

# The hosts that pass startClipped on to their parts and draw something themselves: they stay drawn as any model does.
PARTS = """
Enemy/EyeBeamer Enemy/StringSpider Map/OceanRing MapObj/ChooChooTrain MapObj/CoconutTreeLeaf
MapObj/MarblePlanet MapObj/RainCloud MapObj/Sandstorm
""".split()
PASSES_ON = re.compile(r"(->|\.)startClipped\(\)")


def functions(text):
    """(name, body) of every function a file defines, comments and strings blanked."""
    text = re.sub(r"//[^\n]*|/\*.*?\*/", lambda m: re.sub(r"[^\n]", " ", m[0]), text, flags=re.S)
    text = re.sub(r'"(?:\\.|[^"\\\n])*"', lambda m: '"' + " " * (len(m[0]) - 2) + '"', text)
    for m in HEAD.finditer(text):
        depth, i = 1, m.end()
        while depth and i < len(text):
            depth += {"{": 1, "}": -1}.get(text[i], 0)
            i += 1
        yield m["name"], text[m.end():i - 1]


def found(tree):
    """{(file, function): set of questions} of a tree."""
    game = pathlib.Path(tree) / "native/petari/src/Game"
    out = {}
    for path in sorted(game.rglob("*.cpp")):
        file = path.relative_to(game).with_suffix("").as_posix()
        if file.startswith("LiveActor/Clipping") or file in ("Util/LiveActorUtil", "Util/ObjUtil", "LiveActor/LiveActor"):
            continue                                                       # the questions themselves
        text = path.read_text(encoding="utf-8", errors="replace")
        if not ASK.search(text) and "SeenEdge" not in text and "::startClipped()" not in text:
            continue
        for name, body in functions(text):
            questions = set(ASK.findall(body))
            if EDGE.search(body):
                questions.add("edge")
            if name.endswith("::startClipped") and STATE.search(SLEEPS.sub("", body)):
                questions.add("clipped")
            if questions:
                out.setdefault((file, name), set()).update(questions)
    return out


def silent_hosts(tree, parts):
    """The hosts of parts that say nothing of being seen by them, and the names of PARTS that are none."""
    game = pathlib.Path(tree) / "native/petari/src/Game"
    out, there = [], set()
    for path in sorted(game.rglob("*.cpp")):
        file = path.relative_to(game).with_suffix("").as_posix()
        text = path.read_text(encoding="utf-8", errors="replace")
        if file.startswith("LiveActor/Clipping") or not PASSES_ON.search(text):
            continue
        for name, body in functions(text):
            if name.endswith("::startClipped") and PASSES_ON.search(body):
                there.add(file)
                if file not in parts and "MR::setDrawnPastDistance(this)" not in text:
                    out.append("%s.cpp, %s puts parts to sleep with itself: a host that draws nothing calls "
                               "MR::setDrawnPastDistance(this), or they vanish in view past its distance; one that draws has its "
                               "name in PARTS" % (file, name))
    return out + ["%s is in PARTS and puts no parts to sleep" % f for f in parts if f not in there]


def rules(text=None):
    out = {}
    for line in (RULES if text is None else text).strip().splitlines():
        file, function, kind, what = (p.strip() for p in line.split("|", 3))
        assert kind in KINDS and what, line
        assert (file, function) not in out, "twice: " + line
        out[file, function] = kind, what
    return out


def faults(tree, table=None, parts=None):
    table, there, out = table or rules(), found(tree), []
    for key, questions in there.items():
        name = "%s.cpp, %s" % key
        if key not in table:
            out.append("%s asks %s and has no line in RULES: read it, say what happens to a thing whose moment is missed, "
                       "and give it its kind" % (name, ", ".join(sorted(questions))))
            continue
        kind = table[key][0]
        if kind == "back" and "isOutOfPicture" not in questions:
            out.append("%s brings something back and asks %s: a rule that brings back asks MR::isOutOfPicture on every step "
                       "it waits" % (name, ", ".join(sorted(questions))))
        if kind != "back" and "isOutOfPicture" in questions:
            out.append("%s asks MR::isOutOfPicture and its line says %s, not back" % (name, kind))
    out += silent_hosts(tree, PARTS if parts is None else parts)
    for key in table:
        if key not in there:
            out.append("%s.cpp, %s has a line in RULES and asks nothing any more: take the line out" % key)
    return out


def self_test():
    """The planted faults, each refused, and the clean tree passed."""
    clean = """// MR::isSeen(this) in a comment is no question.
void Nut::control() {
    if (mGone && MR::isOutOfPicture(this)) {
        appear();
    }
}
void Nut::startClipped() {
    LiveActor::startClipped();
    MR::deleteEffect(this, "MR::isSeen(");
}
"""
    table = rules("MapObj/Nut | Nut::control | back | a broken nut stands again")
    planted = {
        "the run volume brings it back": clean.replace("isOutOfPicture(this)", "isJudgedUnseen(mPosition, 100.0f)"),
        "an edge brings it back": clean.replace("MR::isOutOfPicture(this)", "mSeenEdge.update(this) < 0"),
        "a new question": clean + "bool Nut::isShown() const {\n    return MR::isSeen(this);\n}\n",
        "falling asleep changes its state": clean.replace("    LiveActor::startClipped();", "    LiveActor::startClipped();\n    setNerve(GET_NERVE(Nut, NutNrvGone));"),
        "falling asleep kills it": clean.replace("    LiveActor::startClipped();", "    kill();"),
        "its parts vanish in view": clean.replace("    MR::deleteEffect(", "    mPart->startClipped();\n    MR::deleteEffect("),
        "a line for nothing": clean.replace("mGone && MR::isOutOfPicture(this)", "mGone"),
    }
    failed = 0
    with tempfile.TemporaryDirectory() as folder:
        file = pathlib.Path(folder) / "native/petari/src/Game/MapObj/Nut.cpp"
        file.parent.mkdir(parents=True)
        for name, text in {"clean": clean, **planted}.items():
            file.write_text(text, encoding="utf-8", newline="\n")
            got = faults(folder, table, [])
            right = bool(got) == (name != "clean")
            failed += not right
            print("%s: %s" % (name, ("refused" if got else "passed") + ("" if right else ", WRONG")))
    return failed


if __name__ == "__main__":
    if "--self-test" in sys.argv:
        sys.exit(1 if self_test() else 0)
    tree = sys.argv[1] if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parents[2]
    if "--list" in sys.argv:
        for (file, name), q in found(tree).items():
            print(file, "|", name, "|", ",".join(sorted(q)))
        sys.exit(0)
    wrong = faults(tree)
    print("\n".join(wrong) or "%d rules on what is seen, each read and of its kind" % len(rules()))
    sys.exit(1 if wrong else 0)
