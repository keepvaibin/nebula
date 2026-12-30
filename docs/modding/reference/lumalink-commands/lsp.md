---
title: lumalink lsp
shortTitle: lsp
intro: Run the Language Server Protocol server over `stdin` and `stdout` for LumaScript editor integration.
contentType: reference
---

## About lumalink lsp

`lumalink lsp` starts the LumaScript language server over `stdin` and `stdout`, providing diagnostics, code completion, hover documentation, go to definition, and symbol rename for editors that support the Language Server Protocol (LSP).

## Example

```shell
lumalink lsp
```

## Usage

```text
lumalink lsp [OPTIONS]
```

## Options

| Option | Description |
|---|---|
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions) used to validate mod code. Default: the installed Nebula's metadata if it matches the target release and is not older than the Mod SDK that comes with LumaLink, otherwise the metadata in that SDK. |
| `--sdk <FOLDER>` | Path to the directory containing `luma.h`, used to resolve SDK service signatures. Resolution order: `--sdk`, `LUMA_INCLUDE`, then the metadata directory's `sdk` folder. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads only the paths passed via `--game` and `--names`, and reports skipped rules whose inputs were omitted. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [Setting up an editor](../../how-tos/setting-up-an-editor.md)
