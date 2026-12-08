---
title: lumalink services
shortTitle: services
intro: List every service function of the game's SDK and whether scripts can call it: script, native (C mods only, by design) or c (C mods only).
contentType: reference
---

## About lumalink services

List every service function of the game's SDK and whether scripts can call it: script, native (C mods only, by design) or c (C mods only).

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
| `--sdk <FOLDER>` | The folder with the game's luma.h. Default: LUMA_INCLUDE, then the installed game's sdk. |
| `--unreachable` | Only what scripts cannot reach. |
| `--forms` | Each function's form as a script calls it: `form`, the service, the function, then the form, or `-` for one a script does not call by name; a `wait` line after it for a request a task may wait. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.
