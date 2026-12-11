---
title: lumalink install
shortTitle: install
intro: Import a mod into the installed game's mods without starting the game, as the game's Mods page imports one: a folder is packed first, a .luma is checked, a modpack passes the game's pack check. What it needs that the game's mods lack is imported first when Nebula ships it (LumaKit).
contentType: reference
---

## About lumalink install

Import a mod into the installed game's mods without starting the game, as the game's Mods page imports one: a folder is packed first, a .luma is checked, a modpack passes the game's pack check. What it needs that the game's mods lack is imported first when Nebula ships it (LumaKit).

A mod folder with code is built before it is packed. A modpack, a `.lumas` file or a modpack folder, is added as one entry of your mod list, as the game's Mods page adds one; a pack the game would refuse is not added, and its findings are listed.

To play the mod right away, use `lumalink run`.

## Example

```shell
lumalink install moon-jump
lumalink install my-pack.lumas
lumalink install moon-jump.luma --bin D:\Games\Nebula-portable
```

## Usage

```text
lumalink install [OPTIONS] <PATH> [ARGUMENTS]...
```

## Arguments

| Argument | Description |
|---|---|
| `[ARGUMENTS]...` | The game's arguments that choose its mods folder, after -- (--data...). |
| `<PATH>` | A mod folder, a .luma file, a modpack folder or a .lumas file. |

## Options

| Option | Description |
|---|---|
| `--bin <FOLDER>` | A Nebula folder to import into in place of the installed one: a portable copy (its mods stay in its own data folder) or an install. Default: LUMALINK_NEBULA, then the installed Nebula. |
| `--names <FOLDER>` | The game's self-description folder (function rows and types), for the rules on a mod's code. Default: the installed Nebula's when it is the target's release, else the target's. |
| `--platform <PLATFORM>` | A platform to check the code for (repeat for several). Default: the seven the game runs mods on, as build makes. |
| `--game <FILE>` | Your imported game (Nebula's game.pak): its files, tables and keys. Default: the installed Nebula's when it is the target's release, else the disc imported for the target. |
| `--no-installed` | Leave out the installed game: only what --game and --names name is read, and the rules they would check are named as not checked. |
| `--mods <FOLDER>` | Your mod folder: the mods (folders and .luma files) a mod's needs are found in. Without it, they are looked for beside the mod, in the installed game's mods and in the mods that come with the game. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.

## Further reading

* [lumalink run](run.md)
* [Packing and sharing a mod](../../how-tos/packing-and-sharing-a-mod.md)
