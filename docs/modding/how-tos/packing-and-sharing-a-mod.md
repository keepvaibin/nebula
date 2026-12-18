---
title: Packing and sharing a mod
shortTitle: Pack and share a mod
intro: Package your mod directory into a single .luma file or bundle multiple mods into a .lumas modpack that players can import on any platform.
contentType: how-tos
---

## About `.luma` files

A `.luma` archive bundles your entire mod: `luma.json`, layers, replacement files, custom assets, and compiled native libraries for every target platform. A single `.luma` file runs on Windows, Linux, macOS, Android, and iOS—players never need LumaLink.

> [!NOTE]
> On iPhone and iPad, Nebula loads content-only mods without compiled code or scripts because iOS prohibits apps from loading external executable code.

## Packing a mod

1. Set a semantic version (`MAJOR.MINOR.PATCH`, such as `1.2.0`) in `luma.json`. Increment it for every release so players and dependent mods can distinguish versions.
1. If your mod includes code, compile native libraries for all platforms:

   ```shell
   lumalink build MOD-FOLDER
   ```

1. Package the mod directory into a `.luma` file:

   ```shell
   lumalink pack MOD-FOLDER
   ```

   LumaLink validates your mod against all Nebula rules before writing output. If any error occurs, no archive is created. When validation passes, LumaLink writes `MOD-ID-VERSION.luma` beside your mod directory (use `-o FILE` to specify another output path).

To verify that every dependency in `needs` resolves cleanly, pass the directory containing those mods with `--mods FOLDER`. For all options, see [lumalink pack](../reference/lumalink-commands/pack.md).

## Verifying a `.luma` archive

Before distributing a `.luma` file, validate the packaged archive the same way Nebula does:

```shell
lumalink check MOD-ID-VERSION.luma
```

To verify bit-for-bit reproducibility against your source directory, run:

```shell
lumalink verify MOD-ID-VERSION.luma --source MOD-FOLDER
```

For more information, see [lumalink check](../reference/lumalink-commands/check.md) and [lumalink verify](../reference/lumalink-commands/verify.md).

## Sharing a mod

Distribute the `.luma` file directly. When posting your release:

* List any third-party mods required in `needs`. You do not need to distribute LumaKit—Nebula ships it by default.
* Explain why your mod requests each declared permission. Nebula displays your `--why` descriptions to players before enabling the mod.

## Packing a modpack

A modpack (`.lumas`) bundles multiple `.luma` mods into one archive with a predefined load order, default enabled states, and option presets. Players import `.lumas` files the same way they import `.luma` files.

1. Scaffold a modpack project from the `modpack` template, which creates `pack/` and a starter texture pack under `members/`:

   ```shell
   lumalink new MY-PACK --id me.mypack --name "My pack" --summary "Two mods together." --author me --template modpack
   ```

1. Pack each member mod into `pack/mods/`:

   ```shell
   lumalink pack MY-PACK/members/MEMBER-FOLDER -o MY-PACK/pack/mods/MEMBER.luma
   ```

1. List each member in the `mods` array of `pack/pack.json` in desired load order (`{ "file": "mods/MEMBER.luma" }`). Each entry supports these optional fields:

   | Key | Description |
   | --- | --- |
   | `required` | When `true` (default), the member is locked enabled with the modpack. When `false`, players can disable it individually. |
   | `enabled_by_default` | Whether the member starts enabled on import (default `true`). Required members must be enabled by default. |
   | `role` | Short label describing the member's role (1 to 32 characters). |
   | `note` | One-line note shown to players about this member (1 to 200 characters). |

   For all `pack.json` fields—including option overrides and external member references—see [pack.json](../reference/pack-json.md).

1. Build the `.lumas` archive:

   ```shell
   lumalink pack-modpack MY-PACK/pack
   ```

   LumaLink populates each member's ID, version, and checksum, runs full validation, and writes `ID-VERSION.lumas` beside `pack/`. If validation fails, no file is written.

Validate or verify an existing `.lumas` archive with `lumalink check FILE.lumas` and `lumalink verify FILE.lumas --source MY-PACK/pack`. For all options, see [lumalink pack-modpack](../reference/lumalink-commands/pack-modpack.md).

To test a `.lumas` file locally in Nebula, run `lumalink install FILE.lumas` or open it in LumaLink and click **Add to Nebula**. See [lumalink install](../reference/lumalink-commands/install.md).

## Exporting a Nebula mod profile as a modpack

Use `lumalink profile` to export one of your saved Nebula mod profiles directly into a shareable `.lumas` modpack:

```shell
lumalink profile list
lumalink profile export Speedrun --id me.speedrun --summary "My speedrun mods." --author me
```

* `lumalink profile list` displays **Your list** (currently active mods), each numbered profile, and **Vanilla** (all mods disabled), along with active mod counts.
* `lumalink profile export` accepts a profile name or number—or exports your active list if omitted. Every enabled `.luma` mod becomes an optional member (enabled by default) carrying your configured option values.
* Non-`.luma` entries (Riivolution packs, loose files, or legacy texture packs) cannot be embedded in a modpack; LumaLink skips and lists them. If a profile references a mod that is no longer installed, export stops and names the missing mod.

For all options, see [lumalink profile](../reference/lumalink-commands/profile.md).

## How players install mods

Players import a `.luma` or `.lumas` archive directly in Nebula:

* **Windows, Linux, and macOS:** Drag and drop the file onto the Nebula window, or open **Settings** > **Mods** > **Import file**.
* **Android:** Open the file with Nebula from a file manager, or open **Settings** > **Mods** > **Import file**.

Nebula validates the archive immediately and rejects files with errors. Valid mods activate on the next launch. If the mod contains code or requests permissions, Nebula prompts the player for approval first.

## Further reading

* [Creating a mod](creating-a-mod.md)
* [About permissions](../concepts/permissions.md)
* [When a mod fails](../concepts/when-a-mod-fails.md)
