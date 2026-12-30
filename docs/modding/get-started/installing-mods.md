---
title: Installing mods
shortTitle: Install mods
intro: Import mods and modpacks in Nebula, manage load order and conflicts, and organize setups into profiles.
contentType: get-started
---

## About installing mods

> [!TIP]
> **[HD cutscenes & Switch (Hagi) assets](hd-cutscenes-and-switch-assets.md)**
> How to use the HD textures and cutscenes from your own Switch copy in Nebula, and how to add cutscenes you upscaled yourself.

You install and manage mods directly inside Nebula on the **Mods** page in **Settings**. Nebula supports:

* **`.luma` files:** Native mods built with LumaLink.
* **`.lumas` files:** Modpacks bundling multiple `.luma` mods in a predefined load order.
* **Riivolution packs and loose folders:** Asset replacements structured after Wii disc layouts.
* **Dolphin texture packs:** High-resolution replacement texture packs.
* **Replacement cutscenes:** HD videos in a `movies` folder.
* **Your own Switch version:** The HD textures and cutscenes from an extracted copy of the Switch game. Select **Import folder** and choose its `romfs` folder, or see [HD cutscenes & Switch (Hagi) assets](hd-cutscenes-and-switch-assets.md) for every way to do it.

> [!NOTE]
> Wii mods that inject PowerPC assembly patches cannot run directly because Nebula executes native platform code rather than Wii binaries. Nebula flags unsupported code patches during import. Many legacy Wii mods can be converted into `.luma` packages with LumaLink—see [Converting existing mods](../how-tos/converting-existing-mods.md).

## Installing a mod

1. Open **Settings** and select the **Mods** page.
2. Select **Import file** or **Import folder**, or drag the mod directly onto the Nebula window. Supported archive formats are `.zip`, `.7z`, and `.rar`. If an archive is password-protected, extract it first and import the resulting folder.
3. Enable the mod and place it in your desired load order. Mods higher in the list override mods below them.
4. Adjust any mod-specific options, then select **Apply**.
5. Restart Nebula if it asks you to. A new mod, a different load order, and turning a mod on or off need a restart, since Nebula prepares mods at startup. Many options of a mod that is already running apply right away, and Nebula only asks for a restart when an option needs one.

An archive can hold one `.luma` file, or one unpacked mod folder with its `luma.json`, at the top or inside other folders. Notes and pictures beside the mod are fine and are not installed. Nebula refuses an archive that holds more than one mod, or other files such as programs next to the mod, and tells you which ones.

## Installing with one click

On Windows, macOS, and Linux, a **1-Click Install** link on GameBanana can open Nebula directly. Nebula shows the site and the file, and downloads nothing until you select **Install**. The download then goes through the same checks as a file you import yourself, and a mod with code still asks for your permission.

Nebula only downloads from GameBanana and from the releases of Nebula's own GitHub repositories. It ignores links to any other site.

## Mods with code

Some mods execute native code with full access to your device, just like Nebula itself. Only enable code mods from authors you trust.

When you import or enable a code mod, Nebula prompts you to review it:

* **Allow:** Enables the mod and remembers your approval.
* **Not now:** Keeps the mod installed but disabled.

Nebula prompts again only if an update changes the mod's executable code or requests new permissions. For details, see [About permissions](../concepts/permissions.md).

## Load order and conflicts

Enabled mods load from top to bottom. When two mods modify the same file, table row, or value, the mod higher in the list takes precedence. The **Mods** page lists overlapping changes and indicates which mod wins.

If a mod declares an incompatibility with another enabled mod, Nebula disables one of them and explains why on its details page. For complete resolution rules, see [How Nebula loads mods](../concepts/how-nebula-loads-mods.md).

## Profiles

A profile saves three things together: which mods are enabled, their load order, and their configured options. Switching profiles updates all three at once while preserving your code and permission approvals.

| Profile | Description |
|---|---|
| **Your list** | Your active custom mod list on the **Mods** page. |
| **Vanilla (all off)** | Disables every mod and runs the unmodified game. |
| **Profile 1** (and additional slots) | Saved presets you can switch between at any time. |

On desktop platforms, select **Export as modpack** to package your active profile into a shareable `.lumas` file. Only valid `.luma` mods are included; non-`.luma` mods and mods with errors are skipped.

## Saves

By default, mods share your main save files. A mod or modpack can request an isolated save slot instead—either starting fresh or starting from a copy of your main save. The mod's details page indicates which save mode it uses. Your main save is never modified while an isolated-save mod is active.

## Removing a mod

Select the mod and choose **Remove**. Nebula moves the mod folder to the Recycle Bin (or deletes it on platforms without one). Removing a modpack removes all bundled mods while keeping its saves intact.

Nebula preserves a removed mod's settings and saved data in case you reinstall it later. To erase that data permanently, select **Forget** on the mod's page.

## When a mod doesn't work

If the game behaves unexpectedly after adding mods:

1. Switch to **Vanilla (all off)** or disable your mods on the **Mods** page.
2. Confirm whether the issue disappears.
3. Re-enable mods one at a time to isolate the cause.

If a mod fails validation or crashes during startup, Nebula disables it automatically and lists the error on its details page. For more information, see [When a mod fails](../concepts/when-a-mod-fails.md).

## Further reading

* [About permissions](../concepts/permissions.md)
* [How Nebula loads mods](../concepts/how-nebula-loads-mods.md)
* [Reading the mod log](../how-tos/reading-the-mod-log.md)
