---
title: lumalink extract
shortTitle: extract
intro: Extract files from a `.luma` package or from your imported game archive.
contentType: reference
---

## About lumalink extract

`lumalink extract` extracts files from a `.luma` package or from your imported game archive into a destination directory.

## Example

```shell
lumalink extract moon-jump.luma --output moon-jump-files
lumalink extract LayoutData/CoinCounter.arc --output game-files
```

## Usage

```text
lumalink extract --output <FOLDER> [OPTIONS] <PATH> [ENTRY]...
```

## Arguments

| Argument | Description |
|---|---|
| `<PATH>` | Path to a `.luma` file, or an asset path inside your imported game archive. |
| `[ENTRY]...` | Specific entries or directories to extract from a `.luma` package. If you leave this out, all entries are extracted. |

## Options

| Option | Description |
|---|---|
| `-o, --output <FOLDER>` | Destination directory for extracted files. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`) containing game files, tables, and keys. Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--self <FILE>` | Path to the game metadata file used to resolve table column names. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
