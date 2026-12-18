---
title: About the game description
shortTitle: Game description
intro: Every Nebula build publishes a game description file listing every valid game symbol. LumaLink validates your mod against it at build time.
contentType: concepts
---

## About the game description

The game description is a JSON metadata file named `smg_game.luma-self.json`, generated directly from the game's source code during every build. It serves as the single source of truth for every game symbol available to mods:

* Functions, including exact signatures and supported hook types.
* Classes, structs, and enums, including field layouts, sizes, and enumerator values.
* Global variables and read-only game data symbols.
* Engine data identifiers: nerves, message IDs, and table keys.

Nebula Setup installs `smg_game.luma-self.json` alongside Nebula. LumaLink, the LumaScript compiler, and the language server all read this file directly.

## Build-time validation and cross-platform binding

When you build a mod, LumaLink checks every game symbol your code references against `smg_game.luma-self.json`. Unknown symbols and signature mismatches fail immediately at compile time with the exact file and line number, catching errors before you launch the game.

At runtime, Nebula resolves every symbol again against the running binary. Struct and class field accesses use offsets supplied by the running build rather than hardcoded offsets baked into your mod, allowing a single compiled mod to work across platforms even when memory layouts differ.

## Symbol stability

Once a symbol name and signature ship in a released game description, Nebula preserves their meaning in subsequent releases. A mod built against one Nebula version continues working on newer versions unless it references a symbol that was explicitly removed—in which case Nebula disables the mod at startup and names the missing symbol on the **Mods** page.

## Discovering game symbols

You can look up function signatures, class fields, and data names in three ways:

* Browse the reference pages for [classes](../reference/classes.md), [events](../reference/events.md), [nerves](../reference/nerves.md), and [tables](../reference/tables.md).
* Run `lumalink list` (`tables`, `models`, `messages`, or `files`) with a filter such as `Kuribo` to inspect your imported game data. See [lumalink list](../reference/lumalink-commands/list.md).
* Configure an editor with LumaLink's language server for inline autocomplete and hover documentation. See [Setting up an editor](../how-tos/setting-up-an-editor.md).

## Targeting a custom game description

By default, LumaLink reads the game description from your installed Nebula directory. To build against a different game description—such as a preview or custom build—pass its directory using `--names`:

```shell
lumalink build MOD-FOLDER --names PATH-TO-NAMES-DIR
```

## Further reading

* [About LumaScript](lumascript.md)
* [Validator rules](../reference/validator-rules.md)
