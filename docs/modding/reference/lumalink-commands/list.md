---
title: lumalink list
shortTitle: list
intro: List what is in a .luma, or a kind of thing in your imported game.
contentType: reference
---

## About lumalink list

List what is in a .luma, or a kind of thing in your imported game.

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
| `[FILTER]` | Only those whose path or column holds this (tables, models); the folder (files); the language (messages). |
| `<ITEM>` | A .luma or .lumas file, or what to list from your imported game: tables, models, messages, sounds or files. |

## Options

| Option | Description |
|---|---|
| `--game <FILE>` | Your imported game (Nebula's game.pak): its files, tables and keys. Default: the installed Nebula's when it is the target's release, else the disc imported for the target. |
| `--self <FILE>` | The game's self-description, for the names of table columns. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.
