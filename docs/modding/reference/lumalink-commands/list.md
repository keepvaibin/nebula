---
title: lumalink list
shortTitle: list
intro: List the contents of a `.luma` or `.lumas` package, or query assets in your imported game archive.
contentType: reference
---

## About lumalink list

`lumalink list` lists the files inside a `.luma` or `.lumas` archive, or queries tables, models, messages, sounds, and files from your imported game archive.

## Example

```shell
lumalink list moon-jump.luma
lumalink list tables --game game.pak Kuribo
lumalink list sounds JUMP
```

## Usage

```text
lumalink list [OPTIONS] <ITEM> [FILTER]
```

## Arguments

| Argument | Description |
|---|---|
| `[FILTER]` | Optional filter: a path or column substring for `tables` and `models`, a directory prefix for `files`, or a language name for `messages`. |
| `<ITEM>` | Path to a `.luma` or `.lumas` file, or a game asset category to list: `tables`, `models`, `messages`, `sounds`, or `files`. |

## Options

| Option | Description |
|---|---|
| `--game <FILE>` | Path to your imported game archive (`game.pak`) containing game files, tables, and keys. Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--self <FILE>` | Path to the game metadata file used to resolve table column names. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
