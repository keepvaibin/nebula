---
title: lumalink convert
shortTitle: convert
intro: Convert a published mod (Riivolution pack, disc-layout folder, loose files, texture pack, Gecko list) to a mod folder, each file cooked as the game cooks it.
contentType: reference
---

## About lumalink convert

Convert a published mod (Riivolution pack, disc-layout folder, loose files, texture pack, Gecko list) to a mod folder, each file cooked as the game cooks it.

## Example

```shell
lumalink convert MyRiivolutionMod moon-jump
```

## Usage

```text
lumalink convert [OPTIONS] <PATH> <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | The mod folder to write; it must not exist. |
| `<PATH>` | The mod: a folder, an archive (.zip, .7z, .rar) or a file. |

## Options

| Option | Description |
|---|---|
| `--game <FILE>` | Your imported game (Nebula's game.pak): files are placed and textures named against it. |
| `--name <NAME>` | The mod's name, in place of the pack's or the file's. |
| `--author <AUTHOR>` | Who made it (repeat for several), in place of the pack's authors. |
| `--accept-losses` | Write the mod without the files the game cannot use, naming each. |
| `--base <DISC>` | Your own disc (an image or an extracted folder): patches that write part of a file are applied to its bytes, and a changed program is compared with its program. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.

## Further reading

* [Converting existing mods](../../how-tos/converting-existing-mods.md)
