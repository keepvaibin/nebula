---
title: lumalink update
shortTitle: update
intro: Look for a newer LumaLink and install it. On Linux and macOS, print where to download it.
contentType: reference
---

## About lumalink update

Look for a newer LumaLink and install it. On Linux and macOS, print where to download it.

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
| `--check` | Only say whether a newer version is out. |
| `--check-at-start <KEY=VALUE>` | Whether LumaLink looks for updates by itself (the window when it opens, a command at most once a day): on or off. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.
