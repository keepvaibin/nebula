---
title: achievements service
shortTitle: achievements
intro: The achievements service adds your mod's own achievements, unlocks them, reads all achievements and holds back the game's own.
contentType: reference
---

## About the achievements service

| | |
|---|---|
| Version | 1.0 |
| Header | `luma_achievements.h` |
| Permission | None |
| C import | `LUMA_SERVICE(slot, "achievements", "1.0")` |
| LumaScript | `use svc.achievements` |

An achievement has an ID. The game's own are words such as `first_star`. Your mod's own are IDs of your choice; other mods read them as `mod:<your mod>/<id>`.

Unlocks are kept with the player's, across all save files. Achievements declared in `luma.json` under `pre_standard` and achievements added with `add` are the same kind: the same ID is the same achievement, and an earlier unlock stays.

## Limits

| C constant | Value | Meaning |
|---|---|---|
| `LUMA_ACHIEVEMENT_ID_MOST` | 64 | Bytes of your achievement's ID: `a` to `z`, `0` to `9` and `-`. |
| `LUMA_ACHIEVEMENT_NAME_MOST` | 96 | Bytes of its name. |
| `LUMA_ACHIEVEMENT_DESCRIPTION_MOST` | 200 | Bytes of its description. |
| `LUMA_ACHIEVEMENT_BY_MOST` | 64 | Bytes of `by`. |

One mod adds at most 256 achievements.

## Functions

### add

Lists an achievement of your mod on the achievement board. Call it each time your mod starts.

```c
int32_t (*add)(const LumaMod* mod, const char* id, const char* name, const char* description, uint32_t hidden);
```

```lumascript
achievements.add(id: text, name: text, description: text, hidden: u32) -> status
```

Game thread. With `hidden` 1, the board lists it only once it is unlocked. Adding the same ID again changes its words.

| Returns | When |
|---|---|
| `LUMA_OK` | Listed. |
| `LUMA_E_ARGUMENT` (reported) | A wrong ID or text. |
| `LUMA_E_LIMIT` (reported) | Over 256 of your mod's. |

### unlock

Unlocks one of your achievements, or one of the game's.

```c
int32_t (*unlock)(const LumaMod* mod, const char* id, const char* by);
```

```lumascript
achievements.unlock(id: text, by: text) -> status
```

Game thread. `by` says who or what gave it, such as a room's name. It may be null or empty. Nebula keeps it with your mod's ID beside the unlock. The pop-up shows for a new unlock.

| Returns | When |
|---|---|
| `LUMA_OK` | Unlocked, now or before. |
| `LUMA_E_NOT_FOUND` | No such achievement. |
| `LUMA_E_DENIED` | One of the game's while they are held or a session save is on. |
| `LUMA_E_BUSY` | A benchmark runs. |
| `LUMA_E_ARGUMENT` (reported) | A wrong `by`, or another mod's achievement. |

### unlocked

```c
int32_t (*unlocked)(const LumaMod* mod, const char* id);
```

```lumascript
achievements.unlocked(id: text) -> i32
```

Returns 1 or 0, or `LUMA_E_NOT_FOUND`.

### unlocked_date

```c
int32_t (*unlocked_date)(const LumaMod* mod, const char* id);
```

```lumascript
achievements.unlocked_date(id: text) -> i32
```

Returns year * 10000 + month * 100 + day in the player's time zone, 0 while locked, or 1 when the day cannot be read. `LUMA_E_NOT_FOUND`: no such achievement.

### count and at

`count` gives the number of achievements: the game's, then every mod's. `at` gives the one at `index`.

```c
int32_t (*count)(const LumaMod* mod);
int32_t (*at)(const LumaMod* mod, uint32_t index, LumaAchievement* out);
```

```lumascript
achievements.count() -> i32
achievements.at(index: u32) -> achievements.Achievement?
```

`LumaAchievement` has `id`, `name`, `description`, `date` (as `unlocked_date`), `vanilla` (1 for the game's) and `hidden`. Set `size` before the call. Names of the game's achievements are in the played language. `at` returns `LUMA_E_NOT_FOUND` past the end.

### hold_vanilla

Holds back the game's own achievements, for a mode in which they would not be earned fairly.

```c
int32_t (*hold_vanilla)(const LumaMod* mod, uint32_t on);
```

```lumascript
achievements.hold_vanilla(on: u32) -> status
```

Game thread. While any mod holds them, none of the game's unlocks and nothing is counted toward them or the statistics. Mods' achievements still unlock. The hold ends with `on` 0 or when your mod stops.

A goal that the player's save meets after the hold unlocks at the next check. A goal met only at one moment, such as winning a rematch without losing a life, is not given later.

## Example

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

## Further reading

* [save.session](save.md#savesession), which also holds the game's achievements
* [About services](../../concepts/services.md)
