"""Writes docs/modding/reference/lumalink-commands/: one page for each LumaLink command, from that LumaLink's own help,
and the index of them.

  python -X utf8 -I tools/modding/lumalink_commands.py LUMALINK [--out FOLDER] [--check]

LUMALINK is the lumalink executable whose help the pages show. --check exits 1 when a page differs from what it would
write.
"""
import argparse
import pathlib
import re
import subprocess
import sys

ROOT = pathlib.Path(__file__).resolve().parents[2]
SKIP = {"help"}
# For each command: an example (shell lines) and what to read next (title, path from the page).
EXAMPLES = {
    "new": ['lumalink new moon-jump --id moon.jump --name "Moon jump" --summary "Hold jump to rise." --author me',
            'lumalink new moon-hud --id moon.hud --name "Moon HUD" --summary "Coins in a corner." --author me --template hud-overlay'],
    "check": ["lumalink check moon-jump"],
    "pack": ["lumalink pack moon-jump"],
    "list": ["lumalink list moon-jump.luma", "lumalink list tables --game game.pak Kuribo", "lumalink list sounds JUMP"],
    "extract": ["lumalink extract moon-jump.luma --output moon-jump-files", "lumalink extract LayoutData/CoinCounter.arc --output game-files"],
    "explain": ["lumalink explain L505"],
    "verify": ["lumalink verify moon-jump.luma --source moon-jump"],
    "build": ["lumalink build moon-jump"],
    "run": ["lumalink run moon-jump", "lumalink run moon-jump --dev-save preset:120stars", r"lumalink run moon-jump --bin D:\Games\Nebula-portable"],
    "install": ["lumalink install moon-jump", "lumalink install my-pack.lumas", r"lumalink install moon-jump.luma --bin D:\Games\Nebula-portable"],
    "pack-modpack": ["lumalink pack-modpack my-pack"],
    "profile": ["lumalink profile list",
                'lumalink profile export Speedrun --id me.speedrun --summary "My speedrun mods." --author me'],
    "target": ["lumalink target list", "lumalink target use 2.0", "lumalink target add Nebula-2.0.0-ModSDK.zip",
               "lumalink target sync"],
    "import": ['lumalink import "Super Mario Galaxy.iso"', "lumalink import --remove"],
    "test": ["lumalink test moon-jump"],
    "format": ["lumalink format moon-jump/source"],
    "add": ["lumalink add need lumakit moon-jump",
            "lumalink add option balls moon-jump --kind number --default 3 --name Balls",
            "lumalink add file title.arc moon-jump --at LayoutData/Title.arc"],
    "convert": ["lumalink convert MyRiivolutionMod moon-jump"],
    "lsp": ["lumalink lsp"],
    "services": ["lumalink services"],
    "update": ["lumalink update"],
}
# Paragraphs under a command's summary in its About section.
ABOUT = {
    "install": [
        "A mod folder with code is built before it is packed. A modpack, a `.lumas` file or a modpack folder, is added as "
        "one entry of your mod list, as the game's Mods page adds one; a pack the game would refuse is not added, and "
        "its findings are listed.", "",
        "To play the mod right away, use `lumalink run`.", "",
    ],
    "run": [
        "In Dev Mode, the target's dev toolkit is loaded with every mod you play, unless you add `--no-toolkit`. When the "
        "mod you play is the dev toolkit itself (its `id` is the target's toolkit's), your folder is played and the "
        "target's copy is not loaded over it.", "",
    ],
    "build": [
        "Nebula runs a mod's code on seven platforms: Windows x64, Linux x64 and ARM64, macOS ARM64 and x64, and Android "
        "ARM64 and x64. A build that names no platform makes these, and every other one the mod already lists, and then "
        "names the platforms it left out and why: Windows on ARM runs Nebula's x64 build, which loads the mod's "
        "`windows-x64` code, and on iPhone and iPad iOS lets no app load code it did not come with, so a mod with code or "
        "scripts is off there. Both are built when you name them with `--platform`. LumaKit has code for all nine, so a "
        "mod that uses it builds for them too.", "",
    ],
    "import": [
        "`lumalink import` reads your own disc image and writes the game files that the chosen target's mods are "
        "checked and packed against, as Nebula's Setup does. You need it only when Nebula is not installed, or when the "
        "installed Nebula is another release than the target's. LumaLink never ships game files.", "",
        "If the import fails, the files you had stay as they were.", "",
    ],
    "target": [
        "Each target has its mod SDK: the game's self-description, the headers for C mods and LumaKit. LumaLink comes "
        "with the SDK of the Nebula release it was made with, so you can build, check and pack mods with no Nebula "
        "installed.", "",
        "`lumalink run` and `lumalink test` start Nebula only when the installed Nebula is the target's release. With "
        "another release installed, they stop and name the release to install. They never start another Nebula.", "",
    ],
}

