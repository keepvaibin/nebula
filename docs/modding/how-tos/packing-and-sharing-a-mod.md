---
title: Packing and sharing a mod
shortTitle: Pack and share a mod
intro: Pack a mod folder into one .luma file that players add to Nebula on any platform.
contentType: how-tos
---

## About .luma files

A `.luma` file holds a whole mod: its `luma.json`, layers, files, assets and code for every platform. One `.luma` works on Windows, Linux, macOS, Android and iOS (on iPhone and iPad only a mod without code or scripts, because iOS lets no app load code it did not come with). Players never need LumaLink.

## Packing a mod

1. Set the version in `luma.json`. Use `MAJOR.MINOR.PATCH`, such as `1.2.0`, and raise it with every release, so players and other mods can tell versions apart.
1. If the mod has code, build it for every platform.

   ```shell
   lumalink build MOD-FOLDER
   ```

1. Pack the mod.

   ```shell
   lumalink pack MOD-FOLDER
   ```

   LumaLink checks the mod with every rule first. If the check finds an error, nothing is written. When the check passes, LumaLink writes `MOD-ID-VERSION.luma` beside the folder. To choose another file, use `-o FILE`.

To also check that every mod your mod needs is present, pass the folder that holds them with `--mods FOLDER`. For every option, see [lumalink pack](../reference/lumalink-commands/pack.md).

## Checking a .luma

Before you share a `.luma`, check the file itself the way Nebula will:

```shell
lumalink check MOD-ID-VERSION.luma
```

To confirm that a `.luma` is exactly what its folder packs to, run `lumalink verify MOD-ID-VERSION.luma --source MOD-FOLDER`. For more information, see [lumalink check](../reference/lumalink-commands/check.md) and [lumalink verify](../reference/lumalink-commands/verify.md).

## Sharing a mod

Share the `.luma` file itself. When your mod needs another mod, such as LumaKit, say so where you share it. Nebula ships LumaKit, so players already have it.

If your mod asks for permissions, say what each one is for. Players see your reasons, from the `--why` text, when they turn the mod on.

## Packing a modpack

A modpack is one `.lumas` file that holds several mods, with the order they load in and which of them are on. Players add it the same way as a `.luma`.

1. Start the modpack from the template. It makes the modpack's folder, `pack`, and a first member, a texture pack, in `members`.

   ```shell
   lumalink new MY-PACK --id me.mypack --name "My pack" --summary "Two mods together." --author me --template modpack
   ```

1. Pack each member into `pack/mods`.

   ```shell
   lumalink pack MY-PACK/members/MEMBER-FOLDER -o MY-PACK/pack/mods/MEMBER.luma
   ```

1. List each member in the `mods` array of `pack/pack.json`, in the order they load: `{ "file": "mods/MEMBER.luma" }`. A member can also have these keys:

   | Key | What it does |
   |---|---|
   | `required` | `true` (the default): the member is always on with the modpack. `false`: the player can turn it off. |
   | `enabled_by_default` | Whether the member is on when the modpack is added. The default is `true`. A required member must be on by default. |
   | `role` | A short word for what the member is for, 1 to 32 characters. |
   | `note` | One line for the player about the member, 1 to 200 characters. |

   For every key of `pack.json`, including the values a modpack gives its members' options and members it doesn't carry, see [pack.json](../reference/pack-json.md).

1. Pack the modpack.

   ```shell
   lumalink pack-modpack MY-PACK/pack
   ```

   LumaLink fills in each member's id, version and checksum, checks the modpack the way Nebula will, and writes `ID-VERSION.lumas` beside the folder. If the check finds an error, nothing is written.

To check a `.lumas` later, run `lumalink check FILE.lumas`. To confirm that it is exactly what its folder packs to, run `lumalink verify FILE.lumas --source MY-PACK/pack`. For every option, see [lumalink pack-modpack](../reference/lumalink-commands/pack-modpack.md).

To try a `.lumas` in your own Nebula, run `lumalink install FILE.lumas`, or open it in the LumaLink window and select **Add to Nebula**. LumaLink checks it the way Nebula will before it adds it. See [lumalink install](../reference/lumalink-commands/install.md).

## Sharing your mod list as a modpack

`lumalink profile` reads the mod profiles you keep in Nebula's **Mods** page and turns one into a modpack, so others can play with the same mods.

```shell
lumalink profile list
lumalink profile export Speedrun --id me.speedrun --summary "My speedrun mods." --author me
```

`profile list` shows **Your list** (the mods that are on now), each numbered profile, and **Vanilla** (every mod off), with how many mods each one turns on. `profile export` takes a profile by its number or its name, or the list that is on now when you give none. Each mod the profile turns on becomes a member that players can turn off, on by default, with the choices you made for its options. A mod that is not a .luma mod (a Riivolution mod, loose files or a texture pack) cannot be in a modpack: LumaLink leaves it out and names it. When a mod the profile turns on is no longer installed, LumaLink stops and names it. For every option, see [lumalink profile](../reference/lumalink-commands/profile.md).

## How players add a mod

Players add a `.luma` or a `.lumas` in one of these ways:

* Windows, Linux and macOS: Drop the file on the game's window. Or open **Settings**, select **Mods**, then **Import file**.
* Android: Open the file with Nebula from a file manager. Or open **Settings**, select **Mods**, then **Import file**.

Nebula checks the mod and shows the result. A mod with an error is not added. A new mod is on at the next start. If it has code or asks for permissions, Nebula asks the player first.

## Further reading

* [Creating a mod](creating-a-mod.md)
* [About permissions](../concepts/permissions.md)
* [When a mod fails](../concepts/when-a-mod-fails.md)
