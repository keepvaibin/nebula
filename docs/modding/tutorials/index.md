---
title: Tutorials
shortTitle: Tutorials
intro: Build complete Nebula mods step by step, from a one-line health tweak to custom galaxies, game modes, and online leaderboards.
contentType: landing
---

## About the tutorials

Each tutorial walks you through building one complete, runnable mod from scratch and explains how every part works as you go. Tutorials progress from small single-file tweaks to full game modes and networked tools, so later tutorials build on skills introduced earlier.

Every tutorial includes a downloadable archive of the finished mod—including its placeholder assets and automated tests—so you can compare your work or build the finished project right away.

> [!TIP]
> If you have never created a Nebula mod before, start with the [Quickstart for Nebula mods](../get-started/quickstart.md) and then follow the tutorials below in order.

### Getting started

Learn the core mod workflow: overriding game constants, hooking functions, adding player-configurable options, and playing custom music.

| Tutorial | Description |
|---|---|
| [Making a small tweak](a-small-tweak.md) | Override a named game constant so Mario starts every level with six health instead of three. |
| [Hiding the HUD](hide-the-hud.md) | Hide the on-screen counters and life meter, block cutscene restores, and add a live toggle option. |
| [Giving a galaxy new music](galaxy-theme.md) | Add a looping audio track and assign it to Good Egg Galaxy with LumaKit. |

### Characters, power-ups, and code reuse

Build custom interactive actors, power-up forms, native C extensions, and shared library mods.

| Tutorial | Description |
|---|---|
| [Adding a new character to talk to](a-new-npc.md) | Import a glTF model, localize dialogue in 14 languages, place an NPC in a stage, and script a branching conversation. |
| [Adding a new power-up](a-new-power-up.md) | Create a Gold Flower item, bind a custom Gold Mario model to Mario's skeleton, and throw bouncing projectiles. |
| [Writing part of a mod in C](jump-stats-in-c.md) | Track jump statistics in C and invoke LumaScript callbacks across the C boundary. |
| [Sharing code between mods](sharing-code.md) | Publish a reusable library mod and call its exported functions from a dependent mod. |

### Custom worlds and video

Create original playable stages from scratch and play full-screen video inside a galaxy.

| Tutorial | Description |
|---|---|
| [Adding a new galaxy](a-new-galaxy.md) | Build Orb King Galaxy with generated models, collision, custom enemies, a multi-phase boss, a cutscene, and a boss meter. |
| [Playing a video inside a galaxy](a-video-in-a-galaxy.md) | Encode an AV1 movie, place an interactive screen in Good Egg Galaxy, and trigger skippable playback on contact. |

### Game modes and connected tools

Build full game modes, deterministic replay recorders, speedrun timer integrations, and online leaderboards.

| Tutorial | Description |
|---|---|
| [Making a game mode: Balloon World](balloon-world.md) | Build a hide-and-find game mode with custom pause menus, on-screen text entry, countdown clocks, and HTTP networking. |
| [Racing a ghost: a time trial with a replay viewer](ghost-time-trial.md) | Record deterministic player movement, save best runs to disk, race a ghost, and inspect replays with a free camera. |
| [Connecting to LiveSplit](livesplit-link.md) | Drive the LiveSplit speedrun timer over local TCP or Windows named pipes with automatic reconnection. |
| [Adding an online leaderboard](online-leaderboard.md) | Submit star times over HTTP, store a player name across save files, and display a live top-ten leaderboard. |

## Further reading

* [Quickstart for Nebula mods](../get-started/quickstart.md)
* [How-tos](../how-tos/index.md)
