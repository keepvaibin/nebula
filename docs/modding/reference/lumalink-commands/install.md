---
title: lumalink install
shortTitle: install
intro: Install a mod or modpack into Nebula's mods directory without starting the game.
contentType: reference
---

## About lumalink install

`lumalink install` imports a mod or modpack into the installed Nebula's mods directory without launching the game, using the same validation pipeline as Nebula's Mods screen. Mod folders are built and packed before installation, `.luma` packages are validated, and modpacks are verified against Nebula's pack rules. If a mod requires a dependency bundled with Nebula (such as LumaKit) that is not yet installed, LumaLink installs that dependency first.

Modpacks (`.lumas` files or modpack folders) are added as a single entry in your mod list. If a modpack fails validation, installation is aborted and all findings are printed.

To install a mod and launch Nebula immediately, use [`lumalink run`](run.md).

## Example

```shell
lumalink install moon-jump
lumalink install my-pack.lumas
lumalink install moon-jump.luma --bin D:\Games\Nebula-portable
```

## Usage

```text
lumalink install [OPTIONS] <PATH> [ARGUMENTS]...
```

## Arguments

| Argument | Description |
|---|---|
| `[ARGUMENTS]...` | Nebula command-line flags passed after `--` to select the mods directory (for example, `--data`). |
| `<PATH>` | Path to a mod folder, `.luma` file, modpack folder, or `.lumas` file. |

## Options

| Option | Description |
|---|---|
| `--bin <FOLDER>` | Nebula directory to install into instead of the default installation. Accepts either a portable copy (storing mods in its local data directory) or a standard install. Resolution order: `--bin`, `LUMALINK_NEBULA`, then the installed Nebula. |
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions) used to validate mod code. Default: the installed Nebula's metadata if it matches the target release, otherwise the target's bundled metadata. |
| `--platform <PLATFORM>` | Target platform to check code for (repeatable). Default: the seven platforms that run mod code. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`) containing game files, tables, and keys. Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads only the paths passed via `--game` and `--names`, and reports skipped rules whose inputs were omitted. |
| `--mods <FOLDER>` | Directory containing dependency mods (mod folders and `.luma` files). If omitted, LumaLink searches beside the mod folder, in the installed Nebula's mods directory, and in bundled mods. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [lumalink run](run.md)
* [Packing and sharing a mod](../../how-tos/packing-and-sharing-a-mod.md)
