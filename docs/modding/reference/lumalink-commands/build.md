---
title: lumalink build
shortTitle: build
intro: Compile a mod's LumaScript and C source code for every platform Nebula supports.
contentType: reference
---

## About lumalink build

`lumalink build` compiles a mod's LumaScript and C source code for every platform that executes mod code.

Nebula runs mod code on seven platforms: Windows x64, Linux x64, Linux ARM64, macOS ARM64, macOS x64, Android ARM64, and Android x64. When you omit `--platform`, `lumalink build` targets all seven platforms plus any additional platforms already declared by the mod, and reports why the remaining platforms were skipped:

* **Windows on ARM**: runs Nebula's x64 build, which loads the mod's `windows-x64` binary.
* **iOS (iPhone and iPad)**: prohibits apps from dynamically loading external code, so mods containing scripts or native code are disabled on iOS.

You can still compile for either platform explicitly by passing `--platform`. LumaKit ships binaries for all nine platforms, so mods that depend on LumaKit can build for them as well.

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
| `<FOLDER>` | Path to the mod folder. |

## Options

| Option | Description |
|---|---|
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions) used to validate mod code. Default: the installed Nebula's metadata if it matches the target release and is not older than the Mod SDK that comes with LumaLink, otherwise the metadata in that SDK. |
| `--sdk <FOLDER>` | Path to the directory containing `luma.h`. Resolution order: `--sdk`, `LUMA_INCLUDE`, then the metadata directory's `sdk` folder. |
| `--clang <FILE>` | Path to the `clang` executable. Resolution order: `--clang`, `LUMALINK_CLANG`, the `clang` bundled with LumaLink, the standard LLVM installation directory, then `PATH`. |
| `--work <FOLDER>` | Directory to retain generated C intermediate files. Default: a temporary directory that is deleted after the build finishes. |
| `--platform <PLATFORM>` | Target platform to build for (repeatable). Default: the seven platforms that run mod code, plus any platforms already listed by the mod. |
| `--mods <FOLDER>` | Directory containing dependency mods (mod folders and `.luma` files). If omitted, LumaLink searches beside the mod folder, in the installed Nebula's mods directory, and in bundled mods. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads metadata from `--names` and does not resolve dependencies from Nebula's installed mods directory. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [About LumaScript](../../concepts/lumascript.md)
