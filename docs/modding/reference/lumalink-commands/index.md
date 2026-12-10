---
title: LumaLink commands
shortTitle: LumaLink commands
intro: Every command of the lumalink command-line tool, with its arguments and options.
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

Run `lumalink COMMAND --help` to print any command's help, or `lumalink --help` for the list.

The LumaLink window runs the same commands from buttons. For each button and its command, see [The LumaLink window](window.md).

| Command | Description |
|---|---|
| [`new`](new.md) | Start a mod: a folder with its luma.json and an empty base layer. |
| [`check`](check.md) | Check a mod folder, a .luma or a .lumas with the game's own validator and list every problem; a mod folder's scripts with the script checker too. |
| [`pack`](pack.md) | Write a mod folder as a .luma, after the validator passes it with every rule checked. |
| [`list`](list.md) | List what is in a .luma, or a kind of thing in your imported game. |
| [`extract`](extract.md) | Write files out of a .luma, or out of your imported game. |
| [`pack-modpack`](pack-modpack.md) | Write a modpack folder (pack.json, its mods' .luma files under mods/, media/) as a .lumas, after the game's pack check passes it as written. |
| [`profile`](profile.md) | The player's mod profiles in Nebula: list them (the default), or export one as a .lumas. |
| [`explain`](explain.md) | Say what a validator code (L203, or 203) means, in a language. |
| [`verify`](verify.md) | Check that a .luma or .lumas is exactly what its folder packs to. |
| [`build`](build.md) | Build a mod's code (LumaScript and C) for every platform the game runs on. |
| [`run`](run.md) | Start the installed game with a mod: a folder is packed first, then imported into the game's mods. A mod folder plays in dev mode until the game is closed: each change is put into the running game and reloaded. With a Nebula that has Dev Mode, that is its code, textures, shaders, tables, messages and luma.json, on saves of the session's own; with an older one, its code. |
| [`install`](install.md) | Import a mod into the installed game's mods without starting the game, as the game's Mods page imports one: a folder is packed first, a .luma is checked, a modpack passes the game's pack check. What it needs that the game's mods lack is imported first when Nebula ships it (LumaKit). |
| [`test`](test.md) | Build the mod, run its test blocks and each tests/**/test.json in the game (hidden, silent), and print each test and check with what was found. |
| [`format`](format.md) | Format LumaScript files: four spaces of indent for each open bracket, at most one blank line, LF line ends. Strings and comments are not changed. |
| [`add`](add.md) | Add a part to a mod by command, checked before it is kept: `add need lumakit <folder>`, `add option balls <folder> --kind number --default 3 --name Balls`, `add file title.arc <folder> --at LayoutData/Title.arc`, `add character <model.glb> <folder> --replaces mario`. |
| [`convert`](convert.md) | Convert a published mod (Riivolution pack, disc-layout folder, loose files, texture pack, Gecko list) to a mod folder, each file cooked as the game cooks it. |
| [`lsp`](lsp.md) | The editor server: the Language Server Protocol over stdin and stdout for a mod's LumaScript (errors, completion, hover, go to definition, rename). |
| [`services`](services.md) | List every service function of the game's SDK and whether scripts can call it: script, native (C mods only, by design) or c (C mods only). |
| [`target`](target.md) | List the game targets, choose one, add a target's SDK, or sync the installed Nebula's own target. A target is the Nebula release a mod is made for. |
| [`import`](import.md) | Prepare the game files for the chosen target from your own disc image, as Nebula's Setup does. Nebula need not be installed. |
| [`update`](update.md) | Look for a newer LumaLink and install it. On Linux and macOS, print where to download it. |

## Options of every command

| Option | Description |
|---|---|
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |
| `-h, --help` | Print this help. |
| `-V, --version` | Print LumaLink's version. |
