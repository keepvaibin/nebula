"""recomplauncher_manifest_test.py: recomplauncher.json describes what Nebula does.

    python -X utf8 -I tools/gate/tests/recomplauncher_manifest_test.py [--schema recomplauncher.schema.json]

recomplauncher.json (the repository's root) goes into the Linux AppImage and the Mac zip, and onto the release beside them
(release.yml). RecompLauncher's schema (https://recomplauncher.com/schema/recomplauncher.json) names no licence, so no copy of it is
kept here: the fields used are checked against its rules by hand, and --schema validates with a downloaded copy (needs
jsonschema). Each program, option, variable, setting, value and file a manifest names is looked up in the source that
reads or makes it. Planted faults are refused. Exit 0 when every case holds.
"""
import copy
import json
import pathlib
import re
import sys

TREE = pathlib.Path(__file__).resolve().parents[3]
TOP = {"$schema", "format", "name", "repo", "inputs", "prepare", "start", "saves", "folders", "actions", "handles_discord_presence",
       "config", "settings", "retroachievements"}  # of the schema's own keys, the ones used (it allows no others)


def read(path):
    return (TREE / path).read_text(encoding="utf-8").replace("\r\n", "\n")


SOURCE = {name: read(path) for name, path in {
    "apprun": "installer/linux/AppRun",
    "linux": "installer/package-linux.sh",
    "mac": "platform/apple/build_macos.sh",
    "macsetup": "platform/apple/setup_apple.mm",
    "release": ".github/workflows/release.yml",
    "updates": "runtime/src/update/update_install_linux.cpp",
    "host": "native/host/host_main.cpp",
    "settings": "runtime/include/galaxy/ui/settings_keys.inc",
    "runtime_settings": "runtime/src/runtime_settings.cpp",
    "importer": "docs/using-nebula/installing-nebula.md",
    "achievements": "runtime/src/achievements.cpp",
    "stats": "runtime/src/stats.cpp",
    "paths": "runtime/include/galaxy/platform_paths.h",
}.items()}


def places(value):
    return [value] if isinstance(value, str) else [one["path"] for one in value]


def faults(manifests, release=SOURCE["release"]):
    wrong = []

    def check(ok, what):
        if not ok:
            wrong.append(what)

    for where, m in manifests.items():
        check(set(m) <= TOP, "%s: keys outside the used ones: %s" % (where, sorted(set(m) - TOP)))
        check(m.get("format") == 1 and m.get("name") == "Nebula" and m.get("repo") == "keepvaibin/Nebula", where + ": format, name, repo")
        start, prepare = m.get("start", {}), m.get("prepare", {})
        check(set(start) <= {"program", "args", "opens"} and start.get("opens") == "game", where + ": start")
        check(set(prepare) <= {"program", "args", "label", "done"} and prepare.get("label"), where + ": prepare")
        programs = ["Nebula.app", "Nebula-Linux-x86_64.AppImage"]
        check(start.get("program") == programs and prepare.get("program") == programs, where + ": programs")
        pak = "{data}/content/game.pak"  # AppRun's own place; the Mac app is told it
        args = start.get("args", [])
        check(args == ["--data", "{data}", "--pak", pak], "%s: start's arguments %s" % (where, args))
        for option in (a for a in args if a.startswith("--")):
            check('key == "%s"' % option in SOURCE["host"], "%s: the game reads no %s" % (where, option))
        given = prepare.get("args", [])
        check(given[:1] == ["--prepare"] and dict(zip(given[1::2], given[2::2])) == {"--game": "{input:game}", "--data": "{data}", "--pak": pak},
              "%s: prepare's arguments %s" % (where, given))
        check(prepare.get("done") == [pak], where + ": what the setup step leaves")
        check('[ "${1:-}" = --prepare ]' in SOURCE["apprun"] and "--game) picked=$2" in SOURCE["apprun"], "AppRun has no --prepare")
        check('own=$data/content/game.pak' in SOURCE["apprun"], "AppRun's place of the game")
        check('!= "--prepare"' in SOURCE["macsetup"] and '== "--game"' in SOURCE["macsetup"] and
              "galaxy::apple::prepare_step(argc, argv)" in SOURCE["host"], "the Mac app has no --prepare")
        for one in m.get("inputs", []):
            check(one.get("id") == "game" and one.get("label") and one.get("formats"), where + ": the disc's input")
            for shape in one.get("formats", []):
                for extension in shape.get("extensions", []):
                    check(re.search(r"\.%s\b" % extension, SOURCE["importer"], re.I), "%s: the importer's page names no .%s" % (where, extension))
            for disc in one.get("check", {}).get("ids", []):
                check(disc in SOURCE["importer"], "%s: the importer's page names no %s" % (where, disc))
        for saved in m.get("saves", []):
            check(saved.startswith("{data}/"), "%s: a save outside {data}: %s" % (where, saved))
        check({"{data}/saves", "{data}/achievements.ini", "{data}/stats.ini"} <= set(m.get("saves", [])), where + ": saves")
        check('"achievements.ini"' in SOURCE["achievements"] and '"stats.ini"' in SOURCE["stats"], "the stores' names")
        folders = m.get("folders", {})
        check(places(folders.get("mods", "")) == ["{data}/mods"] and places(folders.get("logs", "")) == ["{data}/logs"],
              where + ": the mods' and logs' folders")
        for action in m.get("actions", []):
            check(action.get("id") and action.get("label") and action.get("open") in folders, "%s: action %s" % (where, action.get("id")))
        check(m.get("handles_discord_presence") is True and "galaxy::discord::start(" in SOURCE["host"], where + ": Discord")
        files = {one.get("id", "main"): one for one in m.get("config", [])}
        for one in files.values():
            check(one.get("format") == "ini" and isinstance(one.get("file"), list) and
                  places(one["file"]) == ["{data}/runtime_settings.ini"] and '"runtime_settings.ini"' in SOURCE["runtime_settings"],
                  where + ": the settings file")
        for setting in m.get("settings", []):
            check(setting.get("in") in files and len(setting.get("choices", [])) >= 2, "%s: setting %s" % (where, setting.get("id")))
            for choice in setting.get("choices", []):
                for key, value in choice.get("set", {}).items():
                    row = re.search(r'SETTING_RUNTIME\(\w+, [\w.]+, "%s", (\w+)' % key, SOURCE["settings"])
                    check(row, "%s: no setting %s" % (where, key))
                    if row and row.group(1) == "Bool":
                        check(value in ("0", "1"), "%s: %s=%s" % (where, key, value))
                    elif row:
                        names = re.search(r"%s\[\] = \{([^}]*)\}" % ("kShowFpsNames" if key == "show_fps" else "none"),
                                          SOURCE["runtime_settings"])
                        check(names and '"%s"' % value in names.group(1), "%s: %s=%s" % (where, key, value))
    check("Nebula-Linux-$machine.AppImage" in SOURCE["linux"] and '"$package/Nebula.app"' in SOURCE["mac"], "the programs' names")
    check('cp "$here/../recomplauncher.json" "$appdir/recomplauncher.json"' in SOURCE["linux"], "the AppImage gets no manifest")
    check('cp "$root/recomplauncher.json" "$package/recomplauncher.json"' in SOURCE["mac"], "the Mac zip gets no manifest")
    # The release: the Linux job puts it among the files its check job uploads, and its look at the AppImage knows the file.
    job = release[release.index("\n  linux:\n"):release.index("\n  macos-part:\n")]
    copied, kept = job.find('cp recomplauncher.json "$RUNNER_TEMP/dist/recomplauncher.json"'), job.find("name: linux-x64")
    check(0 < copied < kept and "${{ runner.temp }}/dist/*" in job[kept:], "the release gets no recomplauncher.json")
    check("-x recomplauncher.json" in job, "the release's look at the AppImage refuses its recomplauncher.json")
    return wrong


