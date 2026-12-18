---
title: lumalink run
shortTitle: run
intro: Launch Nebula with a mod or modpack, enabling live hot-reload in Dev Mode for mod folders.
contentType: reference
---

## About lumalink run

`lumalink run` installs a mod or modpack into Nebula and launches the game. When you pass a mod folder, LumaLink packs it first and runs Nebula in Dev Mode until you close the game, watching for edits and reloading changes live. On Nebula releases with Dev Mode, code, textures, shaders, tables, messages, and `luma.json` reload using isolated session saves; on older releases, code changes reload live.

In Dev Mode, the target's dev toolkit loads alongside every mod unless you pass `--no-toolkit`. If the mod you are running is the dev toolkit itself (matching the target's toolkit `id`), LumaLink runs your local folder instead of loading the target's bundled copy over it.

## Example

```shell
lumalink run moon-jump
lumalink run moon-jump --dev-save preset:120stars
lumalink run moon-jump --bin D:\Games\Nebula-portable
```

## Usage

```text
lumalink run [OPTIONS] <PATH> [ARGUMENTS]...
```

## Arguments

| Argument | Description |
|---|---|
| `[ARGUMENTS]...` | Additional arguments forwarded to Nebula after `--` (for example, `--seconds`, `--settings`, or `--data`). |
| `<PATH>` | Path to a mod folder, `.luma` file, or `.lumas` file. |

## Options

| Option | Description |
|---|---|
| `--dev-save <MODE>` | Save mode for Dev Mode: `isolated` (default: uses temporary session saves without modifying your main saves), `main` (uses your personal saves), or `preset:120stars` (starts with a 120-star save file). Applies to mod folders on Nebula releases with Dev Mode. |
| `--no-toolkit` | Disable automatic loading of the dev toolkit during Dev Mode sessions. |
| `--bin <FOLDER>` | Nebula directory to launch instead of the default installation. Accepts either a portable copy (using its local data directory) or a standard install. Resolution order: `--bin`, `LUMALINK_NEBULA`, then the installed Nebula. |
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

* [Reloading a mod while playing](../../how-tos/reloading-a-mod-while-playing.md)
