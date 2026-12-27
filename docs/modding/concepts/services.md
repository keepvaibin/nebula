---
title: About services
shortTitle: Services
intro: Services are Nebula's host APIs for mod code, covering input, saves, file I/O, networking, audio, rendering, timing, and system information.
contentType: concepts
---

## About services

Game functions let your mod alter existing gameplay logic. Services provide host capabilities the original game never had: custom rebindable actions, per-save mod storage, network sockets, custom audio mixing, extra render views, and device information.

Every service has a name and version (such as `net.internet` 1.4). Your mod declares the services it imports, and Nebula binds them at load time. If a running build of Nebula lacks a required service or only offers an older version, Nebula disables your mod and logs the missing service—unless your code imports that service as optional.

## Using a service

In LumaScript, import a service with `use svc.NAME` and call its functions directly:

```lumascript
use svc.save

on start {
    if save.get("seen") != none {
        log "this file was played with the mod before"
    }
    save.set("seen", b"\x01")
}
```

In this example, the `save` service stores data alongside the active game save slot, keeping each save file isolated.

In C, declare the service in your import list and invoke functions through its service table. For more information, see [Calling services](../reference/services/calling-services.md).

Asynchronous operations—such as HTTP requests—deliver their results as frame-start events. In LumaScript, handle them with an `on` event handler or suspend a `task` with `wait`.

## Available services

| Service | Required permission | Capabilities |
| --- | --- | --- |
| `anim` | None | Plays and blends skeletal and material animations on models. |
| `assets` | None | Reads base game and mod files, and supplies virtual files at runtime. |
| `audio` | None | Plays sound effects and music, and mixes custom audio streams. |
| `audio.microphone` | `audio.microphone` | Captures microphone input. |
| `capture.camera` | `capture.camera` | Captures camera video frames. |
| `content.fx`, `content.model` | None | Creates particle effects and 3D models dynamically at runtime. |
| `draw` | None | Draws 2D shapes, text, and images over the game frame. |
| `draw.inst`, `draw.light`, `draw.post`, `draw.view` | None | Renders instanced models, dynamic lights, post-processing effects, and extra camera views. |
| `draw.native` | `native` | Renders directly using the platform graphics API. |
| `fs` | None | Reads and writes files in the mod's private storage directory. |
| `fs.exchange` | `fs.exchange` | Reads and writes files in the shared Exchange directory. |
| `input` | None | Defines custom mod actions that players can bind in **Controls**. |
| `input.dev` | `input.devices` | Accesses Bluetooth, USB, and MIDI devices. |
| `input.inject` | `input.inject` | Injects synthetic button presses and stick movements. |
| `inspect` | None (`inspect.progress` for one function) | Queries stage lists, active scene actors, nearby collision, and gravity for tooling; restarts scenarios and overrides displayed Observatory Grand Stars. |
| `game` | None | Configures session-scoped game rules: custom galaxies (world map placement and Hungry Luma), progression rows, object swaps, comet dome schedules, comet time limits, Mario/Luigi movement constants, and text replacements in the game's messages. |
| `mods`, `mods.ids`, `mods.install` | None | Lists installed mods, allocates stable numeric IDs for mod names, and prompts to install a mod. |
| `movie` | None | Plays video full-screen or projected onto a model. |
| `net.internet` | `net.internet` | Opens HTTP, WebSocket, TCP, and UDP connections to declared internet hosts. |
| `net.local` | `net.local` | Connects to devices on the local network and local processes on the same host. |
| `player` | None | Queries player metadata and state. |
| `save`, `save.global` | None | Stores mod data scoped to the active save slot (`save`) or shared across all slots (`save.global`). |
| `save.game` | `save.game` | Reads native game save files and proposes save replacements. |
| `system` | None | Queries platform, renderer, versions, language, region, window dimensions, and safe areas. |
| `system.clipboard` | `system.clipboard` | Reads from and writes to the system clipboard. |
| `system.links` | `system.links` | Opens URLs in the system web browser. |
| `time` | None | Queries frame and simulation steps, creates timers, and scales or pauses game time. |
| `ui` | None | Displays custom layout screens and updates their UI panes. |

For details on declaring and requesting protected capabilities, see [About permissions](permissions.md).

## Shared service guarantees

* **Zero idle overhead:** A service remains inactive and consumes no resources until an enabled mod imports it.
* **Automatic cleanup:** When a mod stops or reloads, Nebula automatically closes all sounds, sockets, open files, timers, and screens created by that mod.
* **Localized diagnostics:** Any service message surfaced to players is routed through the mod log in the player's language.

## Further reading

* [Calling services](../reference/services/calling-services.md)
* [About permissions](permissions.md)
