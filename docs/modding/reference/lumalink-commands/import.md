---
title: lumalink import
shortTitle: import
intro: Prepare the game files for the chosen target from your own disc image, as Nebula's Setup does. Nebula need not be installed.
contentType: reference
---

## About lumalink import

Prepare the game files for the chosen target from your own disc image, as Nebula's Setup does. Nebula need not be installed.

`lumalink import` reads your own disc image and writes the game files that the chosen target's mods are checked and packed against, as Nebula's Setup does. You need it only when Nebula is not installed, or when the installed Nebula is another release than the target's. LumaLink never ships game files.

If the import fails, the files you had stay as they were.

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
| `[DISC]` | Your disc image (.iso, .rvz, .wbfs and the others Nebula reads) or an extracted disc folder. |

## Options

| Option | Description |
|---|---|
| `--remove` | Remove the game files imported for the chosen target. |
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

## Where the files go

The game files go into the target's folder in LumaLink's data folder, apart from Nebula's own. Commands use them when no `--game` is given and the installed Nebula is not the target's release. `lumalink target list` shows whether a target has them.

In the LumaLink window, **Settings** has the same import under **Import your disc**, and **Remove the imported game files** to delete them.

## Further reading

* [lumalink target](target.md)
* [Installing LumaLink](../../get-started/installing-lumalink.md)
