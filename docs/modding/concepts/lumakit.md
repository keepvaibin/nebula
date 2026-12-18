---
title: About LumaKit
shortTitle: LumaKit
intro: LumaKit is a built-in library mod that ships with Nebula, providing high-level modules for custom enemies, power-ups, cutscenes, HUD elements, menus, and galaxies.
contentType: concepts
---

## About LumaKit

LumaKit is a library mod (`lumakit`) written in LumaScript and packaged like any other mod. Nebula installs it as `lumakit.luma`, and LumaLink installs its source definitions so your builds resolve LumaKit modules automatically.

Nebula loads LumaKit only when at least one enabled mod depends on it. A single shared instance serves all mods that use it, and your mod incurs runtime cost only for the modules it actively calls.

## Using LumaKit

1. Add LumaKit as a dependency in your mod's `luma.json`:

   ```shell
   lumalink add need lumakit MOD-FOLDER --version ^1.0.0
   ```

   Replace `MOD-FOLDER` with your mod's directory path. This adds `{ "id": "lumakit", "version": "^1.0.0" }` to `needs` in `luma.json`, matching any LumaKit 1.x release from `1.0.0` onward. Omit `--version` to accept any version (`*`).

1. Import each module you need in your LumaScript files with `use kit.MODULE`:

   ```lumascript
   use kit.hud
   use kit.actor
   ```

Calls to LumaKit functions compile to direct native calls into LumaKit's library, bound when Nebula loads your mod.

## Modules

| Module | Capabilities |
| --- | --- |
| `actor` | Custom objects and enemies with sensors, attacks, defeat behaviors, and item drops. |
| `area` | Stage volumes with custom effects such as slow motion, wind, or a side-scrolling camera. |
| `camera` | Camera control including follow modes, first-person view, side view, mirroring, field of view, and screen shake. |
| `cutscene` | Choreographed camera shots, dialogue lines, and actions with letterboxing and pause-button skipping. |
| `gravity` | Gravity fields: parallel, point attraction, point repulsion, and custom shapes. |
| `hud` | Text, counters, meters, timers, and corner pop-up notifications. |
| `item` | Collectible items that grant coins, lives, player forms, or custom rewards. |
| `menu` | Custom entries in the pause menu. |
| `net.kit` | Ordered multiplayer messaging, peer join/leave handling, shared clock synchronization, and embedded mod web pages. |
| `player.character` | Playable characters with custom models, animations, and sounds. |
| `player.form` | Player power-up forms similar to Fire Mario or Bee Mario. |
| `player.state` | Custom player actions and movement states such as double jumps, gliding, or diving. |
| `pointer` | Wii Remote pointer behavior, including throwing, grabbing, and targeting. |
| `progress` | Custom stars and progress flags beyond the base game's 120 stars. |
| `projectile` | Projectiles that fly, bounce, and collide, including balls, shots, and thrown objects. |
| `replay` | Recording and replaying player runs for ghosts and playback. |
| `ride` | Rideable objects. |
| `screen` | Full-screen interfaces for messages, choices, lists, and loading screens. |
| `shop` | In-game shops where players spend currency on items. |
| `stage` | Custom galaxies and stages defined in data or code, with custom music and stars. |
| `talk` | Speech-balloon dialogue lines, player choices, and branching dialogue trees. |
| `ui.kit` | Interactive UI widgets for custom panels: buttons, sliders, toggles, color pickers, lists, and text fields. |

## Shared module rules

Every LumaKit module follows six runtime guarantees:

* **Automatic ownership and cleanup:** Every registered form, actor type, HUD element, or menu entry is tracked under your mod. When your mod stops, LumaKit tears down all of its resources in reverse order (newest first), leaving no stale state behind.
* **Stacked exclusive ownership:** When two mods claim an exclusive resource—such as the player's active form or the main camera—the most recent request takes control. When that request ends, control automatically returns to the previous owner.
* **Collision-free naming:** LumaKit namespaces your actor types, items, and forms as `MOD-ID/NAME`, preventing naming collisions between mods.
* **Explicit permissions:** Any module function that accesses protected capabilities (such as the network, files, or camera) documents the required permission. Your mod declares that permission in `luma.json`, and Nebula attributes it to your mod when prompting the player.
* **Structured error handling:** Invalid arguments raise a script error pointing to your call site with the module, function, and expected inputs. Operations that can fail at runtime return `none` or `false`, as documented in each module's reference.
* **Game-thread affinity:** Always call LumaKit functions on the game thread (where LumaScript always runs). Calling a module function from another thread—such as a background thread created in C—raises a script error and performs no action.

## Data-driven definitions

Many LumaKit features can be declared purely as data files under `kit/MODULE/` without writing code. A content-and-data mod can define custom forms, items, galaxies, or dialogue trees, and `lumalink check` and `lumalink pack` validate those files automatically.

## Further reading

* [LumaKit reference](../reference/lumakit/index.md)
* [A new power-up](../tutorials/a-new-power-up.md)
* [A new galaxy](../tutorials/a-new-galaxy.md)
