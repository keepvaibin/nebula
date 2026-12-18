---
title: About modding Nebula
shortTitle: About modding
intro: Learn what a Nebula mod is, what it can change, and which tools you use to build and package one.
contentType: get-started
---

## About mods

A Nebula mod is a directory containing a `luma.json` manifest alongside your assets, patches, and source files. LumaLink compiles any code and packs the directory into a single `.luma` archive. Players install `.luma` files from the **Mods** page in Nebula or by dragging them onto the game window.

A single `.luma` package targets every platform Nebula supports: Windows, Linux, macOS, Android, and iOS. Source assets are cooked on the player's device, while compiled code binaries are bundled per platform.

> [!NOTE]
> On iOS and iPadOS, mods with native code or LumaScript are disabled because Apple's platform rules prevent apps from loading external executable code. Content-only mods (models, textures, stages, audio, and table patches) work normally on iOS.

## What a mod can change

Mods can include assets, data patches, native code, or any combination of the three:

* **Content:** Models, animations, materials, ray-tracing overrides, particle effects, sounds, music, movies, UI layouts, fonts, text, and stages. You can replace existing game files or add new ones.
* **Table patches:** Targeted edits to individual rows and fields in game data tables, such as enemy speed or galaxy music. Multiple mods can safely patch different rows in the same table without conflicting.
* **Code:** Functions that hook before, after, around, or in place of game functions; custom actor classes; and calls to LumaCore services for input, saves, files, networking, audio, rendering, and time.

All mod code compiles to native machine code—there is no runtime interpreter or bytecode VM. You write code in LumaScript or C, and LumaLink builds native binaries for each target platform.

## Tools

| Tool | Purpose | Learn more |
| --- | --- | --- |
| **LumaLink** | Desktop app and CLI (`lumalink`) for creating, validating, building, testing, and packing mods. | [Installing LumaLink](installing-lumalink.md) |
| **LumaScript** | Purpose-built modding language that reads like a modern scripting language and compiles to native C and machine code. | [About LumaScript](../concepts/lumascript.md) |
| **LumaKit** | Built-in library mod providing reusable gameplay building blocks: custom actors, power-ups, cutscenes, menus, HUD widgets, cameras, and galaxies. | [About LumaKit](../concepts/lumakit.md) |

## Safety for players

Nebula protects players automatically when loading mods:

* **Validation:** Nebula runs the same validation rules as `lumalink check` on import and startup. Invalid mods are blocked before launch, with clear diagnostics on the **Mods** page.
* **Explicit permissions:** Any mod requesting sensitive capabilities—such as internet access, file exchange, or save inspection—must declare them in `luma.json` with a reason. Players can review and toggle each permission individually. For details, see [About permissions](../concepts/permissions.md).
* **Crash isolation:** If mod code faults during gameplay, Nebula's runtime guard catches the fault, disables that mod for the session, and keeps the game running. For details, see [When a mod fails](../concepts/when-a-mod-fails.md).

## Next steps

* [Installing LumaLink](installing-lumalink.md)
* [Quickstart for Nebula mods](quickstart.md)