# Sections after a command's options.
AFTER = {
    "import": [
        "## Where the files go", "",
        "The game files go into the target's folder in LumaLink's data folder, apart from Nebula's own. Commands use "
        "them when no `--game` is given and the installed Nebula is not the target's release. `lumalink target list` "
        "shows whether a target has them.", "",
        "In the LumaLink window, **Settings** has the same import under **Import your disc**, and **Remove the "
        "imported game files** to delete them.", "",
    ],
    "target": [
        "## Choosing a target", "",
        "The target comes from, in this order:", "",
        "1. The `--target` option of any command.",
        "2. The `LUMALINK_TARGET` environment variable.",
        "3. The one you chose with `lumalink target use`.",
        "4. The newest target LumaLink has.", "",
        "`lumalink target list` marks the chosen target with `*`. For each target it shows where its SDK is, whether "
        "its game files are imported and whether the installed Nebula matches it.", "",
        "## Adding a target", "",
        "Nebula 2.0.0 and 2.0.1 have a mod SDK named `Nebula-<version>-ModSDK.zip` on their release pages. For Nebula "
        "2.0.2 and later, install the game, and LumaLink uses the metadata and headers that come with it. `lumalink target "
        "add` takes an SDK's .zip or its "
        "unpacked folder. LumaLink refuses an SDK that holds game files, programs "
        "or links, and it adds nothing then.", "",
        "`lumalink target sync` adds the installed Nebula's own target the same way, from the self-description, "
        "headers and mods it installed. A Nebula newer than every target LumaLink has is then a target with no "
        "LumaLink update. A Nebula too old to describe its target is refused.", "",
        "The targets that come with LumaLink are in the `targets` folder beside its program, and `target list` says "
        "\"comes with LumaLink\" for them.", "",
        "Added targets go to LumaLink's data folder (`LUMALINK_DATA`, when it is set). Uninstalling LumaLink removes "
        "them, and it keeps your mods.", "",
    ],
}

# Sections a command's help cannot hold, after its arguments.
SECTIONS = {
    "test": [
        "## The test kit", "",
        "The installed game has no test parts. `lumalink test` uses the test kit that LumaLink Setup installs in the "
        "`test` folder beside the `lumalink` program. The folder holds a `kit.json` file. To use a kit in another "
        "folder, set `LUMA_TEST_KIT` to it.", "",
        "From the kit, `lumalink test` takes:", "",
        "* Nebula's test runner, `tools/lumacore/luma_test.py`, run with Python. Give another runner with `--runner` "
        "or `LUMA_TEST_RUNNER`, and another Python with `--python` or `LUMALINK_PYTHON`.",
        "* The test extension that the game loads for each run.",
        "* The source of the test's game half, `luma_test.c`. LumaLink builds it against the installed game's SDK "
        "before the tests run.", "",
        "The kit is built for Windows x64 and Linux x64. On other systems, including Windows on ARM, `lumalink test` "
        "stops with this message:", "",
        "```text",
        "this LumaLink has no test kit for this system: lumalink test runs on Windows x64 and Linux x64. Reinstall "
        "LumaLink with its Setup, or set LUMA_TEST_KIT",
        "```", "",
        "When `--bin` names a game build's folder that has its own test extension, `lumalink test` uses that build's "
        "parts and no kit.", "",
    ],
}

READ = {
    "new": [("Quickstart for Nebula mods", "../../get-started/quickstart.md"), ("Creating a mod", "../../how-tos/creating-a-mod.md"),
            ("luma.json", "../luma-json.md")],
    "run": [("Reloading a mod while playing", "../../how-tos/reloading-a-mod-while-playing.md")],
    "install": [("lumalink run", "run.md"), ("Packing and sharing a mod", "../../how-tos/packing-and-sharing-a-mod.md")],
    "pack-modpack": [("Packing and sharing a mod", "../../how-tos/packing-and-sharing-a-mod.md"), ("pack.json", "../pack-json.md")],
    "profile": [("Packing and sharing a mod", "../../how-tos/packing-and-sharing-a-mod.md")],
    "check": [("Validator rules", "../validator-rules.md")],
    "pack": [("Packing and sharing a mod", "../../how-tos/packing-and-sharing-a-mod.md")],
    "build": [("About LumaScript", "../../concepts/lumascript.md")],
    "test": [("Testing a mod", "../../how-tos/testing-a-mod.md"), ("Test files", "../test-files.md")],
    "add": [("luma.json", "../luma-json.md")],
    "convert": [("Converting existing mods", "../../how-tos/converting-existing-mods.md")],
    "lsp": [("Setting up an editor", "../../how-tos/setting-up-an-editor.md")],
    "explain": [("Validator rules", "../validator-rules.md")],
    "import": [("lumalink target", "target.md"), ("Installing LumaLink", "../../get-started/installing-lumalink.md")],
    "target": [("lumalink import", "import.md"), ("Installing LumaLink", "../../get-started/installing-lumalink.md")],
}


def help_of(exe, *args):
    out = subprocess.run([exe, *args, "--help"], capture_output=True, text=True, encoding="utf-8")
    if out.returncode != 0:
        sys.exit("lumalink_commands.py: %s %s --help failed: %s" % (exe, " ".join(args), out.stderr))
    return out.stdout.replace("\r\n", "\n")