def main():
    manifests = {"recomplauncher.json": json.loads(read("recomplauncher.json"))}
    wrong = faults(manifests)
    if "--schema" in sys.argv:
        import jsonschema
        schema = json.loads(pathlib.Path(sys.argv[sys.argv.index("--schema") + 1]).read_text(encoding="utf-8"))
        for where, m in manifests.items():
            wrong += ["%s: schema: %s" % (where, e.message[:200]) for e in jsonschema.Draft7Validator(schema).iter_errors(m)]
    planted = (
        ("an option the game has not", lambda m: m["start"]["args"].insert(0, "--no-such")),
        ("another program's name", lambda m: m["start"].update(program=["Nebula.AppImage"])),
        ("a setup step without the disc", lambda m: m["prepare"]["args"].remove("{input:game}")),
        ("a setup step that leaves another file", lambda m: m["prepare"].update(done=["{data}/game/game.pak"])),
        ("no setup step", lambda m: m.pop("prepare")),
        ("no saves", lambda m: m.pop("saves")),
        ("a setting Nebula has not", lambda m: m["settings"][0]["choices"][0]["set"].update(vsync="1")),
        ("a value the setting does not take", lambda m: m["settings"][0]["choices"][0]["set"].update(show_fps="on")),
        ("a disc nobody reads", lambda m: m["inputs"][0]["check"]["ids"].append("RMGX01")),
        ("a key the schema has not", lambda m: m.update(achievements=[])),
    )
    for what, plant in planted:
        changed = copy.deepcopy(manifests)
        plant(changed["recomplauncher.json"])
        if not faults(changed):
            wrong.append("not refused: " + what)
    releases = (("a release without the file", 'cp recomplauncher.json "$RUNNER_TEMP/dist/recomplauncher.json"'),
                ("an AppImage check that refuses the file", " -x recomplauncher.json"))
    for what, taken in releases:
        if SOURCE["release"].count(taken) != 1 or not faults(manifests, SOURCE["release"].replace(taken, "")):
            wrong.append("not refused: " + what)
    if wrong:
        print("recomplauncher_manifest_test.py: FAILED:\n  " + "\n  ".join(wrong))
        return 1
    print("recomplauncher_manifest_test.py: pass (%d planted faults refused)" % (len(planted) + len(releases)))
    return 0


sys.exit(main())
