---
title: lumalink update
shortTitle: update
intro: Check for a newer LumaLink release and install it on Windows, or display the download URL on Linux and macOS.
contentType: reference
---

## About lumalink update

`lumalink update` checks for a newer release of LumaLink and installs it automatically on Windows. On Linux and macOS, it prints the download link for the latest release.

## Example

```shell
lumalink update
```

## Usage

```text
lumalink update [OPTIONS]
```

## Options

| Option | Description |
|---|---|
| `--check` | Report whether a newer version is available without downloading or installing it. |
| `--check-at-start <KEY=VALUE>` | Enable or disable automatic update checks (`on` or `off`). When enabled, the desktop window checks on launch and CLI commands check at most once per day. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.
