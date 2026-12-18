---
title: lumalink services
shortTitle: services
intro: List every SDK service function and whether it is callable from LumaScript or restricted to C mods.
contentType: reference
---

## About lumalink services

`lumalink services` lists every service function exposed by the Nebula SDK and reports its availability tier: `script` (callable from LumaScript), `native` (restricted to C mods by design), or `c` (C mods only).

## Example

```shell
lumalink services
```

## Usage

```text
lumalink services [OPTIONS]
```

## Options

| Option | Description |
|---|---|
| `--sdk <FOLDER>` | Path to the directory containing `luma.h`. Resolution order: `--sdk`, `LUMA_INCLUDE`, then the installed Nebula's `sdk` folder. |
| `--unreachable` | Show only service functions that LumaScript cannot call. |
| `--forms` | Print the LumaScript call form for each function: `form`, service name, function name, and syntax form (or `-` when not callable by name), followed by a `wait` line for async requests that a task can await. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
