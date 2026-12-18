---
title: lumalink explain
shortTitle: explain
intro: Display the explanation for a validator error code in the selected language.
contentType: reference
---

## About lumalink explain

`lumalink explain` prints the detailed explanation for a validator code (such as `L203` or `203`) in the active language.

## Example

```shell
lumalink explain L505
```

## Usage

```text
lumalink explain [OPTIONS] <CODE>
```

## Arguments

| Argument | Description |
|---|---|
| `<CODE>` | Validator code to look up (for example, `L203` or `203`). |

## Options

| Option | Description |
|---|---|
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
Diagnostic findings report the same validator codes shown in Nebula.

## Further reading

* [Validator rules](../validator-rules.md)
