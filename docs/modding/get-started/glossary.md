---
title: Modding glossary
shortTitle: Glossary
intro: Definitions of key terms used across the Nebula modding documentation, LumaLink output, and the Mods menu.
contentType: get-started
---

## About the glossary

This glossary defines the core concepts and terminology you will encounter across the Nebula modding documentation, LumaLink CLI output, and Nebula's **Mods** page.

## .luma file

A packaged Nebula mod created by `lumalink pack`. Stored as a ZIP archive containing your manifest, layers, assets, and compiled code, a single `.luma` file works across every platform Nebula supports. Players install it from the **Mods** page or by dragging it onto the game window. For more information, see [The .luma file format](../reference/luma-file-format.md).

## Asset

A mod-owned file stored in a layer's `assets/` directory, such as a custom model or sound. Nebula addresses assets as `MOD-ID:PATH` so they never collide with original game files or assets from other mods. For more information, see [About mod files and layers](../concepts/mod-files-and-layers.md).

## Finding

A diagnostic reported by the mod validator at a specific location in a mod. Each finding includes a rule code (such as `L203`), a severity (**Error** or **Note**), the file path, and the line number when applicable. For more information, see [Validator rules](../reference/validator-rules.md).

## Game description

The `smg_game.luma-self.json` metadata file describing every game function, class, field, enum, global, nerve, message, and table key exposed to mods. LumaLink validates all symbol references against this file at compile time. For more information, see [About the game description](../concepts/the-game-description.md).

## Guard

The runtime isolation layer that wraps every mod entry point. If mod code triggers an invalid memory access, illegal instruction, division by zero, or infinite loop, the guard intercepts the fault, disables that mod for the session, and lets the game continue safely. For more information, see [When a mod fails](../concepts/when-a-mod-fails.md).

## Hook

Mod code attached to an existing game function to run before, after, around, or in place of it. In LumaScript, hooks are declared with `hook before`, `hook after`, `hook wrap`, or `hook replace`. For more information, see [Hooks](../reference/lumascript/hooks.md).

## Layer

A content directory inside a mod's `layers/` folder. Every mod starts with a default `base` layer and can define additional conditional layers activated by mod options, disc region, language, or platform. For more information, see [About mod files and layers](../concepts/mod-files-and-layers.md).

## Load order

The top-to-bottom priority list of enabled mods on the **Mods** page. When two mods modify the same file, table row, or setting, the mod higher in the list wins. For more information, see [How Nebula loads mods](../concepts/how-nebula-loads-mods.md).

## luma.json

The JSON manifest at the root of a mod directory declaring its ID, name, version, summary, dependencies (`needs`), options, permissions, layers, and target platforms. For more information, see [luma.json](../reference/luma-json.md).

## LumaCore

The binary interface Nebula exposes to native mod code—a function table for resolving and hooking game symbols, accessing object fields, registering custom classes, and calling engine services. C mods access it via `luma.h`, while LumaScript code calls it through generated C wrappers. For more information, see [LumaCore C API](../reference/lumacore-c-api.md).

## LumaKit

The standard library mod bundled with Nebula. LumaKit provides high-level building blocks for custom actors, power-ups, cutscenes, HUD elements, menus, cameras, and galaxies. For more information, see [About LumaKit](../concepts/lumakit.md).

## LumaLink

The official modding toolkit used to scaffold, validate, compile, test, and pack Nebula mods. Available both as a desktop app and as the `lumalink` CLI. For more information, see [Installing LumaLink](installing-lumalink.md).

## LumaScript

The domain-specific language for writing Nebula mod code. LumaLink compiles LumaScript to C and then to native machine code for each target platform. For more information, see [About LumaScript](../concepts/lumascript.md).

## Mod log

The diagnostic log recording mod activity, validator findings, and runtime errors, translated into the player's language. For more information, see [Reading the mod log](../how-tos/reading-the-mod-log.md).

## Need

A dependency on another mod (such as `lumakit`), declared with a version constraint under `needs` in `luma.json`. Nebula always loads dependencies before the mods that require them.

## Nerve

An actor state in Super Mario Galaxy (for example, `KuriboNrvWalk`). While an actor is in a given nerve, its update handler (such as `Kuribo::exeWalk`) executes every world step until the actor transitions to another nerve. For more information, see [Nerves](../reference/nerves.md).

## Option

A user-configurable setting declared in `luma.json` and displayed on the mod's entry in the **Mods** page (such as a toggle, choice, or number). Mod code reads options directly like typed variables. For more information, see [Lifecycle, options, frames and content](../reference/lumascript/lifecycle.md).

## Patch

A file under a layer's `patches/` directory that modifies, inserts, or removes individual rows in tabular game data—such as parameter tables, stage object placements, or localization tables. Multiple mods can patch separate rows of the same file without overwriting each other. For more information, see [Patching game tables](../how-tos/patching-game-tables.md).

## Permission

A capability declaration in `luma.json` required before a mod can call sensitive services such as networking, file exchange, microphone input, or save inspection. Players review each permission and its stated reason before granting access. For more information, see [About permissions](../concepts/permissions.md).

## Platform

An operating system and CPU architecture pair that mod code is compiled for, such as `windows-x64` or `android-arm64`. By default, `lumalink build` and `lumalink check` target all seven platforms that support native mod code.

## Script error

A runtime error caught inside LumaScript code, such as an out-of-bounds list index or division by zero. Nebula logs the mod, source file, and line number, aborts the offending callback, and continues running the game. For more information, see [Errors](../reference/lumascript/errors.md).

## Service

A versioned API provided by Nebula to mod code, such as `save`, `audio`, or `net.internet`. For more information, see [About services](../concepts/services.md).

## Task

A LumaScript coroutine that runs across multiple frames, suspending on timers, game conditions, or asynchronous results with `wait`. For more information, see [Tasks](../reference/lumascript/tasks.md).

## Test harness

The automated runner behind `lumalink test`. It launches Nebula hidden and silent, executes scripted inputs and assertions from `test.json`, and saves logs and screenshots for inspection. For more information, see [Testing a mod](../how-tos/testing-a-mod.md).

## Validator

The rule engine shared by LumaLink and Nebula that verifies every mod during `lumalink check`, `lumalink pack`, player import, and game startup. For more information, see [Validator rules](../reference/validator-rules.md).

## World step

One fixed-timestep tick of the game simulation, running at 60 steps per second. World steps pause whenever the game is paused, making step-based timers deterministic regardless of display refresh rate.
