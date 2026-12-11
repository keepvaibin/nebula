---
title: lumalink verify
shortTitle: verify
intro: Check that a .luma or .lumas is exactly what its folder packs to.
contentType: reference
---

## About lumalink verify

Check that a .luma or .lumas is exactly what its folder packs to.

## Example

```shell
lumalink verify moon-jump.luma --source moon-jump
```

## Usage

```text
lumalink verify --source <FOLDER> [OPTIONS] <FILE>
```

## Arguments

| Argument | Description |
|---|---|
| `<FILE>` | The .luma or .lumas file. |

## Options

| Option | Description |
|---|---|
| `--source <FOLDER>` | The mod or modpack folder it was packed from. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.
