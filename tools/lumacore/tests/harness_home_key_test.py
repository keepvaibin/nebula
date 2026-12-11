"""harness_home_key_test.py: the `home` key step (a controller's HOME button over the host's menus), without the game.

python -X utf8 -I tools/lumacore/tests/harness_home_key_test.py

- the runner writes {"key": "home"} as the plan line `key home`, and still refuses a key it does not know;
- the host half (tools/test_driver/extension/harness.cpp) names `home` NEBULA_EXT_KEY_HOME, the enum's entry after
  NEBULA_EXT_KEY_MENU (native/include/nebula_host_extension.h);
- the host (native/host/host_main.cpp extension_menu_key) gives that entry VK_HOME, the key the HOME menu closes on
  (runtime/src/ui/native_settings.cpp handle_home_menu_key), at the enum's place in its table.
Exit 0 when every case holds.
"""
import pathlib
import re
import sys

HERE = pathlib.Path(__file__).resolve().parent
TREE = HERE.parents[2]
sys.path.insert(0, str(HERE.parent))
import luma_test  # noqa: E402

failed = []


def check(ok, what):
    if not ok:
        failed.append("FAILED: " + what)


def main():
    steps = luma_test.read_steps({"steps": [{"at": 152, "hold": ["HOME"], "frames": 4}, {"at": 490, "key": "home"},
                                            {"at": 580, "end": True}]}, False, None)
    check([s["line"] for s in steps] == ["hold HOME 4", "key home", "end"], "the plan lines: %s" % steps)
    try:
        luma_test.read_steps({"steps": [{"at": 5, "key": "house"}, {"at": 20, "end": True}]}, False, None)
        check(False, "the runner took the key house")
    except luma_test.HarnessError:
        pass

    header = (TREE / "native/include/nebula_host_extension.h").read_text(encoding="utf-8")
    enum = re.search(r"enum \{\s*NEBULA_EXT_KEY_UP = 1,(.*?)\};", header, re.S)
    names = ["NEBULA_EXT_KEY_UP"] + re.findall(r"(NEBULA_EXT_KEY_\w+)", enum.group(1)) if enum else []
    check("NEBULA_EXT_KEY_HOME" in names, "the host extension names NEBULA_EXT_KEY_HOME")
    harness = (TREE / "tools/test_driver/extension/harness.cpp").read_text(encoding="utf-8")
    check(re.search(r'\{"home", NEBULA_EXT_KEY_HOME\}', harness) is not None, "the host half names home NEBULA_EXT_KEY_HOME")
    host = (TREE / "native/host/host_main.cpp").read_text(encoding="utf-8")
    table = re.search(r"static constexpr int kKeys\[\] = \{(.*?)\};", host, re.S)
    keys = [k.strip() for k in table.group(1).split(",")] if table else []
    if "NEBULA_EXT_KEY_HOME" in names:
        place = names.index("NEBULA_EXT_KEY_HOME") + 1  # the enum starts at 1; the table's 0 is none
        check(place < len(keys) and keys[place] == "VK_HOME", "the host's table gives NEBULA_EXT_KEY_HOME VK_HOME: %s" % keys)
        check(len(keys) == len(names) + 1, "the host's table has one key for each entry: %d for %d" % (len(keys), len(names)))
    settings = (TREE / "runtime/src/ui/native_settings.cpp").read_text(encoding="utf-8")
    check("case VK_HOME: action = HomeAction::Close;" in settings, "the HOME menu closes on VK_HOME")

    print("\n".join(failed) if failed else "harness home key: every case holds")
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
