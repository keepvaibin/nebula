"""The game's actors that draw for themselves (P-194): every file of native/petari/src that defines `void X::draw() const`
is in one class below, and every ledger row a class names as holding its console shape is fixed. A new self-drawing
actor fails the check until it is classed, and a class whose row is open again fails it too. The classes are the read of
11-19 (each body read whole; docs/engine/CONSOLE-FREE.md, the line "Actors that draw for themselves").

    python -X utf8 -I tools/verify/self_draw_inventory.py [TREE]
    python -X utf8 -I tools/verify/self_draw_inventory.py --self-test
"""
import pathlib
import re
import sys

DRAW = re.compile(r"void \w+::draw\(\) const")

# (class, what the draw is, the rows that hold its console shape, the files: paths under native/petari/src/Game without .cpp)
CLASSES = [
    ("site", "vertices written into the frame's ring at each draw, its own or through DirectDraw, BezierSurface or a shadow "
             "shape (FRAME-MODEL 2.12.1)", ["P-154"], [
        "AreaObj/BigBubbleGoalArea", "AreaObj/WarpCube", "LiveActor/ShadowSurfaceBox", "LiveActor/ShadowSurfaceCircle",
        "Map/Flag", "Map/OceanBowl", "Map/OceanBowlBloomDrawer", "Map/WaterPlant", "Map/WhirlPoolAccelerator",
        "MapObj/AstroDomeOrbit", "MapObj/ClipAreaDropLaser", "MapObj/GCaptureRibbon", "MapObj/SnowFloor",
        "MapObj/SnowFloorTile", "MapObj/SpiderThread", "MapObj/SpinDriverPathDrawer", "MapObj/TrampleStar",
        "MapObj/WarpPod", "MapObj/WhirlPool", "Player/MarioShadow", "Ride/BigBubble", "Ride/Creeper", "Ride/PlantStalk",
        "Ride/SpaceCocoon", "Ride/SwingRope", "Ride/Trapeze", "Screen/StarPointerBlur", "Screen/WipeRing", "Util/FootPrint",
    ]),
    ("kept mesh", "a mesh written once and drawn by id (FRAME-MODEL 2.12)", ["P-195"], [
        "Map/OceanRingDrawer", "Map/OceanRingPipeInside", "Map/OceanRingPipeOutside", "Map/OceanSphere", "Map/WaterRoad",
        "MapObj/ElectricRailHolder", "Util/FurCtrl",
    ]),
    ("stencil volume", "shadows and volumes counted in the stencil", ["P-143", "P-181"], [
        "LiveActor/ShadowSurfaceOval", "LiveActor/ShadowVolumeDrawer", "LiveActor/ShadowVolumeFlatModel",
        "LiveActor/VolumeModelDrawer", "MapObj/ClipArea",
    ]),
    ("model", "a model drawn through the material path, no console shape of its own (one shape per point instanced by the "
              "walk, FRAME-MODEL 1.7 item 7)", [], [
        "Enemy/KirairaChain", "MapObj/FlexibleSphere", "MapObj/NormalMapBase", "NPC/MiiFacePartsHolder",
        "Player/GhostPlayer", "Player/MarioActorDraw", "Ride/Plant", "System/DrawBuffer",
    ]),
    ("screen pass", "work on the whole frame: the frame's copies (a target pass, P-155), the depth of field and the "
                    "fall-out field (P-198), the bloom (P-185, P-213), the blurs (P-213), fills, fades, the movie",
     ["P-155", "P-198", "P-185", "P-213"], [
        "MapObj/AstroDomeSky", "MapObj/ClipFieldFillDraw", "MapObj/FallOutFieldDraw",
        "Scene/IntermissionScene", "Screen/BloomEffectSimple", "Screen/CaptureScreenDirector",
        "Screen/CenterScreenBlur", "Screen/DepthOfFieldBlur", "Screen/MoviePlayerSimple", "Screen/ScreenBlurEffect",
        "Screen/ScreenPreserver", "Screen/SystemWipeHolder", "Screen/WaterCameraFilter", "Screen/WipeFade",
        "System/GameSystemRestartProcess",
    ]),
    ("layout", "a 2-D layout drawn through LayoutManager", ["P-197"], [
        "Screen/CameraInfo", "Screen/CometRetryButton", "Screen/GalaxyCometScreenFilter", "Screen/GalaxyMap", "Screen/GalaxyMapController",
        "Screen/GalaxyMapDomeIcon", "Screen/GalaxyMapGalaxyDetail", "Screen/GalaxyMapGalaxyPlain",
        "Screen/GalaxyNamePlateDrawer", "Screen/GalaxySelectInfo", "Screen/IconAButton", "Screen/LayoutActor",
        "Screen/LayoutManager", "Screen/PauseMenu", "Screen/ScenarioSelectLayout", "Screen/StaffRoll",
        "Screen/StarPointerLayout", "Screen/SysInfoWindow",
    ]),
    ("delegates", "an empty body, or one that calls other draws or draw lists, each classed where it is defined", [], [
        "Enemy/EyeBeamer", "Map/OceanRing", "Map/OceanRingBloomDrawer", "MapObj/AstroDomeBlueStar",
        "MapObj/BeamGoRoundPlanet", "MapObj/BigBubbleHolder", "MapObj/GCapture", "MapObj/SwingLight", "NameObj/NameObj",
        "NameObj/NameObjAdaptor", "Player/DrawAdaptor", "Player/Mario", "Scene/BootScene", "Scene/GameScene",
        "Scene/ScenarioSelectScene", "Scene/Scene", "System/GameSequenceDirector", "System/GameSystemErrorWatcher",
        "System/SaveDataHandleSequence",
    ]),
]


