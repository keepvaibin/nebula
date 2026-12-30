---
title: lumalink check
shortTitle: check
intro: Validate a mod folder, `.luma` package, or `.lumas` modpack using Nebula's validator and script checker.
contentType: reference
---

## About lumalink check

`lumalink check` validates a mod folder, `.luma` package, modpack folder, or `.lumas` modpack with Nebula's validator and reports every finding. For mod folders, it also checks all LumaScript source files.

## Example

```shell
lumalink check moon-jump
```

## Usage

```text
lumalink check [OPTIONS] <PATH>
```

## Arguments

| Argument | Description |
|---|---|
| `<PATH>` | Path to a mod folder, `.luma` file, modpack folder, or `.lumas` file. |

## Options

| Option | Description |
|---|---|
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions) used to validate mod code. Default: the installed Nebula's metadata if it matches the target release and is not older than the Mod SDK that comes with LumaLink, otherwise the metadata in that SDK. |
| `--platform <PLATFORM>` | Target platform to check code for (repeatable). Default: the seven platforms that run mod code. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`) containing game files, tables, and keys. Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads only the paths passed via `--game` and `--names`, and reports skipped rules whose inputs were omitted. |
| `--mods <FOLDER>` | Directory containing dependency mods (mod folders and `.luma` files). If omitted, LumaLink searches beside the mod folder, in the installed Nebula's mods directory, and in bundled mods. |
| `--json` | Output the validation report as JSON. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
Diagnostic findings report the same validator codes shown in Nebula.

## Further reading

* [Validator rules](../validator-rules.md)
