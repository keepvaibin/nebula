---
title: lumalink profile
shortTitle: profile
intro: The player's mod profiles in Nebula: list them (the default), or export one as a .lumas.
contentType: reference
---

## About lumalink profile

The player's mod profiles in Nebula: list them (the default), or export one as a .lumas.

## Example

```shell
lumalink profile list
lumalink profile export Speedrun --id me.speedrun --summary "My speedrun mods." --author me
```

## Usage

```text
lumalink profile [OPTIONS] [ACTION] [NAME]
```

## Arguments

| Argument | Description |
|---|---|
| `[ACTION]` | list (the default) or export. |
| `[NAME]` | export: the profile, by its number or its name as list shows it. Default: the list that is on now. |

## Options

| Option | Description |
|---|---|
| `-o, --output <FILE>` | export: the .lumas to write. Default: <id>-<version>.lumas here. |
| `--id <ID>` | export: the modpack's id, with the same rules as a mod's. |
| `--name <NAME>` | export: the modpack's name, as players see it. Default: the profile's. |
| `--summary <TEXT>` | export: one line on what the modpack holds. |
| `--author <AUTHOR>` | Who made it (repeat for several). |
| `--pack-version <VERSION>` | export: the modpack's version. Default: 1.0.0. |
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

* [Packing and sharing a mod](../../how-tos/packing-and-sharing-a-mod.md)
