---
title: How Nebula loads mods
shortTitle: How mods load
intro: Learn what Nebula validates and builds during startup, how load order resolves conflicts, and how native mod libraries are loaded.
contentType: concepts
---

## About mod startup

Whenever at least one mod is enabled, Nebula validates, prepares, and binds all enabled mods before loading the first scene. When no mods are enabled, Nebula skips the entire mod startup pipeline.

Startup is all-or-nothing per mod. When startup finishes, every mod is either active—with its assets prepared and its code running—or disabled. If Nebula disables a mod, none of its assets or code take effect, and the exact reasons appear on the mod's detail screen in the **Mods** page and in the mod log.

## Startup sequence

Nebula runs seven steps in order at launch:

1. **Verify core components.** Nebula verifies that its modding subsystems are present: the mod importer, shader compiler, placeholder assets, and sufficient free disk space for cached mod files. If any component is missing, Nebula disables all mods for the session and displays the missing component on the title screen.
1. **Check permission approvals.** If an update changed a code mod's binary or declared permissions, Nebula disables the mod for the current session and prompts the player again at the title screen. For more information, see [About permissions](permissions.md).
1. **Run startup validation.** Nebula validates each enabled mod using the same rule set as LumaLink. Mods fail validation if they target an unsupported game region, use a newer file format, lack a required dependency, conflict with another enabled mod, or require a graphics feature the current device does not support.
1. **Prepare content.** Nebula converts and caches content for the remaining mods: models, textures, audio, shaders, and table patches. If any file in a mod fails conversion, Nebula disables that mod, logs every failing file, and re-prepares the remaining mods without it.
1. **Resolve asset references.** Nebula checks cross-mod asset references (such as a model or sound provided by another mod). Any unresolved reference falls back to a placeholder asset.
1. **Load and bind code.** Nebula loads native code libraries for the remaining mods and binds their hooks and service imports. If a mod's code fails to bind, Nebula disables the mod and discards everything it prepared in step 4.
1. **Notify on the title screen.** If any mod produced errors or warnings during startup, Nebula displays a brief summary notice on the title screen.

> [!TIP]
> Nebula caches prepared content between launches. Starting the game with the same mods and unchanged files skips step 4's conversion work.

## Load order

The **Mods** page lists mods in load order from top to bottom. When two mods modify the same target, the mod higher in the list takes priority:

| Target | Conflict resolution |
| --- | --- |
| Files | When two mods place a file at the same game path, Nebula uses the higher mod's file. |
| Table patches | When two mods set the same cell, the higher mod's value wins. Patches to different rows or columns in the same table both apply. |
| Function replacements (`hook replace`) | Only one mod can replace a given function. The higher mod's replacement applies, and the lower mod does not start. |
| `before` hooks | The higher mod's hook runs first. |
| `after` hooks | The higher mod's hook runs last, so its result stands. |
| `wrap` hooks | The higher mod's wrap is outermost: it receives the call first and sees the return value last. |

Within a single mod, `before` hooks run in declaration order, `after` hooks run in reverse declaration order, and the first declared `wrap` hook is outermost.

You can request relative load ordering using the `load` key in `luma.json`. Any mod that declares another mod in `needs` (such as LumaKit) always loads after that dependency. For more information, see [luma.json](../reference/luma-json.md).

## Native code libraries

A code mod packages one compiled library per platform under its `code/` directory. At launch, Nebula loads the library matching the current device. If a code mod has no library for the current platform, Nebula disables it and explains why on the **Mods** page.

By default, `lumalink build` compiles libraries for all seven platforms that support Nebula code mods, and `lumalink check` validates code against all seven.

When Nebula rejects a library, it reports the corresponding validator code in the player's language on the **Mods** page and in English in the game log. For the full list of codes, see [Validator rules](../reference/validator-rules.md).

## Further reading

* [About permissions](permissions.md)
* [When a mod fails](when-a-mod-fails.md)
* [Reading the mod log](../how-tos/reading-the-mod-log.md)
