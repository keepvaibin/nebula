---
title: lumalink profile
shortTitle: profile
intro: List your Nebula mod profiles or export a profile as a shareable `.lumas` modpack.
contentType: reference
---

## About lumalink profile

`lumalink profile` manages your mod profiles in Nebula. By default, it lists available profiles; with the `export` action, it packages a profile into a distributable `.lumas` modpack.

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
| `[ACTION]` | Action to perform: `list` (default) or `export`. |
| `[NAME]` | For `export`: profile to export, identified by index or name as shown by `list`. Default: the currently active mod list. |

## Options

| Option | Description |
|---|---|
| `-o, --output <FILE>` | For `export`: destination path for the `.lumas` archive. Default: `<id>-<version>.lumas` in the current working directory. |
| `--id <ID>` | For `export`: modpack identifier, following the same naming rules as mod IDs. |
| `--name <NAME>` | For `export`: display name shown to players. Default: the profile's name. |
| `--summary <TEXT>` | For `export`: single-line summary describing the modpack. |
| `--author <AUTHOR>` | Modpack author name (repeatable). |
| `--pack-version <VERSION>` | For `export`: semver version for the modpack. Default: `1.0.0`. |
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions) used to validate mod code. Default: the installed Nebula's metadata if it matches the target release and is not older than the Mod SDK that comes with LumaLink, otherwise the metadata in that SDK. |
| `--platform <PLATFORM>` | Target platform to check code for (repeatable). Default: the seven platforms that run mod code. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`) containing game files, tables, and keys. Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads only the paths passed via `--game` and `--names`, and reports skipped rules whose inputs were omitted. |
| `--mods <FOLDER>` | Directory containing dependency mods (mod folders and `.luma` files). If omitted, LumaLink searches beside the mod folder, in the installed Nebula's mods directory, and in bundled mods. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [Packing and sharing a mod](../../how-tos/packing-and-sharing-a-mod.md)
