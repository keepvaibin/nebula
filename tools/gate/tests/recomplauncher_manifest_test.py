"""recomplauncher_manifest_test.py: the two recomplauncher.json describe what Nebula does.

    python -X utf8 -I tools/gate/tests/recomplauncher_manifest_test.py [--schema recomplauncher.schema.json]

recomplauncher.json (the repository's root) goes into the Linux AppImage and platform/apple/recomplauncher.json into the Mac
zip. RecompLauncher's schema (https://recomplauncher.com/schema/recomplauncher.json) names no licence, so no copy of it is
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
TOP = {"$schema", "format", "name", "repo", "inputs", "start", "saves", "folders", "actions", "handles_discord_presence",
       "config", "settings"}  # of the schema's own keys, the ones used (it allows no others)


def read(path):
    return (TREE / path).read_text(encoding="utf-8").replace("\r\n", "\n")


SOURCE = {name: read(path) for name, path in {
    "apprun": "installer/linux/AppRun",
    "linux": "installer/package-linux.sh",
    "mac": "platform/apple/build_macos.sh",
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


def faults(manifests):
    wrong = []

    def check(ok, what):
        if not ok:
            wrong.append(what)

    for where, m in manifests.items():
        check(set(m) <= TOP, "%s: keys outside the used ones: %s" % (where, sorted(set(m) - TOP)))
        check(m.get("format") == 1 and m.get("name") == "Nebula" and m.get("repo") == "keepvaibin/Nebula", where + ": format, name, repo")
        start = m.get("start", {})
        check(set(start) <= {"program", "args", "env", "opens"} and start.get("program") and start.get("opens") == "game",
              where + ": start")
        args = start.get("args", [])
        for option in (a for a in args if a.startswith("--")):
            check('key == "%s"' % option in SOURCE["host"], "%s: the game reads no %s" % (where, option))
        for value in args:
            check(value.startswith("--") or value == "{data}", "%s: argument %s" % (where, value))
        ids = [one["id"] for one in m.get("inputs", [])]
        for name, value in start.get("env", {}).items():
            check("${%s:-}" % name in SOURCE["apprun"], "%s: AppRun reads no %s" % (where, name))
            used = re.findall(r"\{input:(\w+)\}", value)
            check(used and set(used) <= set(ids), "%s: %s names no input" % (where, name))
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
    linux, mac = manifests["linux"], manifests["mac"]
    for program in linux["start"]["program"]:
        check(program == "Nebula-Linux-x86_64.AppImage" and "Nebula-Linux-$machine.AppImage" in SOURCE["linux"],
              "linux: program %s" % program)
    check(mac["start"]["program"] == ["Nebula.app"] and '"$package/Nebula.app"' in SOURCE["mac"], "mac: program")
    check("inputs" not in mac, "mac: the launcher hands no disc to the Mac app")
    check('cp "$here/../recomplauncher.json" "$appdir/recomplauncher.json"' in SOURCE["linux"], "the AppImage gets no manifest")
    check('cp "$here/recomplauncher.json" "$package/recomplauncher.json"' in SOURCE["mac"], "the Mac zip gets no manifest")
    return wrong


def main():
    manifests = {"linux": json.loads(read("recomplauncher.json")), "mac": json.loads(read("platform/apple/recomplauncher.json"))}
    wrong = faults(manifests)
    if "--schema" in sys.argv:
        import jsonschema
        schema = json.loads(pathlib.Path(sys.argv[sys.argv.index("--schema") + 1]).read_text(encoding="utf-8"))
        for where, m in manifests.items():
            wrong += ["%s: schema: %s" % (where, e.message[:200]) for e in jsonschema.Draft7Validator(schema).iter_errors(m)]
    planted = (
        ("an option the game has not", lambda m: m["mac"]["start"]["args"].insert(0, "--no-such")),
        ("another program's name", lambda m: m["linux"]["start"].update(program=["Nebula.AppImage"])),
        ("a setting Nebula has not", lambda m: m["linux"]["settings"][0]["choices"][0]["set"].update(vsync="1")),
        ("a value the setting does not take", lambda m: m["linux"]["settings"][0]["choices"][0]["set"].update(show_fps="on")),
        ("a disc nobody reads", lambda m: m["linux"]["inputs"][0]["check"]["ids"].append("RMGX01")),
        ("a variable AppRun does not read", lambda m: m["linux"]["start"]["env"].update(NEBULA_ISO="{input:game}")),
        ("a key the schema has not", lambda m: m["linux"].update(programs=[])),
    )
    for what, plant in planted:
        changed = copy.deepcopy(manifests)
        plant(changed)
        if not faults(changed):
            wrong.append("not refused: " + what)
    if wrong:
        print("recomplauncher_manifest_test.py: FAILED:\n  " + "\n  ".join(wrong))
        return 1
    print("recomplauncher_manifest_test.py: pass (%d manifests, %d planted faults refused)" % (len(manifests), len(planted)))
    return 0


sys.exit(main())