def commands(exe):
    text = help_of(exe)
    block = text.split("Commands:\n", 1)[1].split("\n\n", 1)[0]
    out = []
    for line in block.splitlines():
        m = re.match(r"  (\S+)\s+(.*)", line)
        if m and m.group(1) not in SKIP:
            out.append((m.group(1), m.group(2)))
    return out


def sections(text):
    """The help's description, usage line, arguments and options (each a list of (name, words))."""
    about, rest = text.split("\nUsage: ", 1)
    usage, rest = rest.split("\n", 1)
    parts = {"Arguments": [], "Options": []}
    current = None
    for line in rest.splitlines():
        if line.rstrip(":") in parts and not line.startswith(" "):
            current = line.rstrip(":")
            continue
        if current is None or not line.strip():
            continue
        m = re.match(r"\s+(-\S.*?|<\S+>(?:\.\.\.)?|\[\S+\](?:\.\.\.)?)\s{2,}(.*)", line)
        if m:
            parts[current].append([m.group(1).strip(), m.group(2).strip()])
        elif parts[current]:
            parts[current][-1][1] += " " + line.strip()
    for rows in parts.values():
        for row in rows:
            row[1] = re.sub(r"\s*\[possible values: [^]]*\]", "", row[1])
    return about.strip(), usage.strip(), parts


def cell(text):
    return text.replace("|", "\\|")


def page(name, summary, text):
    about, usage, parts = sections(text)
    out = ["---", "title: lumalink %s" % name, "shortTitle: %s" % name, "intro: %s" % summary,
           "contentType: reference", "---", "",
           "## About lumalink %s" % name, "", about, ""] + ABOUT.get(name, [])
    if name in EXAMPLES:
        out += ["## Example", "", "```shell"] + EXAMPLES[name] + ["```", ""]
    out += ["## Usage", "", "```text", usage, "```", ""]
    if parts["Arguments"]:
        out += ["## Arguments", "", "| Argument | Description |", "|---|---|"]
        out += ["| `%s` | %s |" % (a, cell(w)) for a, w in parts["Arguments"]]
        out.append("")
    out += SECTIONS.get(name, [])
    if parts["Options"]:
        out += ["## Options", "", "| Option | Description |", "|---|---|"]
        out += ["| `%s` | %s |" % (o, cell(w)) for o, w in parts["Options"]]
        out.append("")
    out += AFTER.get(name, [])
    if name in AFTER:
        out += ["## Further reading", ""] + ["* [%s](%s)" % r for r in READ[name]] + [""]
        return "\n".join(out)
    out += ["Every message and help text is available in each of the game's 14 languages, chosen with `--language`."]
    if name in ("check", "add", "pack", "explain"):
        out += ["Findings carry the validator's codes, the same ones the game shows."]
    out.append("")
    if name in READ:
        out += ["## Further reading", ""] + ["* [%s](%s)" % r for r in READ[name]] + [""]
    return "\n".join(out)


def index(cmds, top):
    out = ["---", "title: LumaLink commands", "shortTitle: LumaLink commands",
           "intro: Every command of the lumalink command-line tool, with its arguments and options.",
           "contentType: reference", "children:"]
    out += ["  - /%s" % n for n, _ in cmds]
    out += ["  - /window"]
    out += ["---", "", "## About LumaLink commands", "",
            "Run `lumalink COMMAND --help` to print any command's help, or `lumalink --help` for the list.", "",
            "The LumaLink window runs the same commands from buttons. For each button and its command, see "
            "[The LumaLink window](window.md).", "",
            "| Command | Description |", "|---|---|"]
    out += ["| [`%s`](%s.md) | %s |" % (n, n, cell(s)) for n, s in cmds]
    out += ["", "## Options of every command", "", "| Option | Description |", "|---|---|"]
    out += ["| `%s` | %s |" % (o, cell(w)) for o, w in sections(top)[2]["Options"]]
    out.append("")
    return "\n".join(out)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("lumalink")
    ap.add_argument("--out", default=str(ROOT / "docs" / "modding" / "reference" / "lumalink-commands"))
    ap.add_argument("--check", action="store_true")
    args = ap.parse_args()
    cmds = commands(args.lumalink)
    pages = {"index.md": index(cmds, help_of(args.lumalink))}
    for name, summary in cmds:
        pages[name + ".md"] = page(name, summary, help_of(args.lumalink, name))
    out = pathlib.Path(args.out)
    stale = []
    for file, text in pages.items():
        path = out / file
        if args.check:
            if not path.is_file() or path.read_text(encoding="utf-8") != text:
                stale.append(file)
            continue
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text, encoding="utf-8", newline="\n")
    if args.check and stale:
        print("lumalink_commands.py: out of date: %s" % ", ".join(stale))
        return 1
    print("lumalink_commands.py: %d pages %s %s" % (len(pages), "checked in" if args.check else "written to", out))
    return 0


if __name__ == "__main__":
    sys.exit(main())
