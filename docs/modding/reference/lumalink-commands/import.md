---
title: lumalink import
shortTitle: import
intro: Import game files for the active target from your disc image without requiring Nebula to be installed.
contentType: reference
---

## About lumalink import

`lumalink import` reads your disc image and prepares the game files that LumaLink uses to validate and pack mods for the active target, matching what Nebula Setup generates.

You only need `lumalink import` when Nebula is not installed, or when the installed Nebula release differs from your active target, since LumaLink does not include any game files.

If an import fails, any previously imported game files remain intact.

## Example

```shell
lumalink import "Super Mario Galaxy.iso"
lumalink import --remove
```

## Usage

```text
lumalink import [OPTIONS] [DISC]
```

## Arguments

| Argument | Description |
|---|---|
| `[DISC]` | Path to your disc image (`.iso`, `.rvz`, `.wbfs`, or any other format Nebula supports) or an extracted disc directory. |

## Options

| Option | Description |
|---|---|
| `--remove` | Delete the imported game files for the active target. |
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

## Where the files go

Imported game files are stored under the target's directory inside LumaLink's data directory, separate from any Nebula installation. Commands use these files automatically when `--game` is omitted and the installed Nebula does not match the active target. Run `lumalink target list` to check whether a target has imported game files.

In the LumaLink window, **Settings** provides the same actions under **Import your disc** and **Remove the imported game files**.

## Further reading

* [lumalink target](target.md)
* [Installing LumaLink](../../get-started/installing-lumalink.md)
