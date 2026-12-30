---
title: lumalink pack-modpack
shortTitle: pack-modpack
intro: Validate and package a modpack folder into a distributable `.lumas` archive.
contentType: reference
---

## About lumalink pack-modpack

`lumalink pack-modpack` validates a modpack folder (`pack.json`, member `.luma` files under `mods/`, and optional `media/` assets) against Nebula's modpack checks and writes a `.lumas` archive when validation passes.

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
| `<FOLDER>` | Path to the modpack folder. |

## Options

| Option | Description |
|---|---|
| `-o, --output <FILE>` | Destination path for the `.lumas` archive. Default: `<id>-<version>.lumas` alongside `<FOLDER>`. |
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
* [pack.json](../pack-json.md)
