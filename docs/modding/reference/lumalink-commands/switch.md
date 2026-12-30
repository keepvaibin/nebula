---
title: lumalink switch
shortTitle: switch
intro: Make one `.luma` mod from the HD textures and cutscenes of your own copy of the Switch version.
contentType: reference
---

## About lumalink switch

`lumalink switch` reads an extracted copy of Super Mario Galaxy for Switch and writes one `.luma` file with its HD textures and its nine HD cutscenes. The sound and subtitles of the cutscenes still come from your Wii disc. The command only reads the folder and never changes it.

The mod needs Nebula 2.1.0 or newer.

> [!IMPORTANT]
> The finished mod contains files from your own copy of the game. Please keep it for yourself and don't share it.

## Examples

Textures and cutscenes for every system:

```shell
lumalink switch "path/to/romfs" -o switch-hd.luma
```

Only the textures:

```shell
lumalink switch "path/to/romfs" --skip-movies
```

## Usage

```text
lumalink switch [OPTIONS] <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | The extracted game: its `romfs` folder, or the folder that holds it. |

## Options

| Option | Description |
|---|---|
| `-o, --output <FILE>` | Destination path for the `.luma` file. Default: `switch-hd.luma` in the current folder. The file must not exist yet. |
| `--skip-movies` | Leave out the cutscenes. |
| `--windows-only` | Keep the cutscenes in their original format (VP9 in `.webm`). This is quick and doesn't need FFmpeg, but they only play on Windows. |
| `--names <FOLDER>` | Path to the game metadata directory (function tables and type definitions). Default: the installed Nebula's metadata if it matches the target release and is not older than the Mod SDK that comes with LumaLink, otherwise the metadata in that SDK. |
| `--platform <PLATFORM>` | Target platform to check code for (repeatable). Default: the seven platforms that run mod code. |
| `--game <FILE>` | Path to your imported game archive (`game.pak`). Default: the installed Nebula's `game.pak` if it matches the target release, otherwise the disc imported for the target. |
| `--no-installed` | Ignore the installed copy of Nebula. Reads only the paths passed via `--game` and `--names`, and reports skipped rules whose inputs were omitted. |
| `--mods <FOLDER>` | Directory containing dependency mods. This mod has none. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

## Cutscenes and FFmpeg

The Switch cutscenes are VP9 videos, which Nebula can only play on Windows. If [FFmpeg](https://ffmpeg.org/download.html) with the `libsvtav1` encoder is on your `PATH`, LumaLink converts them to Nebula's `.nmov` format, which plays on every system. This can take a while.

Without FFmpeg, LumaLink includes the original videos for Windows and prints the command that installs FFmpeg on your system. Install it and run `lumalink switch` again if you want cutscenes that play everywhere.

## Further reading

* [HD cutscenes & Switch (Hagi) assets](../../get-started/hd-cutscenes-and-switch-assets.md)
* [Installing mods](../../get-started/installing-mods.md)
