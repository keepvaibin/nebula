---
title: game service
shortTitle: game
intro: Set rules of the game for the session: new galaxies, progression rows, object swaps, a comet dome's schedule, a comet mission's time limit and the player's constants.
contentType: reference
---

## About the game service

The `game` service sets rules of the game by name for the session: a new galaxy with its place on the map and its hungry Luma, a progression row (what unlocks what), an object the game makes in place of another, a comet dome's schedule, a comet mission's time limit, and Mario's and Luigi's movement constants. Nothing it sets is written to the save: the rules hold while the mod is on.

Four calls shape tables that the game builds once, after every mod's start: `add_galaxy`, `set_event_flag`, `set_object_change` and `set_comet_schedule`. Call them in your mod's start. After it, each is refused, and the Mod Log says to call it in the start. The other three work at any time.

A galaxy you add needs its files in your mod's `StageData/<name>/`, as any galaxy does. A comet must land on a galaxy that the game or a mod has, and a mod's own domes follow the game's six in order, with no gap.

`save.game` is also called `game.` in LumaScript. A mod that uses both services gives one of them another name with `as`:

```lumascript
use svc.game
use svc.save.game as save_game

on start {
    game.set_comet_time_limit("EggStarGalaxy", 1, 120)
}
```

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `game` | 1.0 | None | `LUMA_SERVICE(slot, "game", "1.0")` | `use svc.game` |

The header is `native/include/luma_game.h`. In LumaScript, a service is called by the last part of its name, such as `game.` for `game`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Details from the header

LumaCore's game service: rules of the game a mod sets by name for the session: new galaxies, progression rows, object swaps, a comet dome's schedule, a comet mission's time limit and the player's constants. These are what a converted mod's pre_standard galaxies, event_flags, layers' object_changes, comet_schedule, comet_time_limits and player_constants rows set. No permission. Every call is the game thread's; strings are UTF-8 with a NUL. "In the mod's start": add_galaxy, set_event_flag, set_object_change and set_comet_schedule shape the game's tables, which the game builds once, after every mod's start. A call after that is `LUMA_E_STATE` (reported) (`Game.TooLate`).

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_GAME_COMETS_MOST` | `64` | The most comets one dome's schedule lists. |
| `LUMA_GAME_DOMES_MOST` | `64` | The most domes: the game's own are 1 to 6, and a mod's own follow from 7. |

## Enumerations

### `LumaGameFlagKind`

The kinds of a progression row (set_event_flag), as the game's table has them. a, b, first and second mean what that table's rows of the kind mean: a star number or count, or a hungry Luma's slot and price; a galaxy's or another row's name.

| Name | Description |
|---|---|
| `LUMA_GAME_FLAG_STARS = 1` | On when the file has at least `a` Power Stars. |
| `LUMA_GAME_FLAG_GALAXY_STARS = 2` | On when the file has the Power Stars the galaxy `first` needs to open. |
| `LUMA_GAME_FLAG_SPECIAL_STAR = 3` | On when the file has star `a` of the galaxy `first`. |
| `LUMA_GAME_FLAG_TWO_FLAGS = 4` | On when the rows `first` and `second` are both on; an empty one counts as on. |
| `LUMA_GAME_FLAG_STORY = 5` | On once the story has passed the event `first`. |
| `LUMA_GAME_FLAG_GALAXY = 6` | The row of the galaxy it is named after: on when that galaxy is open. |
| `LUMA_GAME_FLAG_COMET = 7` | On when the row `second` is on and the file has star `a` of the galaxy `first`. |
| `LUMA_GAME_FLAG_HUNGRY_LUMA = 8` | On when the hungry Luma in slot `a` has been fed its price, `b` tens of star bits. |
| `LUMA_GAME_FLAG_VALUE_ZERO = 9` | On when the row `second` is on and the game value `first` is 0. |
| `LUMA_GAME_FLAG_BOTH_PLAYERS = 10` | On when the file is complete with both Mario and Luigi. |
| `LUMA_GAME_FLAG_STORY_SYNC = 11` | On when the row `first` is on. |

### `LumaGameObjectsIn`

Where an object swap applies (set_object_change).

| Name | Description |
|---|---|
| `LUMA_GAME_OBJECTS_PLACED = 0` | Anything the game makes by name: a level's objects, its areas. |
| `LUMA_GAME_OBJECTS_DISPLAY_MODEL = 1` | The still models shown before an item is collected. |
| `LUMA_GAME_OBJECTS_TREASURE_BOX = 2` | What a treasure box holds. |

## Structures

### `LumaGameGalaxy`

A new galaxy. Its files go in the mod's StageData/&lt;name&gt;/ like any galaxy's.

Its size in version 1.0 is 352 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGameGalaxy)` as the mod was built. |
| `char name[64]` | Its stage name; not one the game or a mod has. |
| `char map_pane[64]` | Its icon's pane in the map layout; "": from map_position, or not on the map. |
| `char open_conditions[3][64]` | Progression rows (set_event_flag's names) that open it; "" for none. |
| `uint32_t stars_to_open` | The Power Stars it needs, 0 to 255. |
| `uint32_t dome` | Its dome, 1 to `LUMA_GAME_DOMES_MOST`; 0 for none. |
| `uint32_t has_map_position` | 1: the game makes its icon's pane at map_position. |
| `float map_position[2]` | Right and up from the middle of the dome's page (the grand map with no dome), on a 608 x 456 page. |
| `int32_t hungry_slot` | -1: none; 0 to 200: a hungry Luma placed as TicoGalaxy with Arg7 = slot opens it (0 to 6 are the game's: using one replaces the game's Luma). |
| `uint32_t hungry_star_bits` | What that Luma is fed, 1 to 32767. |

### `LumaGameFlag`

One progression row: what unlocks what. A name the game has changes its row; a new name adds one.

Its size in version 1.0 is 208 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGameFlag)` as the mod was built. |
| `char name[64]` | The row's name. |
| `uint32_t kind` | A `LumaGameFlagKind`. |
| `uint32_t a` | 0 to 65535, by kind. |
| `uint32_t b` | 0 to 65535, by kind. |
| `char first[64]` | By kind; "" for none. |
| `char second[64]` | By kind; "" for none. |

### `LumaGameComet`

One comet of a dome's schedule.

Its size in version 1.0 is 72 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGameComet)` as the mod was built. |
| `char galaxy[64]` | The galaxy it lands on: its stage name, the game's or a mod's ("EggStarGalaxy"). |
| `uint32_t purple_coins` | 1: the purple coin comet; 0: the dome's next comet of the other kinds. |

