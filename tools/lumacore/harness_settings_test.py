"""harness_settings_test.py: a test's "settings", without a game.

  1. a name the run's settings file takes (tools/verify/settings_args.py) is read; so is a test hook (TEST_HOOKS);
     any other GALAXY_ name is a harness error naming it, where it was once dropped without a word;
  2. TEST_HOOKS is every GALAXY_TEST_ name the test extension reads from the environment (test_extension.cpp), no
     more and no fewer;
  3. every setting of config.ini and runtime_settings.ini (runtime/src/ui/settings_table.tsv) has a GALAXY_ name a test
     can set, so a test asking for one is never run at its default; the keys of 2.0.0 stand for the keys the table says;
  4. what a run sets holds for that run: a setting set by its old name takes the new one's line away and the other way
     round, and the next run puts both back.
Exit 0 only when every check holds.
"""
import json
import os
import pathlib
import re
import subprocess
import sys
import tempfile

HERE = pathlib.Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
import luma_test  # noqa: E402

EXTENSION = HERE.parent / "test_driver" / "extension" / "test_extension.cpp"
TABLE = HERE.parents[1] / "runtime" / "src" / "ui" / "settings_table.tsv"


def main():
    failed = []

    def check(ok, what):
        if not ok:
            failed.append(what)

    body = {"harness": 1, "name": "t", "about": "settings", "proves": ["services.net.local"], "steps": [{"at": 1, "end": True}],
            "expect": [{"fact": "f", "is": True}]}
    with tempfile.TemporaryDirectory() as folder:
        folder = pathlib.Path(folder)

        def read(settings):
            (folder / "test.json").write_text(json.dumps(dict(body, settings=settings)), encoding="utf-8")
            return luma_test.read_test(folder)

        try:
            t = read(["GALAXY_MAX_FPS=30", "GALAXY_TEST_MODS_SCREEN=1"])
            check(t["settings"] == ["GALAXY_MAX_FPS=30", "GALAXY_TEST_MODS_SCREEN=1"], "a setting and a hook are read")
        except luma_test.HarnessError as error:
            check(False, "a setting and a hook refused: %s" % error)
        for bad in ("GALAXY_MAX_FSP=30", "GALAXY_TEST_NOT_A_HOOK=1", "GALAXY_TEST_GPU_LOST_FRAME=300"):
            try:
                read([bad])
                check(False, "%s was taken" % bad)
            except luma_test.HarnessError as error:
                check(bad.partition("=")[0] in str(error), "the error names %s: %s" % (bad, error))

    read_names = set(re.findall(r'env(?:_u64|_flag)?\("(GALAXY_TEST_[A-Z0-9_]+)"', EXTENSION.read_text(encoding="utf-8")))
    # Those the host and the stand-in OpenXR runtime read themselves, each where it reads it.
    for host in ("runtime/src/render/xr/xr_bridge.cpp", "runtime/src/render/renderer_common.cpp",
                 "tools/test_driver/extension/xr_fake_runtime.cpp"):
        read_names |= set(re.findall(r'(?:environment|getenv|GetEnvironmentVariableA)\("(GALAXY_TEST_[A-Z0-9_]+)"',
                                     (HERE.parents[1] / host).read_text(encoding="utf-8")))
    check(read_names == set(luma_test.TEST_HOOKS),
          "TEST_HOOKS is the extension's list: missing %s, extra %s" % (sorted(read_names - set(luma_test.TEST_HOOKS)),
                                                                        sorted(set(luma_test.TEST_HOOKS) - read_names)))

    import importlib.util
    spec = importlib.util.spec_from_file_location("settings_args", HERE.parents[1] / "tools" / "verify" / "settings_args.py")
    args = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(args)
    lines = [line for line in TABLE.read_text(encoding="utf-8").splitlines() if line and not line.startswith("#")]
    header, rows = lines[0].split("\t"), [line.split("\t") for line in lines[1:]]
    table = [dict(zip(header, row)) for row in rows]
    # Written by the game for itself, one for each control scheme, or read and without a meaning any more.
    none = {"output_lines", "texture_pack_budget_mb", "controls_version", "audio_sound_output"}
    for file, of_table in (("config.ini", "config"), ("runtime_settings.ini", "runtime")):
        keys = {row["key"] for row in table if row["file"] == of_table and "*" not in row["key"]} - none
        named = {key for _, key in args.FILES[file]}
        check(len(keys) >= 18 and keys <= named, "every key of %s has a test name: missing %s" % (file, sorted(keys - named)))
        check(named - none <= keys, "every test name of %s is a key of the table: extra %s" % (file, sorted(named - none - keys)))
    allowed = next(row for row in table if row["file"] == "runtime" and row["key"] == "language")
    header_file = (HERE.parents[1] / "runtime" / "include" / "galaxy" / "runtime_settings.h").read_text(encoding="utf-8")
    columns = {column: re.sub(r"(?<=[a-z])(?=[A-Z])", "_", name).lower()
               for name, column in re.findall(r'^    \{"(\w+)", "(\w+)", "\w+", ', header_file, re.M)}
    check(len(columns) == 14 and columns == luma_test.LANGUAGES, "a test's language is the game's own name for it: %s"
          % sorted(set(columns.items()) ^ set(luma_test.LANGUAGES.items())))
    check(set(columns.values()) <= set(allowed["values"].split("|")), "each is a value of the language key: %s" % allowed["values"])
    old = {row["key"]: row["field"] for row in table if row["type"] == "old" and row["field"] != "-"}
    check(len(old) >= 17 and old == args.OLD, "the keys of 2.0.0 stand for the table's: %s" % sorted(set(old.items()) ^ set(args.OLD.items())))

    with tempfile.TemporaryDirectory() as folder:
        config = pathlib.Path(folder) / "config.ini"
        own = ["look=ray_traced", "ray_tracing_enabled=1", "enhanced_lighting=0", "render_scale=100", "internal_height=720", "bloom=90"]
        config.write_text("".join(line + "\n" for line in own), encoding="utf-8")

        def run(*settings):
            environment = {name: value for name, value in os.environ.items() if not name.startswith("GALAXY_")}
            subprocess.run([sys.executable, "-I", str(HERE.parents[1] / "tools" / "verify" / "settings_args.py"), folder, *settings],
                           check=True, env=environment)
            return set(config.read_text(encoding="utf-8").split())

        check(run("GALAXY_LOOK=original") == {"look=original", "render_scale=100", "internal_height=720", "bloom=90"},
              "a run's look is not answered by the old keys beside it")
        check(run("GALAXY_RENDER_SCALE=50") == set(own[:3]) | {"render_scale=50", "bloom=90"},
              "the next run has the folder's own look again, and no exact height beside its scale")
        check(run("GALAXY_PER_PIXEL_LIGHTING=1", "GALAXY_RAY_TRACING=0") ==
              {"per_pixel_lighting=1", "ray_tracing_enabled=0", "enhanced_lighting=0"} | set(own[3:]),
              "a setting set by its old names takes the new one away")
        check(run() == set(own), "and a run that sets nothing has the folder's own settings")
        # The internal resolution and the render scale, each with and without the other.
        config.write_text("internal_resolution=1440\nrender_scale=77\ninternal_height=1080\nbloom=90\n", encoding="utf-8")
        check(run("GALAXY_RENDER_SCALE=50") == {"internal_resolution=1440", "render_scale=50", "bloom=90"},
              "a run's scale is of the folder's internal resolution")
        check(run("GALAXY_INTERNAL_RESOLUTION=480") == {"internal_resolution=480", "render_scale=77", "bloom=90"},
              "a run's internal resolution leaves the folder's scale")
        check(run("GALAXY_INTERNAL_RESOLUTION=480", "GALAXY_RENDER_SCALE=33") == {"internal_resolution=480", "render_scale=33", "bloom=90"},
              "and both together are both")
        check(run("GALAXY_INTERNAL_HEIGHT=720") == {"internal_height=720", "bloom=90"},
              "an exact height is the scene's own lines: the folder's two sizes are away")
        check(run() == {"internal_resolution=1440", "render_scale=77", "internal_height=1080", "bloom=90"}, "and the folder has its own again")

    for f in failed:
        print("FAIL: %s" % f)
    print("harness_settings_test: %s" % ("pass" if not failed else "%d failed" % len(failed)))
    return 0 if not failed else 1


if __name__ == "__main__":
    sys.exit(main())
