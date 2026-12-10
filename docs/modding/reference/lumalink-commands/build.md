---
title: lumalink build
shortTitle: build
intro: Build a mod's code (LumaScript and C) for every platform the game runs on.
contentType: reference
---

## About lumalink build

Build a mod's code (LumaScript and C) for every platform the game runs on.

Nebula runs a mod's code on seven platforms: Windows x64, Linux x64 and ARM64, macOS ARM64 and x64, and Android ARM64 and x64. A build that names no platform makes these, and every other one the mod already lists, and then names the platforms it left out and why: Windows on ARM runs Nebula's x64 build, which loads the mod's `windows-x64` code, and on iPhone and iPad iOS lets no app load code it did not come with, so a mod with code or scripts is off there. Both are built when you name them with `--platform`. LumaKit has code for all nine, so a mod that uses it builds for them too.

## Example

```shell
lumalink build moon-jump
```

## Usage

```text
lumalink build [OPTIONS] <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | The mod folder. |

## Options

| Option | Description |
|---|---|
| `--names <FOLDER>` | The game's self-description folder (function rows and types), for the rules on a mod's code. Default: the installed Nebula's when it is the target's release, else the target's. |
| `--sdk <FOLDER>` | The folder with the game's luma.h. Default: LUMA_INCLUDE, then the self-description folder's sdk. |
| `--clang <FILE>` | The clang to build with. Default: LUMALINK_CLANG, then the clang that comes with LumaLink, then LLVM's own folder, then the system's search path. |
| `--work <FOLDER>` | Keep the generated C in this folder. Default: a temporary folder, removed after. |
| `--platform <PLATFORM>` | A platform to build for (repeat for several). Default: every platform the game runs on, and every one the mod lists already. |
| `--mods <FOLDER>` | Your mod folder: the mods (folders and .luma files) a mod's needs are found in. Without it, they are looked for beside the mod, in the installed game's mods and in the mods that come with the game. |
| `--no-installed` | Leave out the installed game: --names names the self-description, and no needed mod is taken from the installed game's mods. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

Every message and help text is available in each of the game's 14 languages, chosen with `--language`.

## Further reading

* [About LumaScript](../../concepts/lumascript.md)