def drawing_files(sources):
    """{stem: path} of each .cpp under `sources` (native/petari/src) defining draw() const, stems under Game/ without .cpp."""
    out = {}
    for path in sorted(sources.rglob("*.cpp")):
        if DRAW.search(path.read_text(encoding="utf-8", errors="replace")):
            stem = path.relative_to(sources).as_posix()
            out[stem[len("Game/"):-len(".cpp")] if stem.startswith("Game/") else stem[:-len(".cpp")]] = path
    return out


def ledger_status(ledger):
    """{row id: status} of docs/plan/ledger.tsv (id, priority, group, status, ...)."""
    out = {}
    for line in ledger.read_text(encoding="utf-8").splitlines():
        cells = line.split("\t")
        if len(cells) > 3 and re.fullmatch(r"[A-Z]+-\d+", cells[0]):
            out[cells[0]] = cells[3]
    return out


def problems(files, status, classes=CLASSES):
    """What is wrong: a drawing file in no class or in two, a classed file that draws no more, a holding row not fixed."""
    out = []
    where = {}
    for name, _, rows, stems in classes:
        for stem in stems:
            if stem in where:
                out.append("%s is in two classes (%s, %s)" % (stem, where[stem], name))
            where[stem] = name
        for row in rows:
            if status.get(row) != "fixed":
                out.append("class %s: its row %s is %s, not fixed" % (name, row, status.get(row, "not in the ledger")))
    for stem in sorted(set(files) - set(where)):
        out.append("native/petari/src/Game/%s.cpp draws for itself (draw() const) and is in no class: read its draw and "
                   "class it here, with the row that holds its console shape" % stem)
    for stem in sorted(set(where) - set(files)):
        out.append("%s is classed but defines no draw() const now: take it out of its class" % stem)
    return out


def check(tree):
    files = drawing_files(tree / "native" / "petari" / "src")
    found = problems(files, ledger_status(tree / "docs" / "plan" / "ledger.tsv"))
    for line in found:
        print("self_draw_inventory: " + line)
    counts = {name: sum(1 for s in stems if s in files) for name, _, _, stems in CLASSES}
    print("self_draw_inventory: %d files draw for themselves; %s; %s" % (
        len(files), ", ".join("%s %d" % (n, c) for n, c in counts.items()), "FAIL" if found else "pass"))
    return 1 if found else 0


def self_test():
    """The check refuses each planted fault and passes the real tree's shape."""
    stems = [s for _, _, _, ss in CLASSES for s in ss]
    rows = {r for _, _, rs, _ in CLASSES for r in rs}
    fixed = {r: "fixed" for r in rows}
    files = {s: None for s in stems}
    cases = [
        ("every file classed, every row fixed", files, fixed, 0),
        ("a new actor that draws for itself", {**files, "MapObj/NewDrawer": None}, fixed, 1),
        ("a holding row open again", files, {**fixed, "P-154": "open"}, 1),
        ("a holding row missing from the ledger", files, {r: v for r, v in fixed.items() if r != "P-197"}, 1),
        ("a classed file that draws no more", {s: None for s in stems[1:]}, fixed, 1),
    ]
    bad = 0
    for what, f, st, want in cases:
        got = len(problems(f, st))
        if (got > 0) != (want > 0) or (want and got != want):
            print("self_draw_inventory self-test: %s: %d problem(s), expected %d" % (what, got, want))
            bad += 1
    twice = [(n, w, r, list(s)) for n, w, r, s in CLASSES]
    twice[1][3].append(twice[0][3][0])
    if len(problems(files, fixed, twice)) != 1:
        print("self_draw_inventory self-test: a file in two classes was not refused")
        bad += 1
    if DRAW.search("void Foo::draw() const {") is None or DRAW.search("void Foo::draw() {") is not None:
        print("self_draw_inventory self-test: the draw() const pattern")
        bad += 1
    print("self_draw_inventory self-test: %s" % ("FAIL" if bad else "pass"))
    return 1 if bad else 0


if __name__ == "__main__":
    if sys.argv[1:] == ["--self-test"]:
        sys.exit(self_test())
    root = pathlib.Path(sys.argv[1]) if len(sys.argv) > 1 else pathlib.Path(__file__).resolve().parent.parent.parent
    sys.exit(check(root))
