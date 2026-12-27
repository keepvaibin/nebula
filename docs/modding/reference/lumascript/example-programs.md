---
title: Example programs
shortTitle: Example programs
intro: Complete, buildable LumaScript mods accompanying the Nebula modding tutorials.
contentType: reference
---

## About the example programs

Each tutorial builds a complete LumaScript mod from start to finish. You can download the finished source code and test suites directly from each tutorial page.

| Program | Key concepts demonstrated |
|---|---|
| [Quickstart for Nebula mods](../../get-started/quickstart.md) | `use kit.hud`, hooking the player's jump, and writing a test file. |
| [Making a small tweak](../../tutorials/a-small-tweak.md) | Modifying a single game constant table entry by symbol name. |
| [Hiding the HUD](../../tutorials/hide-the-hud.md) | `option`, `on frame`, `hook before` with `skip`, and `on option`. |
| [Adding a new galaxy](../../tutorials/a-new-galaxy.md) | Custom stages, object placements, models, enemies, and a boss using `kit.stage`. |
| [Adding a new character to talk to](../../tutorials/a-new-npc.md) | Custom NPC models, materials, and branching dialogue with `kit.talk`. |
| [Adding a new power-up](../../tutorials/a-new-power-up.md) | Custom player forms using `kit.player.form`, collectible items, and projectiles. |
| [Playing a video inside a galaxy](../../tutorials/a-video-in-a-galaxy.md) | Video playback with the `movie` service. |
| [Making a game mode: Balloon World](../../tutorials/balloon-world.md) | Full game mode combining menus, HUD overlays, `net.local`, and `net.internet`. |
| [Racing a ghost: a time trial with a replay viewer](../../tutorials/ghost-time-trial.md) | `kit.replay`, file persistence, and a saved-runs menu. |
| [Connecting to LiveSplit](../../tutorials/livesplit-link.md) | Local TCP integration using `net.local`. |
| `docs/modding/examples/settings-showcase` | Every option kind of `luma.json` 1.2, a `visible_when` rule, `mods.set_option`, a key option and a new name for the player. |
| `docs/modding/examples/mii-character` | A model of the mod's own (moved, hidden, recolored), a Mii's head on it and on the life counter. |
| [Adding an online leaderboard](../../tutorials/online-leaderboard.md) | Optional `net.internet` usage, custom menus, and `save.global`. |

## Further reading

* [Tutorials](../../tutorials/index.md)
* [LumaScript reference](index.md)
