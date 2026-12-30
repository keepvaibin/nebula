---
title: lumalink target
shortTitle: target
intro: List, select, add, or synchronize game targets representing Nebula releases.
contentType: reference
---

## About lumalink target

`lumalink target` manages game targets—the specific Nebula releases that your mods build and validate against. You can list available targets, set the active target, install a release's Mod SDK, or synchronize a target from your installed Nebula.

Every target includes its Mod SDK: game metadata, C headers, and LumaKit. LumaLink bundles the SDK for the Nebula release it shipped with, so you can build, validate, and pack mods without having Nebula installed.

`lumalink run` and `lumalink test` launch Nebula only when the installed release matches the active target. If a different release is installed, both commands stop and report the required Nebula version rather than launching a mismatched build.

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
| `[ACTION]` | Action to perform: `list` (default), `use`, `add`, or `sync`. |
| `[VALUE]` | Target identifier for `use`, or path to a Mod SDK directory or `.zip` archive for `add`. |

## Options

| Option | Description |
|---|---|
| `-h, --help` | Print help information. |
| `--language <LANGUAGE>` | Language for LumaLink and validator messages. Accepts any of the game's 14 language names (`UsEnglish`, `EuGerman`, `JpJapanese`, and so on). Default: `UsEnglish`. |
| `--target <TARGET>` | Target Nebula release, specified by ID (`nebula-2.0`), short ID (`2.0`), or name. Resolution order: `--target`, `LUMALINK_TARGET`, the target set with `lumalink target use`, then the newest installed target. |

## Choosing a target

LumaLink resolves the active target using the following precedence order:

1. The `--target` option passed to the command.
2. The `LUMALINK_TARGET` environment variable.
3. The target selected with `lumalink target use`.
4. The newest target installed in LumaLink.

`lumalink target list` marks the active target with `*` and shows each target's SDK location, whether game files have been imported for it, and whether it matches your installed copy of Nebula.

## Adding a target

Nebula 2.0.0 and 2.0.1 have a Mod SDK archive named `Nebula-<version>-ModSDK.zip` on their release pages. For Nebula 2.0.2 and later, install the game, and LumaLink uses the metadata and headers that come with it. To add an SDK archive, pass the `.zip` or its extracted folder to `lumalink target add`. LumaLink rejects any SDK archive containing game files, executables, or symbolic links and leaves existing targets unchanged.

`lumalink target sync` registers the installed Nebula release as a target using its installed metadata, headers, and bundled mods. This lets you target a newer Nebula release immediately without waiting for a LumaLink update. Nebula builds too old to expose target metadata are rejected.

Bundled targets live in the `targets` directory alongside the `lumalink` executable and appear as bundled entries in `lumalink target list`.

Added targets are stored in LumaLink's data directory (controlled by `LUMALINK_DATA` when set). Uninstalling LumaLink removes added targets while preserving your mod folders.

## Further reading

* [lumalink import](import.md)
* [Installing LumaLink](../../get-started/installing-lumalink.md)
