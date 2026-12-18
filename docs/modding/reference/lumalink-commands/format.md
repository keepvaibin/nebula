---
title: lumalink format
shortTitle: format
intro: Format LumaScript source files with canonical indentation, spacing, and LF line endings.
contentType: reference
---

## About lumalink format

`lumalink format` formats LumaScript (`.lum`) files using four spaces per open delimiter, at most one consecutive blank line, and LF line endings. String literals and comments are preserved unchanged.

## Example

```shell
lumalink format moon-jump/source
```

## Usage

```text
lumalink format [OPTIONS] <PATH>...
```

## Arguments

| Argument | Description |
|---|---|
| `<PATH>...` | One or more `.lum` files or directories (directories are searched recursively for `.lum` files). |

## Options

| Option | Description |
|---|---|
| `--check` | Check formatting without modifying files. Prints any unformatted file paths and exits with status `1` if changes are needed. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
