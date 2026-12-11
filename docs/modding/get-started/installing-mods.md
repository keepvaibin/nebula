---
title: Installing mods
shortTitle: Install mods
intro: Add mods and modpacks to Nebula, choose which are on and in what order, and keep lists of them as profiles.
contentType: get-started
---

## About installing mods

You install mods in the game itself, on the **MODS** page of the settings. Nebula takes:

* `.luma` files, the mods made with LumaLink.
* `.lumas` files, which are modpacks: several mods in one file, in a set order.
* Riivolution packs, and folders of files that replace the disc's files.
* Dolphin texture packs.

A Wii mod that patches the game's code can't run in Nebula, because Nebula is not the Wii's code. Nebula lists such patches when you import the mod. LumaLink can turn many Wii mods into `.luma` files. For more information, see [Converting existing mods](../how-tos/converting-existing-mods.md).

## Installing a mod

1. Open **Settings**, then the **MODS** page.
1. Choose **Import file** or **Import folder**, or drop the mod on the game window. An archive can be `.zip`, `.7z`, `.rar` or `.tar`. If it has a password, extract it yourself and import the folder.
1. Move the mod to the list of mods that are on. When two mods change the same thing, the higher one in the list wins.
1. Choose the mod's options, then **Apply**.
1. Restart Nebula. Mods are prepared when the game starts, so a change to the list takes effect at the next start.

## Mods with code

Some mods run code of their own. That code can do anything on your device that Nebula can, so only allow mods you trust. Nebula asks you when you import such a mod and when you turn it on: **Allow** turns it on, and **Not now** keeps it installed but off. It asks again only when an update changes the mod's code or what it asks for, and then the question opens at the title screen. For more information, see [About permissions](../concepts/permissions.md).

## Load order and conflicts

The list of mods that are on is the load order, from top to bottom. When two mods change the same file, the same row of a game table, or the same value, the higher mod's change is used. The **MODS** page names both mods and what they both change, so you can see which one wins. A mod can also say that it doesn't work with another mod; Nebula then turns one of them off and tells you why.

For the full rules, see [How Nebula loads mods](../concepts/how-nebula-loads-mods.md).

## Profiles

A profile is a list: which mods are on, their order and their options. Switching profiles changes all three at once. Your answers about code and permissions stay as they are.

| Profile | What it is |
|---|---|
| **Your list** | The list you change on the **MODS** page. |
| **Vanilla (all off)** | Every mod off: the game as it comes. |
| **Profile 1** and the others | Lists you save. |

On a computer, **Export as modpack** writes the profile as a `.lumas` file that you can share. Only `.luma` mods go into it; other kinds of mods are left out.

## Saves

By default a mod plays on your own save. A mod or a modpack can ask for a save of its own instead, either a fresh one or one that starts as a copy of yours. The mod's page says which. Your own save is not changed while such a mod is on.

## Removing a mod

Choose the mod, then **Remove**. Its folder is deleted, or goes to the Recycle Bin where the system has one. Removing a modpack removes all of its mods, and its saves stay.

Whatever the mod kept, such as its settings and its saved data, is kept in case you add it again. To delete that too, choose **Forget** on the mod's page.

## When a mod doesn't work

Turn the mods off on the **MODS** page. If the problem stops, turn them on again one at a time to find the mod that causes it. A mod that fails to start is off, with the reason on its page. For more information, see [When a mod fails](../concepts/when-a-mod-fails.md).

## Further reading

* [About permissions](../concepts/permissions.md)
* [How Nebula loads mods](../concepts/how-nebula-loads-mods.md)
* [Reading the mod log](../how-tos/reading-the-mod-log.md)
