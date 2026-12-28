---
title: lumalink convert
shortTitle: convert
intro: Convert an existing Wii mod into a Nebula mod folder with assets cooked for Nebula.
contentType: reference
---

## About lumalink convert

`lumalink convert` converts a published Wii mod—including Riivolution packs, disc-layout folders, loose files, texture packs, and Gecko code lists—into a Nebula mod folder, cooking each supported asset into the format Nebula expects.

## Example

```shell
lumalink convert MyRiivolutionMod moon-jump
```

## Usage

```text
lumalink convert [OPTIONS] <PATH> <FOLDER>
```

## Arguments

| Argument | Description |
|---|---|
| `<FOLDER>` | Destination path for the new mod folder, which must not already exist. |
| `<PATH>` | Source mod to convert: a folder, archive (`.zip`, `.7z`, `.rar`), or single file. |

## Options

| Option | Description |
|---|---|
| `--game <FILE>` | Path to your imported game archive (`game.pak`), used to resolve file placement and texture names. |
| `--name <NAME>` | Mod name to use instead of the source pack or filename. |
| `--author <AUTHOR>` | Mod author to record instead of the source pack's authors (repeatable). |
| `--accept-losses` | Write the converted mod while omitting unsupported files, listing each skipped file in the output. |
| `--base <DISC>` | Path to your disc image or extracted disc folder. Used to apply partial-file binary patches and diff modified executables against the base binary. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

All output and help text support the game's 14 languages via `--language`.

## Further reading

* [Converting existing mods](../../how-tos/converting-existing-mods.md)
