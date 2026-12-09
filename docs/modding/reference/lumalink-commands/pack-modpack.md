---
title: lumalink pack-modpack
shortTitle: pack-modpack
intro: Write a modpack folder (pack.json, its mods' .luma files under mods/, media/) as a .lumas, after the game's pack check passes it as written.
contentType: reference
---

## About lumalink pack-modpack

Write a modpack folder (pack.json, its mods' .luma files under mods/, media/) as a .lumas, after the game's pack check passes it as written.

## Example

```shell
lumalink pack-modpack my-pack
```

## Usage

```text
lumalink pack-modpack [OPTIONS] <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | The modpack folder. |

## Options

| Option | Description |
|---|---|
| `-o, --output <FILE>` | The .lumas to write. Default: <id>-<version>.lumas beside the folder. |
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
* [pack.json](../pack-json.md)
