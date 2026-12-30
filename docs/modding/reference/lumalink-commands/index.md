---
title: LumaLink commands
shortTitle: LumaLink commands
intro: Reference for every command, argument, and option in the `lumalink` CLI.
contentType: reference
children:
  - /new
  - /check
  - /pack
  - /list
  - /extract
  - /pack-modpack
  - /profile
  - /explain
  - /verify
  - /build
  - /run
  - /install
  - /test
  - /format
  - /add
  - /convert
  - /lsp
  - /services
  - /target
  - /import
  - /update
  - /window
---

## About LumaLink commands

> [!TIP]
> **[HD cutscenes & Switch (Hagi) assets](../../get-started/hd-cutscenes-and-switch-assets.md)**
> How to use the HD textures and cutscenes from your own Switch copy in Nebula, and how to add cutscenes you upscaled yourself.

Run `lumalink COMMAND --help` to display help for a specific command, or `lumalink --help` to list all commands.

The LumaLink desktop app runs the same underlying commands through its UI. For a mapping of screens and buttons to CLI commands, see [The LumaLink window](window.md).

| Command | Description |
|---|---|
| [`new`](new.md) | Create a new mod folder with a `luma.json` manifest and an empty base layer. |
| [`check`](check.md) | Validate a mod folder, `.luma` package, or `.lumas` modpack with the Nebula validator and report all issues; also runs the script checker on mod folders. |
| [`pack`](pack.md) | Package a validated mod folder into a `.luma` file after every rule passes. |
| [`list`](list.md) | List the contents of a `.luma` or `.lumas` package, or query assets in your imported game. |
| [`extract`](extract.md) | Extract files from a `.luma` package or from your imported game archive. |
| [`pack-modpack`](pack-modpack.md) | Package a modpack folder (`pack.json`, member `.luma` files under `mods/`, and `media/`) into a `.lumas` archive after passing Nebula's modpack checks. |
| [`profile`](profile.md) | List your mod profiles in Nebula (default) or export a profile as a `.lumas` modpack. |
| [`explain`](explain.md) | Display the explanation for a validator code (such as `L203` or `203`) in the selected language. |
| [`verify`](verify.md) | Verify that a `.luma` or `.lumas` file matches the exact output produced from its source folder. |
| [`build`](build.md) | Compile a mod's LumaScript and C source code for every supported platform. |
| [`run`](run.md) | Launch the installed Nebula with a mod. Mod folders are packed, installed, and run in Dev Mode with live hot-reload until you close the game. On Nebula releases with Dev Mode, edits to code, textures, shaders, tables, messages, and `luma.json` reload using isolated session saves; on older releases, code reloads live. |
| [`install`](install.md) | Install a mod or modpack into Nebula's mods directory without launching the game. Folders are packed first, `.luma` files are validated, modpacks are checked, and bundled dependencies such as LumaKit are installed automatically when missing. |
| [`test`](test.md) | Build a mod, execute its LumaScript test blocks and `tests/**/test.json` suites headlessly in Nebula, and print detailed results for each check. |
| [`format`](format.md) | Format LumaScript files with four-space indentation per open delimiter, at most one consecutive blank line, and LF line endings, leaving strings and comments untouched. |
| [`add`](add.md) | Add a validated entry, asset, or component to a mod folder (for example, `add need lumakit <folder>`, `add option balls <folder> --kind number --default 3 --name Balls`, `add file title.arc <folder> --at LayoutData/Title.arc`, or `add character <model.glb> <folder> --replaces mario`). |
| [`convert`](convert.md) | Convert an existing Wii mod (Riivolution pack, disc-layout folder, loose files, texture pack, or Gecko code list) into a Nebula mod folder with assets cooked for Nebula. |
| [`switch`](switch.md) | Make one `.luma` mod from the HD textures and cutscenes of your own copy of the Switch version, for personal use. |
| [`lsp`](lsp.md) | Start the Language Server Protocol server over `stdin` and `stdout` for LumaScript editor integration (diagnostics, completion, hover, go to definition, and rename). |
| [`services`](services.md) | List every SDK service function and its availability: `script` (callable from LumaScript), `native` (C mods only, by design), or `c` (C mods only). |
| [`target`](target.md) | List, select, install, or synchronize game targets (the Nebula releases that mods target). |
| [`import`](import.md) | Import game files for the active target from your disc image without requiring a Nebula installation. |
| [`update`](update.md) | Check for a newer LumaLink release and install it on Windows, or print the download URL on Linux and macOS. |

## Options of every command

| Option | Description |
|---|---|
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |
| `-h, --help` | Print help information. |
| `-V, --version` | Print the LumaLink version. |
