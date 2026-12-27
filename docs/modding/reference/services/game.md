---
title: game service
shortTitle: game
intro: Set rules of the game for the session: new galaxies, progression rows, object swaps, a comet dome's schedule, a comet mission's time limit, the player's constants and the words the game shows.
contentType: reference
---

## About the game service

The `game` service sets rules of the game by name for the session: a new galaxy with its place on the map and its hungry Luma, a progression row (what unlocks what), an object the game makes in place of another, a comet dome's schedule, a comet mission's time limit, and Mario's and Luigi's movement constants. Nothing it sets is written to the save: the rules hold while the mod is on.

From version 1.1, the service also [replaces words](#replacing-words) the game shows, such as the player's name, in every language.

Four calls shape tables that the game builds once, after every mod's start: `add_galaxy`, `set_event_flag`, `set_object_change` and `set_comet_schedule`. Call them in your mod's start. After it, each is refused, and the Mod Log says to call it in the start. The other calls work at any time.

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
| `game` | 1.2 | None | `LUMA_SERVICE(slot, "game", "1.2")` | `use svc.game` |

The header is `native/include/luma_game.h`. In LumaScript, a service is called by the last part of its name, such as `game.` for `game`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

### Replacing words

A text replacement changes the words the game shows: dialogue, letters, signs, menus, the HUD, names of places and subtitles of movies, in your mod's own messages and in other mods' too. It needs version 1.1.

This mod calls the player Pico and shows Star Bits as sweets:

```lumascript
use svc.game

on start {
    game.set_player_name_replacement("Pico")
    game.add_text_replacement("Star Bit", "sugar drop", none)
    game.add_text_replacement("Star Bits", "sugar drops", none)
}
```

To take a replacement back, keep the handle that `add_text_replacement` gives:

```lumascript
use svc.game
use svc.time

var swap: game.TextReplacement? = none

on start {
    swap = game.add_text_replacement("Goomba", "Pumpkin", game.TextOptions { flags: game.TEXT_MATCH_CASE })
    let t = time.timer(time.Clock.Frames, 600, 0, fn(e: time.TimerEvent) {
        if let s = swap {
            game.remove_text_replacement(s)
            swap = none
        }
    })
}
```

#### What is replaced

* **Words only.** A replacement never changes a message's ID, a tag (colors, pauses, sounds, pictures, numbers), a tag's arguments, a ruby's reading, or the characters a ruby is written over.
* **Never across a tag.** A match lies inside one run of characters. A word with a color or a pause inside it is not matched.
* **Line breaks.** A space in a target also matches a line break, and the break is kept.
* **Whole words.** A letter of the same script next to the match means the match is part of a longer word, so it stays. Each script has its own rule:

  | Script | A match is a whole word when |
  |---|---|
  | Latin, Greek, Cyrillic and other alphabets | No letter or digit of these touches it. `Mario's` matches `Mario`; `Marion` does not. |
  | Katakana | No katakana (the long mark `ー` among it) touches it. `ルイージさん` matches `ルイージ`; `マリオギャラクシー` does not match `マリオ`. |
  | Hiragana | No hiragana touches it. |
  | Chinese characters and kanji | Always. These are written with no space between words. |
  | Hangul | No Hangul comes before it, and after it comes nothing but particles and titles, such as `의`, `를`, `님` or `씨`. |

  `LUMA_GAME_TEXT_ANY_PART` turns this rule off.
* **Capitals.** A match in any capitals is found. A word in all capitals is replaced in all capitals, and a first capital stays a capital. `LUMA_GAME_TEXT_MATCH_CASE` finds only the target's own capitals and writes the replacement as you wrote it.
* **Order.** The mods' order on the **Mods** page comes first (the mod higher on the list wins), then the order of your calls. The game reads a message from left to right, takes the first replacement that matches at each place, and never looks into a replacement's own words again.

#### The player's name

`set_player_name_replacement` replaces `Mario` and `Luigi` wherever the game writes them, including the name the game puts into a line for the player. It knows these forms: `Mario`, `Luigi`, `マリオ`, `ルイージ`, `마리오`, `루이지`, `马力欧`, `马里奥`, `瑪利歐`, `瑪莉歐`, `路易吉` and `路易基`. It also handles:

* A name the game draws out, such as `Maaario`: the replacement's first vowel is drawn out as far.
* German's genitive, such as `Luigis`: the replacement gets an `s`, or an apostrophe after an `s`, `ß`, `x` or `z`.

It keeps the titles "Super Mario Galaxy" and "Mario Galaxy" as they are. The words around the name stay the game's own, so a particle or an article that depends on the name's last letter may not agree with your name, as in Korean `을` and `를`.

#### When a change shows

A change shows the next time a text is drawn or opened: the next page or talk, a menu opened again, a new scene. A text that is on the screen already stays as it is. The game matches each message once after a change and keeps the result, so change replacements when something happens, not every frame.

A longer word than the game's own makes a balloon wider. A talk's page that no longer fits is broken into lines again. A very long word can still be too wide for a small label, so test your words where they show.

Talk balloons and signs grow with a longer word. Where the game had already broken the lines (its information boxes, the story book and a screen's own words), a text that no longer fits is drawn smaller, down to three quarters of its size. A save holds no words: the file select names a file from its icon as it draws it, so it shows your replacement while your mod is on and the game's own name without it. Messages read with the game's message functions, in your mod or another, are given as they are shown. Nebula's own menus and notices are not replaced. When your mod stops, its replacements go with it.

### Changing a stage while it runs

This practice mod changes the rules of a stage while it runs, and puts solid ground where the player asks for it. The mod's `luma.json` lists the `save.game` permission, because it gives a Power Star.

```lumascript
use svc.game

var floor: game.Collider? = none
var seed: u32 = 1234

on start {
    game.change_object(1, "Kuribo", "Coin")
    log "Kuribo now places {game.object_change(1, "Kuribo")}"
    if let row = game.event_flag("AppearSurfingLv1Galaxy") {
        var easier = row
        easier.a = 3
        game.change_event_flag(easier)
    }
    if let comets = game.comet_schedule(1) {
        game.change_comet_schedule(1, comets)
    }
}

fn give_first_star() {
    if let progress = game.progress() {
        log "{progress.power_stars} Power Stars, {progress.open_domes} domes"
        if progress.protected_save == 0 {
            if (game.power_star("EggStarGalaxy", 1) ?? 1) == 0 {
                game.set_power_star("EggStarGalaxy", 1, 1)
            }
        }
        game.set_grand_star(1, 1)
        game.set_green_star(1, 1)
        game.set_open_domes(2)
        game.set_luigi_unlocked(1)
    }
}

fn story() {
    if (game.story_flag("RosettaTalkAfterNormalEnding") ?? 1) == 0 {
        game.set_story_flag("RosettaTalkAfterNormalEnding", 1)
    }
}

fn run_again() {
    game.seed_random(seed)
    log "random numbers start from {game.random_state()}"
    game.warp("EggStarGalaxy", 1, 0)
}

fn add_floor(at: vec3) {
    let desc = game.ColliderDesc {
        shape: 0,
        position: at,
        rotation: vec3(0.0, 0.0, 0.0),
        half_size: vec3(300.0, 20.0, 300.0),
        radius: 0.0,
    }
    floor = game.add_collider(desc)
}

fn turn_floor(at: vec3) {
    if let box = floor {
        game.move_collider(box, at, vec3(0.0, 45.0, 0.0))
    }
}

fn drop_floor() {
    if let box = floor {
        game.remove_collider(box)
        floor = none
    }
}
```

A mesh takes its points and triangles as lists:

```lumascript
use svc.game

fn add_ramp(at: vec3) -> game.Collider? {
    let points: list<f32> = [0.0, 0.0, 0.0, 400.0, 0.0, 0.0, 0.0, 200.0, 400.0, 400.0, 200.0, 400.0]
    let corners: list<u32> = [0, 2, 1, 1, 2, 3]
    let ramp = game.ColliderDesc {
        shape: 2,
        position: at,
        rotation: vec3(0.0, 0.0, 0.0),
        half_size: vec3(0.0, 0.0, 0.0),
        radius: 0.0,
        coords: points,
        corners: corners,
    }
    return game.add_collider(ramp)
}
```

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_GAME_COMETS_MOST` | `64` | The most comets one dome's schedule lists. |
| `LUMA_GAME_DOMES_MOST` | `64` | The most domes: the game's own are 1 to 6, and a mod's own follow from 7. |
| `LUMA_GAME_TEXT_BYTES_MOST` | `95` | 1.1. The most bytes of a text replacement's target or replacement, its NUL not counted. |
| `LUMA_GAME_TEXT_REPLACEMENTS_MOST` | `64` | 1.1. The most text replacements one mod has at once, its player name's among them. All mods together have at most 256. |
| `LUMA_GAME_COLLIDERS_MOST` | `128` | 1.2. Colliders standing at once, all mods together; triangles of one mesh; triangles of all the colliders a stage holds. |
| `LUMA_GAME_COLLIDER_TRIANGLES_MOST` | `2048` | 1.2. Colliders standing at once, all mods together; triangles of one mesh; triangles of all the colliders a stage holds. |
| `LUMA_GAME_COLLIDER_TRIANGLES_ALL_MOST` | `16384` | 1.2. Colliders standing at once, all mods together; triangles of one mesh; triangles of all the colliders a stage holds. |

## Types

| Name | Declaration | Description |
|---|---|---|
| `LumaGameTextReplacement` | `typedef LumaHandle LumaGameTextReplacement;` | 1.1. A text replacement (add_text_replacement). |
| `LumaGameCollider` | `typedef LumaHandle LumaGameCollider;` | 1.2. A runtime collider (add_collider). |

## Enumerations

### `LUMA_GAME_TEXT_` constants

1.1. How a text replacement matches (`LumaGameTextOptions`.flags).

| Name | Description |
|---|---|
| `LUMA_GAME_TEXT_MATCH_CASE = 1` | The target's own capitals only, and the replacement as written. |
| `LUMA_GAME_TEXT_ANY_PART = 2` | Also inside a longer word. |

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

### `LumaGameColliderShape`

| Name | Description |
|---|---|
| `LUMA_GAME_COLLIDER_BOX = 0` |  |
| `LUMA_GAME_COLLIDER_SPHERE = 1` |  |
| `LUMA_GAME_COLLIDER_MESH = 2` |  |

## Structures

### `LumaGameTextOptions`

1.1.

Its size in version 1.1 is 8 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGameTextOptions)` as the mod was built. |
| `uint32_t flags` | `LUMA_GAME_TEXT_MATCH_CASE`, `LUMA_GAME_TEXT_ANY_PART` or both; 0: neither. |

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

### `LumaGameColliderDesc`

1.2. Where a collider is and how big. World units (100 is about Mario's height and a half).

Its size in version 1.2 is 80 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGameColliderDesc)` as the mod was built. |
| `uint32_t shape` | A `LumaGameColliderShape`. |
| `float position[3]` | Its middle; a mesh's points are from here. |
| `float rotation[3]` | Degrees about x, y and z, as the game's placements turn. |
| `float half_size[3]` | A box: half its width, height and depth, 1 to 100000; else 0. |
| `float radius` | A sphere: 1 to 100000; else 0. |
| `uint32_t coord_count` | A mesh: the numbers in coords, 3 a point; else 0. |
| `const float* coords` | A mesh's points as x, y, z after each other, from position; else null. Read during the call. |
| `uint32_t corner_count` | A mesh: the numbers in corners, 3 a triangle; else 0. |
| `const uint32_t* corners` | A mesh's triangles, each as the three numbers of its points (from 0); a triangle's front is where they run counterclockwise; else null. Read during the call. |

### `LumaGameProgress`

1.2. The progress of the file in play.

Its size in version 1.2 is 32 bytes.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaGameProgress)` as the mod was built. |
| `uint32_t power_stars` | Power Stars the file has. |
| `uint32_t grand_stars` | Bit 0 Grand Star 1, to bit 6 Grand Star 7. |
| `uint32_t green_stars` | Bits 0 to 2. |
| `uint32_t open_domes` | 0 to 6. |
| `uint32_t luigi_unlocked` | 1: the file can be played as Luigi. |
| `uint32_t playing_luigi` | 1: it is being played as Luigi. |
| `uint32_t protected_save` | 1: a save session is on, so changes never reach the player's file. |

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

In the mod's start. Where `where` (a `LumaGameObjectsIn`) names `object`, the game makes `becomes` instead, or nothing for a null or "" becomes. The mod highest on the list wins. A becomes the game does not know: nothing is placed; a still model shows the placeholder (`Content.MissingModel` in the mod log); a treasure box holds what it held. The object a level starts the player with stays a player. `LUMA_OK`; after the mod's start: `LUMA_E_STATE` (reported); a where out of range, a null or "" object: `LUMA_E_ARGUMENT` (reported).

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

### `add_text_replacement`

```lumascript
game.add_text_replacement(target: text, replacement: text, options: game.TextOptions?) -> game.TextReplacement
```

```c
int32_t add_text_replacement(const LumaMod* mod, const char* target, const char* replacement, const LumaGameTextOptions* options, LumaGameTextReplacement* out);
```

Needs `game` 1.1 or later.

Shows `target`, wherever a message of the game or of a mod says it, as `replacement`, from the next time a text is drawn or opened; only shown words change. `options` (null: whole words in any capitals). `LUMA_OK` and the handle into `*out`; a null or "" target or replacement, one of more than `LUMA_GAME_TEXT_BYTES_MOST` bytes or with a control character, a flag that is none, a size below 1.1's, a null out: `LUMA_E_ARGUMENT` (reported); past `LUMA_GAME_TEXT_REPLACEMENTS_MOST` for the mod, or 256 for all mods: `LUMA_E_LIMIT` (reported). `*out` is 0 unless `LUMA_OK`.

### `remove_text_replacement`

```lumascript
game.remove_text_replacement(replacement: game.TextReplacement)
```

```c
int32_t remove_text_replacement(const LumaMod* mod, LumaGameTextReplacement replacement);
```

Needs `game` 1.1 or later.

Takes a replacement of this mod away; texts show the game's words again from the next time they are drawn or opened. `LUMA_OK`; a handle that is not one of the mod's standing replacements: `LUMA_E_HANDLE` (reported).

### `set_player_name_replacement`

```lumascript
game.set_player_name_replacement(replacement: text?)
```

```c
int32_t set_player_name_replacement(const LumaMod* mod, const char* replacement);
```

Needs `game` 1.1 or later.

Shows the player's names, Mario and Luigi in all their forms in the game's languages, as `replacement` (null: the game's names again, as ""). A second call changes it. `LUMA_OK`; more than `LUMA_GAME_TEXT_BYTES_MOST` bytes or a control character: `LUMA_E_ARGUMENT` (reported); past the limits of add_text_replacement: `LUMA_E_LIMIT` (reported).

### `change_object`

```lumascript
game.change_object(where: u32, object: text, becomes: text) -> bool
```

```c
int32_t change_object(const LumaMod* mod, uint32_t where, const char* object, const char* becomes);
```

Needs `game` 1.2 or later.

The functions below change and read, during play, what the four functions above set in the mod's start. A change lasts until the mod ends: its stop, a crash or its take-out gives back what was there before. 1.2. As set_object_change, at any time: from the next object made (a stage's objects from its next load), where `where` names `object` the game makes `becomes`, or nothing for a null or "" becomes; `object` itself as becomes shows the original. The object a level starts the player with stays a player. `LUMA_OK`. A where out of range or a bad text: `LUMA_E_ARGUMENT` (reported); more than 256 different names among all mods' changes: `LUMA_E_LIMIT` (reported).

### `object_change`

```lumascript
game.object_change(where: u32, object: text) -> text
```

```c
int64_t object_change(const LumaMod* mod, uint32_t where, const char* object, char* out, uint64_t size);
```

Needs `game` 1.2 or later.

What `where` makes of `object` now, into out (size bytes, NUL included), and returns its length in bytes: `object` itself where nothing changes it, "" where nothing is made. A where out of range, a bad object, a null out or size 0: `LUMA_E_ARGUMENT` (reported).

### `change_event_flag`

```lumascript
game.change_event_flag(flag: game.Flag) -> bool
```

```c
int32_t change_event_flag(const LumaMod* mod, const LumaGameFlag* flag);
```

Needs `game` 1.2 or later.

Changes what unlocks a progression row the game or a mod already has, at any time. The row and its new kind must be `LUMA_GAME_FLAG_STARS`, GALAXY_STARS or TWO_FLAGS: the other kinds are fixed once the game is up. `LUMA_OK`. A name no row has: `LUMA_E_NOT_FOUND`; a galaxy or a row it names that there is none of: `LUMA_E_NOT_FOUND`; both answers, not reported. Another kind, a number out of range, TWO_FLAGS rows that would depend on themselves: `LUMA_E_ARGUMENT` (reported); more than 256 changes among all mods: `LUMA_E_LIMIT` (reported).

### `event_flag`

```lumascript
game.event_flag(name: text) -> game.Flag?
```

```c
int32_t event_flag(const LumaMod* mod, const char* name, LumaGameFlag* out);
```

Needs `game` 1.2 or later.

The row `name` as it is now, into `*out` (out-&gt;size set by the mod). `LUMA_OK`; no such row: `LUMA_E_NOT_FOUND`, not reported; a bad name or out: `LUMA_E_ARGUMENT` (reported).

### `change_comet_schedule`

```lumascript
game.change_comet_schedule(dome: u32, comets: list<game.Comet>) -> bool
```

```c
int32_t change_comet_schedule(const LumaMod* mod, uint32_t dome, const LumaGameComet* comets, uint32_t count);
```

Needs `game` 1.2 or later.

As set_comet_schedule for dome 1 to 6 or a dome a mod added at the start, at any time: the dome begins its new schedule at the top. `LUMA_OK`. A galaxy there is none of, or a dome with no schedule: `LUMA_E_NOT_FOUND`, not reported; a null comets, a count of 0 or past `LUMA_GAME_COMETS_MOST`: `LUMA_E_ARGUMENT` (reported); before the game made its schedules (in the mod's start): `LUMA_E_STATE` (reported) (use set_comet_schedule there).

### `comet_schedule`

```lumascript
game.comet_schedule(dome: u32) -> list<game.Comet>?
```

```c
int32_t comet_schedule(const LumaMod* mod, uint32_t dome, LumaGameComet* out, uint32_t capacity, uint32_t* count);
```

Needs `game` 1.2 or later.

Dome `dome`'s schedule as it is now: up to capacity comets into out, and how many there are into *count. `LUMA_OK`; a dome with no schedule: `LUMA_E_NOT_FOUND`, not reported; a null count, or a null out with a capacity: `LUMA_E_ARGUMENT` (reported); in the mod's start: `LUMA_E_STATE` (reported).

### `progress`

```lumascript
game.progress() -> game.Progress?
```

```c
int32_t progress(const LumaMod* mod, LumaGameProgress* out);
```

Needs `game` 1.2 or later.

The progress of the file in play. `LUMA_OK`; no file in play (the title, the file select, the mod's start): `LUMA_E_STATE`, not reported; a null out or a size below 1.2's: `LUMA_E_ARGUMENT` (reported).

### `power_star`

```lumascript
game.power_star(galaxy: text, star: u32) -> u32?
```

```c
int32_t power_star(const LumaMod* mod, const char* galaxy, uint32_t star, uint32_t* out);
```

Needs `game` 1.2 or later.

`*out` 1 when the file has the Power Star `star` (1 to the galaxy's count) of `galaxy`. `LUMA_OK`; a galaxy that keeps no stars or a star it lacks: `LUMA_E_NOT_FOUND`, not reported; no file in play: `LUMA_E_STATE`, not reported; a bad galaxy or out: `LUMA_E_ARGUMENT` (reported).

### `set_power_star`

```lumascript
game.set_power_star(galaxy: text, star: u32, on: u32) -> bool
```

```c
int32_t set_power_star(const LumaMod* mod, const char* galaxy, uint32_t star, uint32_t on);
```

Needs `game` 1.2 or later.

Gives (on 1) or takes away (on 0) that star. It changes the player's save: the mod needs the permission save.game, or a save session must be on (svc.save.session), where nothing reaches the player's file; else `LUMA_E_DENIED` (reported). Statuses otherwise as power_star's; on past 1: `LUMA_E_ARGUMENT` (reported).

### `set_grand_star`

```lumascript
game.set_grand_star(number: u32, on: u32)
```

```c
int32_t set_grand_star(const LumaMod* mod, uint32_t number, uint32_t on);
```

Needs `game` 1.2 or later.

Grand Star `number` (1 to 7), as set_power_star: the Grand Stars the file has open the Observatory's domes. `LUMA_OK`; a number out of range or on past 1: `LUMA_E_ARGUMENT` (reported); else as set_power_star.

### `set_green_star`

```lumascript
game.set_green_star(number: u32, on: u32)
```

```c
int32_t set_green_star(const LumaMod* mod, uint32_t number, uint32_t on);
```

Needs `game` 1.2 or later.

Green Star `number` (1 to 3), as set_grand_star. `LUMA_OK`.

### `set_open_domes`

```lumascript
game.set_open_domes(count: u32)
```

```c
int32_t set_open_domes(const LumaMod* mod, uint32_t count);
```

Needs `game` 1.2 or later.

Opens the first `count` domes (0 to 6): Grand Stars 1 to count are given and the rest of 1 to 6 taken away. `LUMA_OK`; a count past 6: `LUMA_E_ARGUMENT` (reported); else as set_power_star.

### `story_flag`

```lumascript
game.story_flag(name: text) -> u32?
```

```c
int32_t story_flag(const LumaMod* mod, const char* name, uint32_t* out);
```

Needs `game` 1.2 or later.

`*out` 1 when the progression row `name` is on for the file in play. `LUMA_OK`; no such row: `LUMA_E_NOT_FOUND`, not reported; no file in play: `LUMA_E_STATE`, not reported; a bad name or out: `LUMA_E_ARGUMENT` (reported).

### `set_story_flag`

```lumascript
game.set_story_flag(name: text, on: u32) -> bool
```

```c
int32_t set_story_flag(const LumaMod* mod, const char* name, uint32_t on);
```

Needs `game` 1.2 or later.

Turns the progression row `name` on or off for the file in play, whatever its conditions. Only a row the save keeps can be turned (`LUMA_E_DENIED`, not reported, for one worked out from others: change what it is worked out from). Permission and statuses as set_power_star. `LUMA_OK`.

### `set_luigi_unlocked`

```lumascript
game.set_luigi_unlocked(on: u32)
```

```c
int32_t set_luigi_unlocked(const LumaMod* mod, uint32_t on);
```

Needs `game` 1.2 or later.

Lets the file play as Luigi on the file select (on 1) or not (on 0). Permission and statuses as set_power_star. `LUMA_OK`.

### `warp`

```lumascript
game.warp(stage: text, scenario: u32, spawn: u32) -> bool
```

```c
int32_t warp(const LumaMod* mod, const char* stage, uint32_t scenario, uint32_t spawn);
```

Needs `game` 1.2 or later.

Leaves for `stage`, mission `scenario` (1 to 8), at its start point `spawn` (0: the usual start, which is also taken when the stage has no start of that number), at the next step, as stepping into a galaxy does. `LUMA_OK`; a stage there is none of, a mission the stage does not have or a hidden star's (it is found inside another mission): `LUMA_E_NOT_FOUND`, not reported; not in a stage, or one already being left: `LUMA_E_BUSY`, not reported; a bad stage, a scenario or spawn out of range: `LUMA_E_ARGUMENT` (reported).

### `seed_random`

```lumascript
game.seed_random(seed: u32)
```

```c
int32_t seed_random(const LumaMod* mod, uint32_t seed);
```

Needs `game` 1.2 or later.

Sets the state of the game's random numbers, which its actors and scripts draw from: from here the same calls give the same numbers, so two runs with the same inputs play the same. A value random_state gave before puts that moment back. `LUMA_OK`.

### `random_state`

```lumascript
game.random_state() -> u32
```

```c
int32_t random_state(const LumaMod* mod, uint32_t* out);
```

Needs `game` 1.2 or later.

`*out` the state now, for seed_random. `LUMA_OK`; a null out: `LUMA_E_ARGUMENT` (reported).

### `add_collider`

```lumascript
game.add_collider(desc: game.ColliderDesc) -> game.Collider?
```

```c
int32_t add_collider(const LumaMod* mod, const LumaGameColliderDesc* desc, LumaGameCollider* out);
```

Needs `game` 1.2 or later.

Adds solid ground to the stage: a box, a sphere or a mesh, that players and objects stand on and bump into as the stage's own. It is there until remove_collider, the stage's end or the mod's end. `LUMA_OK` with `*out`. Not in a stage, or while it loads: `LUMA_E_STATE`, not reported. A null desc or out, a number that is not finite or out of range, a mesh with no triangle, a corner past the points, a triangle with no area: `LUMA_E_ARGUMENT` (reported). Over `LUMA_GAME_COLLIDERS_MOST` at once, a mesh over `LUMA_GAME_COLLIDER_TRIANGLES_MOST` triangles, or over `LUMA_GAME_COLLIDER_TRIANGLES_ALL_MOST` in the stage in all: `LUMA_E_LIMIT` (reported).

### `move_collider`

```lumascript
game.move_collider(collider: game.Collider, position: vec3, rotation: vec3)
```

```c
int32_t move_collider(const LumaMod* mod, LumaGameCollider collider, const float position[3], const float rotation[3]);
```

Needs `game` 1.2 or later.

Moves and turns a collider from the next step; what stands on it is carried along. rotation in degrees. `LUMA_OK`; a handle that is not one of the mod's standing colliders: `LUMA_E_HANDLE` (reported); a number that is not finite: `LUMA_E_ARGUMENT` (reported).

### `remove_collider`

```lumascript
game.remove_collider(collider: game.Collider)
```

```c
int32_t remove_collider(const LumaMod* mod, LumaGameCollider collider);
```

Needs `game` 1.2 or later.

Takes a collider away from the next step; what stood on it falls. `LUMA_OK`; a handle that is not one of the mod's standing colliders: `LUMA_E_HANDLE` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
