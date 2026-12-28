---
title: lumalink new
shortTitle: new
intro: Scaffold a new mod folder with a `luma.json` manifest, base layer, and optional starter template.
contentType: reference
---

## About lumalink new

`lumalink new` creates a new mod folder containing a `luma.json` manifest and an empty base layer, or scaffolds a full starter project when you select a template.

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
| `<FOLDER>` | Destination path for the new mod folder, which must not already exist. |

## Options

| Option | Description |
|---|---|
| `--id <ID>` | Mod identifier: 3 to 64 characters using lowercase letters (`a-z`), digits (`0-9`), hyphens (`-`), and periods (`.`). Must start with a letter, cannot contain `..`, and cannot end with `.`. |
| `--name <NAME>` | Display name shown to players. |
| `--summary <TEXT>` | Single-line summary describing what the mod does. |
| `--author <AUTHOR>` | Mod author name (repeatable). |
| `--template <TEMPLATE>` | Starter template: `blank` (default), `texture-pack`, `music-pack`, `gameplay-script`, `custom-actor`, `custom-galaxy`, `hud-overlay`, `library`, or `modpack`. Every template except `modpack` includes a starter test. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [Quickstart for Nebula mods](../../get-started/quickstart.md)
* [Creating a mod](../../how-tos/creating-a-mod.md)
* [luma.json](../luma-json.md)
