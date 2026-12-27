---
title: achievements service
shortTitle: achievements
intro: The achievements service adds your mod's own achievements, unlocks them, reads all achievements and holds back the game's own.
contentType: reference
---

## About the achievements service

The `achievements` service lets your mod add achievements of its own, unlock them, read every achievement and hold back the game's own.

An achievement has an ID. The game's own are words such as `first_star`. Your mod's own are IDs of your choice; other mods read them as `mod:<your mod>/<id>`.

Unlocks are kept with the player's, across all save files. Achievements declared in `luma.json` under `pre_standard` and achievements added with `add` are the same kind: the same ID is the same achievement, and an earlier unlock stays.

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `achievements` | 1.0 | None | `LUMA_SERVICE(slot, "achievements", "1.0")` | `use svc.achievements` |

The header is `native/include/luma_achievements.h`. In LumaScript, a service is called by the last part of its name, such as `achievements.` for `achievements`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Example

This mod adds one achievement and gives it in Good Egg Galaxy.

```lumascript
use svc.achievements

on start {
    achievements.add("first-visit", "First Visit", "Visit Good Egg Galaxy.", 0)
}

on stage "EggStarGalaxy" {
    achievements.unlock("first-visit", "")
}
```

One mod adds at most 256 achievements.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_ACHIEVEMENT_ID_MOST` | `64` | Bytes of a mod's achievement id: a-z, 0-9 and -. |
| `LUMA_ACHIEVEMENT_NAME_MOST` | `96` | Bytes of its name. |
| `LUMA_ACHIEVEMENT_DESCRIPTION_MOST` | `200` | Bytes of its description. |
| `LUMA_ACHIEVEMENT_BY_MOST` | `64` | Bytes of unlock's "by". |

## Structures

### `LumaAchievement`

| Name | Description |
|---|---|
| `uint32_t size` | The mod sets `sizeof(LumaAchievement)`. |
| `char id[144]` | The game's ("first_star"), the mod's own ("gold-run"), another mod's "mod:&lt;mod&gt;/&lt;id&gt;". |
| `char name[128]` | In the played language for the game's. |
| `char description[256]` | What it is for; empty when it has none. |
| `int32_t date` | 0 locked; year * 10000 + month * 100 + day unlocked; 1 unlocked on an unreadable day. |
| `uint32_t vanilla` | 1: the game's. |
| `uint32_t hidden` | 1: not listed on the board while locked. |

## `achievements` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `add`

```lumascript
achievements.add(id: text, name: text, description: text, hidden: u32) -> bool
```

```c
int32_t add(const LumaMod* mod, const char* id, const char* name, const char* description, uint32_t hidden);
```

Call it on the game thread. Lists an achievement of this mod's on the achievement board, from now to the game's end; the same id again takes the new words. Its unlock is kept with the player's, as one from luma.json is (the same id is the same achievement). name: 1 to 96 bytes; description: up to 200, or null; hidden: 1 lists it only once unlocked. `LUMA_OK`; a wrong id or text: `LUMA_E_ARGUMENT` (reported); past 256 of this mod's: `LUMA_E_LIMIT` (reported); `LUMA_E_ABSENT`: a host that keeps none.

### `unlock`

```lumascript
achievements.unlock(id: text, by: text) -> bool
```

```c
int32_t unlock(const LumaMod* mod, const char* id, const char* by);
```

Call it on the game thread. Unlocks an achievement: this mod's own by its id, else the game's by its id. by: null, or who or what gave it (a room, a match), kept with the unlock after the mod's id. `LUMA_OK`, newly or already; `LUMA_E_NOT_FOUND`: no such achievement, not reported; `LUMA_E_DENIED`: one of the game's while they are held (by any mod) or a session save is on, not reported; a wrong id or by: `LUMA_E_ARGUMENT` (reported); `LUMA_E_BUSY`: a benchmark runs.

### `unlocked`

```lumascript
achievements.unlocked(id: text) -> i64
```

```c
int64_t unlocked(const LumaMod* mod, const char* id);
```

Call it on the game thread. 1 unlocked, 0 locked, `LUMA_E_NOT_FOUND` no such achievement. id: as unlock's, or another mod's "mod:&lt;mod&gt;/&lt;id&gt;" (locked and never unlocked read the same: 0).

### `unlocked_date`

```lumascript
achievements.unlocked_date(id: text) -> i64
```

```c
int64_t unlocked_date(const LumaMod* mod, const char* id);
```

Call it on the game thread. The day it was unlocked, as `LumaAchievement`.date; `LUMA_E_NOT_FOUND` as unlocked.

### `count`

```lumascript
achievements.count() -> i64
```

```c
int64_t count(const LumaMod* mod);
```

Call it on the game thread. How many achievements there are: the game's, then every mod's. A call off the game's thread: `LUMA_E_THREAD`.

### `at`

```lumascript
achievements.at(index: u32) -> achievements.Achievement?
```

```c
int32_t at(const LumaMod* mod, uint32_t index, LumaAchievement* out);
```

Call it on the game thread. The one at `index`, 0 to count - 1. `LUMA_OK`; `LUMA_E_NOT_FOUND` past the end; an unwritable out or a wrong out-&gt;size: `LUMA_E_ARGUMENT` (reported).

### `hold_vanilla`

```lumascript
achievements.hold_vanilla(on: u32)
```

```c
int32_t hold_vanilla(const LumaMod* mod, uint32_t on);
```

Call it on the game thread. on 1: no achievement of the game's unlocks, and nothing is counted toward one, until this mod calls with 0 or stops (held while any mod holds). What the save meets then unlocks at the next check; a goal met only at one moment (beating a boss a certain way) is not given later. Mods' own achievements still unlock. `LUMA_OK`.

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
