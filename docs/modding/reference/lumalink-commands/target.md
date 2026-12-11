---
title: lumalink target
shortTitle: target
intro: List the game targets, choose one, add a target's SDK, or sync the installed Nebula's own target. A target is the Nebula release a mod is made for.
contentType: reference
---

## About lumalink target

List the game targets, choose one, add a target's SDK, or sync the installed Nebula's own target. A target is the Nebula release a mod is made for.

Each target has its mod SDK: the game's self-description, the headers for C mods and LumaKit. LumaLink comes with the SDK of the Nebula release it was made with, so you can build, check and pack mods with no Nebula installed.

`lumalink run` and `lumalink test` start Nebula only when the installed Nebula is the target's release. With another release installed, they stop and name the release to install. They never start another Nebula.

## Example

```shell
lumalink target list
lumalink target use 2.0
lumalink target add Nebula-2.0.0-ModSDK.zip
lumalink target sync
```

## Usage

```text
lumalink target [OPTIONS] [ACTION] [VALUE]
```

## Arguments

| Argument | Description |
|---|---|
| `[ACTION]` | list (the default), use, add or sync. |
| `[VALUE]` | use: the target. add: the SDK's folder or .zip. |

## Options

| Option | Description |
|---|---|
| `-h, --help` | Print this help. |
| `--language <LANGUAGE>` | The language LumaLink and the validator speak: one of the game's 14, by its name in the game (UsEnglish, EuGerman, JpJapanese...). Default: UsEnglish. |
| `--target <TARGET>` | The game target: its id (nebula-2.0), its short id (2.0) or its name. Default: LUMALINK_TARGET, then the one chosen with lumalink target use, then the newest. |

## Choosing a target

The target comes from, in this order:

1. The `--target` option of any command.
2. The `LUMALINK_TARGET` environment variable.
3. The one you chose with `lumalink target use`.
4. The newest target LumaLink has.

`lumalink target list` marks the chosen target with `*`. For each target it shows where its SDK is, whether its game files are imported and whether the installed Nebula matches it.

## Adding a target

Each Nebula release publishes its mod SDK as `Nebula-<version>-ModSDK.zip` on its release page. `lumalink target add` takes that .zip or its unpacked folder. LumaLink refuses an SDK that holds game files, programs or links, and it adds nothing then.

`lumalink target sync` adds the installed Nebula's own target the same way, from the self-description, headers and mods it installed. A Nebula newer than every target LumaLink has is then a target with no LumaLink update. A Nebula too old to describe its target is refused.

The targets that come with LumaLink are in the `targets` folder beside its program, and `target list` says "comes with LumaLink" for them.

Added targets go to LumaLink's data folder (`LUMALINK_DATA`, when it is set). Uninstalling LumaLink removes them, and it keeps your mods.

## Further reading

* [lumalink import](import.md)
* [Installing LumaLink](../../get-started/installing-lumalink.md)