## `game` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `add_galaxy`

```lumascript
game.add_galaxy(galaxy: game.Galaxy) -> bool
```

```c
int32_t add_galaxy(const LumaMod* mod, const LumaGameGalaxy* galaxy);
```

In the mod's start. Adds a galaxy, and its hungry Luma when hungry_slot is not -1. `LUMA_OK`; after the mod's start: `LUMA_E_STATE` (reported) (`Game.TooLate`); no StageData/&lt;name&gt;/&lt;name&gt;Scenario.arc in a mod: `LUMA_E_NOT_FOUND` (reported) (`Game.NoScenario`); a name (or its hungry Luma's row) the game or a mod has already: `LUMA_E_EXISTS` (reported) (`Game.NameTaken`); a null galaxy, a size below 1.0's, a name "", a number out of its range: `LUMA_E_ARGUMENT` (reported). Nothing is added unless all of it is.

### `set_event_flag`

```lumascript
game.set_event_flag(flag: game.Flag) -> bool
```

```c
int32_t set_event_flag(const LumaMod* mod, const LumaGameFlag* flag);
```

In the mod's start. Changes or adds a progression row. The last set for a name wins. `LUMA_OK`; after the mod's start: `LUMA_E_STATE` (reported); a null flag, a size below 1.0's, a name "", a kind or number out of range: `LUMA_E_ARGUMENT` (reported).

### `set_object_change`

```lumascript
game.set_object_change(where: u32, object: text, becomes: text) -> bool
```

```c
int32_t set_object_change(const LumaMod* mod, uint32_t where, const char* object, const char* becomes);
```

In the mod's start. Where `where` (a `LumaGameObjectsIn`) names `object`, the game makes `becomes` instead, or nothing for a null or "" becomes. The mod highest on the list wins. `LUMA_OK`; after the mod's start: `LUMA_E_STATE` (reported); a where out of range, a null or "" object: `LUMA_E_ARGUMENT` (reported).

### `set_comet_schedule`

```lumascript
game.set_comet_schedule(dome: u32, comets: list<game.Comet>) -> bool
```

```c
int32_t set_comet_schedule(const LumaMod* mod, uint32_t dome, const LumaGameComet* comets, uint32_t count);
```

In the mod's start. Dome `dome`'s comets, in the order they come, for the session: domes 1 to 6 are the game's (their own schedule is replaced), and a mod adds dome 7 and up, each after the one before it. The last mod to set a dome wins. `LUMA_OK`; after the mod's start: `LUMA_E_STATE` (reported) (`Game.TooLate`); a galaxy the game and its mods do not have: `LUMA_E_NOT_FOUND` (reported) (`Game.NoGalaxy`); a dome past 7 whose dome before it has no schedule: `LUMA_E_ARGUMENT` (reported) (`Game.DomeGap`); dome 0 or past `LUMA_GAME_DOMES_MOST`, count 0 or past `LUMA_GAME_COMETS_MOST`, a null comets, a size below 1.0's, a galaxy "": `LUMA_E_ARGUMENT` (reported).

### `set_comet_time_limit`

```lumascript
game.set_comet_time_limit(galaxy: text, mission: u32, seconds: u32)
```

```c
int32_t set_comet_time_limit(const LumaMod* mod, const char* galaxy, uint32_t mission, uint32_t seconds);
```

The time limit of mission `mission` (1 to 8) of `galaxy`, in seconds (1 to 3600), from the next time that comet mission starts. The last set for a galaxy and mission wins. `LUMA_OK`; a null or "" galaxy, a mission or a time out of range: `LUMA_E_ARGUMENT` (reported).

### `set_player_constant`

```lumascript
game.set_player_constant(character: u32, name: text, index: u32, value: f32) -> bool
```

```c
int32_t set_player_constant(const LumaMod* mod, uint32_t character, const char* name, uint32_t index, float value);
```

The player's constant `name` as the game's constants table names it ("mJumpHeight"), entry `index` of it (0 for one that is a single number), for `character` (0 Mario, 1 Luigi), set to `value` at once, for the session. A whole-number constant takes the value rounded toward 0 and held to its type's range. `LUMA_OK`; no such constant or entry: `LUMA_E_NOT_FOUND` (an answer, not reported); a null name, a character past 1, a value not finite: `LUMA_E_ARGUMENT` (reported).

### `player_constant`

```lumascript
game.player_constant(character: u32, name: text, index: u32) -> f32?
```

```c
int32_t player_constant(const LumaMod* mod, uint32_t character, const char* name, uint32_t index, float* out);
```

The value the player's constant has now into `*out`, as set_player_constant names it. `LUMA_OK`; no such constant or entry: `LUMA_E_NOT_FOUND` (an answer, not reported); a null name or out, a character past 1: `LUMA_E_ARGUMENT` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
