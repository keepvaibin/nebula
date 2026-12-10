---
title: lumalink new
shortTitle: new
intro: Start a mod: a folder with its luma.json and an empty base layer.
contentType: reference
---

## About lumalink new

Start a mod: a folder with its luma.json and an empty base layer.

## Example

```shell
lumalink new moon-jump --id moon.jump --name "Moon jump" --summary "Hold jump to rise." --author me
lumalink new moon-hud --id moon.hud --name "Moon HUD" --summary "Coins in a corner." --author me --template hud-overlay
```

## Usage

```text
lumalink new --id <ID> --name <NAME> --summary <TEXT> --author <AUTHOR>... [OPTIONS] <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | The folder to make; it must not exist. |

## Options

| Option | Description |
|---|---|
| `--id <ID>` | The mod's id: 3 to 64 of a-z, 0-9, '-' and '.', starting with a letter, with no '..' and not ending in '.'. |
| `--name <NAME>` | The mod's name, as players see it. |
| `--summary <TEXT>` | One line on what the mod does. |
| `--author <AUTHOR>` | Who made it (repeat for several). |
| `--template <TEMPLATE>` | The starter: blank (the default), texture-pack, music-pack, gameplay-script, custom-actor, custom-galaxy, hud-overlay, library or modpack. Each but modpack comes with a test. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.

## Further reading

* [Quickstart for Nebula mods](../../get-started/quickstart.md)
* [Creating a mod](../../how-tos/creating-a-mod.md)
* [luma.json](../luma-json.md)
