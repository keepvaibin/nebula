---
title: mods, mods.ids and mods.install services
shortTitle: mods
intro: The mods services list the mods of the session, read your mod's options and other mods' kit data, give your names numbers that never clash, and ask the player to install a mod.
contentType: reference
---

## About the mods services

| | `mods` | `mods.ids` | `mods.install` |
|---|---|---|---|
| What it does | The session's list of mods, your mod's options, kit data, and news of other mods stopping | Numbers for your names in the game's numbered spaces | Asks the player to install a `.luma` |
| Version | 1.4 | 1.0 | 1.1 |
| Header | `luma_mods.h` | `luma_mods.h` | `luma_mods.h` |
| Permission | None | None | None |
| C import | `LUMA_SERVICE(slot, "mods", "1.4")` | `LUMA_SERVICE(slot, "mods.ids", "1.0")` | `LUMA_SERVICE(slot, "mods.install", "1.1")` |
| LumaScript | `use svc.mods` | `use svc.mods.ids`, then `ids.get(...)` | `use svc.mods.install`, then `install.request(...)` |

`mods.install` needs no permission because nothing installs without the player's answer on the import screen.

Calling another mod's functions is not part of these services. A mod calls a library mod through its `needs`. For more information, see [Modules and imports](../lumascript/modules.md).

## The session's list

The list is the mods as this session started them, in the order of the **Mods** list. It is read once, at the first call, and is fixed for the session, `state` included. A mod taken out later still reads as running. To learn that another mod stopped, use `watch_mods`.

A mod can read these facts of another mod: its ID, its name as the **Mods** page shows it, its version, its place in the list, its kind, whether it has code for this platform, and its state. A mod cannot read another mod's options, files, permissions or the player's answers.

## mods functions

### count

The number of mods in the session's list.

```c
uint32_t (*count)(const LumaMod* mod);
```

```lumascript
mods.count() -> u32
```

Game thread.

### at

The mod at `index` in the list.

```c
int32_t (*at)(const LumaMod* mod, uint32_t index, LumaModsInfo* out);
```

```lumascript
mods.at(index: u32) -> mods.Info?
```

| Parameter | Type | Description |
|---|---|---|
| `index` | `u32` | 0 is the top of the list. |

Game thread.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_OK` | The mod | Found. |
| `LUMA_E_NOT_FOUND` | `none` | Past the end of the list. |
| `LUMA_E_ARGUMENT` (reported) | `none` | A null `out`, or an `out->size` below 260, the 1.0 struct. |

### find

The mod with the ID `id`.

```c
int32_t (*find)(const LumaMod* mod, const char* id, LumaModsInfo* out);
```

```lumascript
mods.find(id: text) -> mods.Info?
```

Game thread. Returns as `at`. `LUMA_E_NOT_FOUND` when no mod has that ID. A null `id` is `LUMA_E_ARGUMENT`, reported.

### option

Your mod's own option `key`, as the player has it now, as text.

```c
int64_t (*option)(const LumaMod* mod, const char* key, char* buf, uint64_t size);
```

```lumascript
mods.option(key: text) -> text?
```

Game thread. `key` is the `key` of one of your `options` in `luma.json`. The text depends on the option's kind:

| Kind | Text |
|---|---|
| `choice` | The chosen value. `off` when the player turned an optional choice off. |
| `number` | The number as the **Mods** page shows it, in its shortest decimal form, such as `0.5` or `12`. |
| `toggle` | `1` for on, `0` for off. |
| `text` | The player's text, or the option's `default` until the player types one. |
| `key` | The control's name, or the option's `default` until the player binds another. |
| `color` | 1.3: `#RRGGBB`, or `#RRGGBBAA` for an option with `alpha`, in capitals. |
| `mii` | 1.3: the chosen Mii's ID (16 lowercase hex digits), or an empty text. A Mii removed from Nebula keeps its ID until the player chooses again. |

A `button` option has no value: reading one is refused.

In C, the text and a NUL are written into `buf`, and the call returns the text's length without the NUL. A null `buf` with `size` 0 asks the length.

| Returns | LumaScript | When |
|---|---|---|
| The length | The text | Read. |
| `LUMA_E_NOT_FOUND` (reported) | `none` | A null key, or a key that is not one of your mod's options (`Mods.OptionUnknown`). |
| `LUMA_E_DENIED` (reported) | `none` | A key naming another mod's option, `<mod id>/<key>` (`Mods.OptionNotOwn`). A mod reads only its own options. |
| `LUMA_E_TOO_LARGE` (reported) | `none` | `buf` is too short for the text and its NUL (`Mods.OptionBufferShort`). |

In LumaScript, you usually read options with `option` declarations instead. For more information, see [Mod structure and lifecycle](../lumascript/lifecycle.md).

### watch_options

Gets an `OPTION` event each time the player changes one of your options while your mod runs.

```c
int32_t (*watch_options)(const LumaMod* mod, LumaEventFn fn, void* user);
```

```lumascript
mods.watch_options(fn(e: mods.Event)?)
```

Events: `OPTION(value)`. `value` is the option's place in `luma.json`'s `options`, 0 for the first.

Game thread. Returns `LUMA_OK`. One event arrives for each option changed, in `luma.json` order, at the start of a frame after the **Mods** page applied the change. `option` called in the event gives the new value. A later call replaces `fn`. A null `fn`, or `none`, stops the events.

Layers chosen by options still change at the next start: the event says the value changed, not that content moved. The **Mods** page asks the player to restart for an option that a layer's `when` names, and for every option of a mod whose code chooses layers itself (`"when": {"code": true}`) or runs without watching its options. A watched option that no layer names applies at once, so the page doesn't ask.

In LumaScript, `on option KEY { }` runs when one option changes.

### set_option

Sets one of your own options. Needs `mods` 1.3 (Nebula 2.0.1).

```c
int32_t (*set_option)(const LumaMod* mod, const char* key, const char* value);
```

```lumascript
mods.set_option(key: text, value: text) -> bool
```

Game thread. `value` is written as `option` reads it: a choice's value or `off`, a number, `0` or `1`, a text, `#RRGGBB` (or `#RRGGBBAA`), a Mii's ID or an empty text. The value is the option's at once, is kept as the player's choice and shows on the **Mods** page. `on option KEY` runs once at the next frame's start. A value the option already has sends no event. `set_option` works whatever the option's `enabled_when` and `visible_when` say.

| Returns | When |
|---|---|
| `LUMA_OK` | Set, or already that value. |
| `LUMA_E_ARGUMENT` (reported) | A null key or value (`Service.Argument`), or a value the option does not take (`Mods.OptionValueRefused`). |
| `LUMA_E_NOT_FOUND` (reported) | Not one of your mod's options (`Mods.OptionUnknown`). |
| `LUMA_E_DENIED` (reported) | Another mod's option (`Mods.OptionNotOwn`), a `button` or a `key` option (`Mods.OptionNotSettable`). |

```lumascript
use svc.mods

on option recolor {
    mods.set_option("shirt", "#C03030")
}

on option shirt {
    log "shirt is {mods.option("shirt") ?? ""}"
}
```

The `recolor` and `shirt` options are those of the [format 1.2 example](../luma-json.md#format-12-options).

### emit

Sends bytes on a topic to every running mod that watches it. Needs `mods` 1.4 (Nebula 2.0.1).

```c
int32_t (*emit)(const LumaMod* mod, const char* topic, const void* data, uint64_t size);
```

```lumascript
mods.emit(topic: text, data: bytes) -> bool
```

Game thread. Each watcher, your own mod too, gets one `TOPIC` event a message, in the order sent, at the start of the next frame. A mod that starts watching later does not get it. It needs no permission: nothing leaves the game. Give the topic your mod's ID as a prefix, such as `my-mod/round`, so it does not meet another mod's.

| Returns | When |
|---|---|
| `LUMA_OK` | Sent, also when nobody watches. |
| `LUMA_E_BUSY` | A watcher has 256 messages or 1 MiB waiting. Nothing was sent to anyone. Try again at a later frame. |
| `LUMA_E_ARGUMENT` (reported) | A topic that is not 1 to 64 bytes of UTF-8 without control characters, null `data` with a `size` above 0, or a `size` above 65536. |

```lumascript
use svc.mods

on stage ready {
    mods.emit("jump-counter/jumped", b"\x01")
}
```

### watch_topic

Gets a `TOPIC` event for each message sent on a topic. Needs `mods` 1.4.

```c
int32_t (*watch_topic)(const LumaMod* mod, const char* topic, LumaEventFn fn, void* user);
```

```lumascript
mods.watch_topic(topic: text, fn(e: mods.Event)?)
```

Events: `TOPIC(data, value)`. `data` is the message's bytes, valid during the call. `value` is the sender as `caller()` numbers a mod; `of_mod` gives its ID.

Game thread. A later call for the same topic replaces `fn`. A null `fn`, or `none`, stops the events and drops the messages that wait. A mod can watch 64 topics at once.

| Returns | When |
|---|---|
| `LUMA_OK` | Watching, or stopped. |
| `LUMA_E_LIMIT` (reported) | 64 topics are watched already. |
| `LUMA_E_ARGUMENT` (reported) | A bad topic. |

```lumascript
use svc.mods

on start {
    mods.watch_topic("jump-counter/jumped", fn(e: mods.Event) {
        log "a jump"
    })
}
```

### set_option_choices

Gives one of your `choice` options a new list of choices, for the **Mods** page to show. Needs `mods` 1.4.

```c
int32_t (*set_option_choices)(const LumaMod* mod, const char* key, const LumaModsChoice* choices, uint32_t count);
```

```lumascript
mods.set_option_choices(key: text, choices: list<mods.Choice>) -> bool
```

`LumaModsChoice` is `{ const char* id; const char* name; }`: `id` (1 to 64 bytes) is what `option` reads and `set_option` takes; `name` (1 to 96 bytes) is what the page shows. Both are UTF-8 without control characters.

Game thread. The list replaces the choices of `luma.json` and is kept for later starts, until your next call or until the player forgets the removed mod's data. An option whose `luma.json` choices include `off` keeps **Off** beside your list.

The option's value does not change and no event follows. A value the new list does not hold is kept: `option` still reads it, and the page shows it with **This option is no longer available.** until the player picks another.

| Returns | When |
|---|---|
| `LUMA_OK` | The list is set. |
| `LUMA_E_ARGUMENT` (reported) | A null `key` or `choices`, a count outside 1 to 256, a bad ID or name, an ID used twice, or the ID `off`. |
| `LUMA_E_NOT_FOUND` (reported) | Not one of your mod's options. |
| `LUMA_E_DENIED` (reported) | Another mod's option, or an option that is not a `choice`. |
| `LUMA_E_IO` | The list could not be written. It holds until the game ends. |

### watch_mods

Gets a `STOPPED` event each time another mod stops while yours runs, and a `FORGOTTEN` event each time the player deletes a removed mod's data.

```c
int32_t (*watch_mods)(const LumaMod* mod, LumaEventFn fn, void* user);
```

```lumascript
mods.watch_mods(fn(e: mods.Event)?)
```

Events: `STOPPED(data)` and `FORGOTTEN(data)`. `data` is the other mod's ID, as text.

Game thread. Returns `LUMA_OK`.

* A mod stops when the player turns it off on the **Mods** page, removes it, reloads it, or when the guard stops it. The event arrives after its stop and before its code is unloaded. A library mod removes what it made for that mod.
* A mod's data is forgotten when the player uses **Forget** on its line under the **Mods** page's removed mods. The game drops its numbers, its values in the game files and every value a mod keeps for it under `<id>/` keys, its global file and its data folder. A library drops anything else it holds for that ID.

A later call replaces `fn`. A null `fn`, or `none`, stops the events.

This mod logs each mod that stops or is forgotten:

```lumascript
use svc.mods

fn heard(e: mods.Event) {
    match e {
        mods.Event.Stopped(data) => log "{data} stopped"
        mods.Event.Forgotten(data) => log "{data}'s data was forgotten"
        else => return
    }
}

on start {
    mods.watch_mods(heard)
}
```

In a library mod written in LumaScript, `on mods.stopped(gone) { }` runs when a mod that called the library's functions stops. For more information, see [Library mods](../lumascript/modules.md#library-mods).

### kit_names

The names of the `kit/<module>/<name>.json` files in another mod.

```c
int32_t (*kit_names)(const LumaMod* mod, uint64_t of, const char* module, char* buf, uint64_t size, uint64_t* length);
```

```lumascript
mods.kit_names(of: u64, module: text) -> list<text>?
```

Kit data is the data files a mod ships for a library mod to read, such as LumaKit's `kit/actor/` files. A library mod reads them for each mod that needs it.

| Parameter | Type | Description |
|---|---|---|
| `of` | `u64` | A mod, as LumaScript's `caller()` gives it. |
| `module` | `text` | 1 to 64 of `a-z 0-9 _ - .`, not starting with a dot, with no `..`. |

Game thread. In C, the names are written into `buf` sorted byte for byte, each followed by a 0 byte, and `*length` is the bytes they take. A null `buf` with `size` 0 asks the length. A folder mod reads like a `.luma`.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_OK` | The names | Read. An empty list when there are none. |
| `LUMA_E_TOO_LARGE` | `none` | `size` is below `*length`. Nothing is written. |
| `LUMA_E_DENIED` (reported) | `none` | `of` is not running, is not a mod, or is neither your mod nor a mod that names yours in its `needs` (`Mods.KitNotNeeded`). |
| `LUMA_E_ARGUMENT` (reported) | `none` | A `module` outside the rule, a null `length`, or a null `buf` with a `size` above 0. |

### kit_read

The bytes of `kit/<module>/<name>.json` in another mod.

```c
int32_t (*kit_read)(const LumaMod* mod, uint64_t of, const char* module, const char* name, void* buf, uint64_t size,
                    uint64_t* length);
```

```lumascript
mods.kit_read(of: u64, module: text, name: text) -> bytes?
```

Game thread. The file is read once and kept until `of` stops. `of`, `module` and `name` follow the rules of `kit_names`.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_OK` | The bytes | Read. |
| `LUMA_E_NOT_FOUND` | `none` | No such file. |
| `LUMA_E_TOO_LARGE` | `none` | `size` is below `*length`. Nothing is written. |
| `LUMA_E_FORMAT` (reported) | `none` | The file is over 4 MiB (`Mods.KitTooLarge`). |
| `LUMA_E_IO` | `none` | It could not be read. |
| `LUMA_E_DENIED` (reported) | `none` | As `kit_names`. |

### needing

The running mods with code whose `needs` names your mod, in the order of the **Mods** list.

```c
int32_t (*needing)(const LumaMod* mod, uint64_t* out, uint32_t capacity, uint32_t* count);
```

```lumascript
mods.needing() -> list<u64>
```

Game thread. Each mod is a `caller()` number. In C, up to `capacity` numbers are written into `out`, and `*count` is how many there are, which may be more than `capacity`. Returns `LUMA_OK`. A null `count`, or a null `out` with a `capacity` above 0, is `LUMA_E_ARGUMENT`, reported.

### of_mod

The mod a `caller()` number names.

```c
int32_t (*of_mod)(const LumaMod* mod, uint64_t which, LumaModsInfo* out);
```

```lumascript
mods.of_mod(which: u64) -> mods.Info?
```

Game thread. A library uses it to put what it holds for each mod in the **Mods** list's order, by `order`.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_OK` | The mod | Found. |
| `LUMA_E_NOT_FOUND` | `none` | `which` is no mod the game runs now: 0, any other number, or a mod that stopped. |
| `LUMA_E_ARGUMENT` (reported) | `none` | A null `out`, or an `out->size` below 260. |

### stats

Each running mod's numbers: how long its code takes, what it draws, its hooks, its reloads and its faults. Needs `mods` 1.2 or later.

```c
int32_t (*stats)(const LumaMod* mod, LumaModsStats* out, uint32_t capacity, uint32_t* count);
```

```lumascript
mods.stats() -> list<mods.Stats>
```

Game thread. The mods come in the **Mods** list's order, one `LumaModsStats` each. The times are measured around every call into the mod's own code: its handlers, hooks, events and draw points. A dev panel uses it to show which mod costs the most.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_OK` | The list | Always for a script. In C, `*count` is the number of running mods, which may be more than `capacity`. |
| `LUMA_E_ARGUMENT` (reported) | | A null `count`, a null `out` with a `capacity` above 0, or an `out[i].size` below 108. |

### session_hash

The session's mod stack as a short fingerprint, such as `LUMA-4F9A-8C21`. Needs `mods` 1.2 or later.

```c
int32_t (*session_hash)(const LumaMod* mod, char* buf, uint32_t size);
```

```lumascript
mods.session_hash() -> text
```

Game thread. The fingerprint comes from Nebula's version and each mod of the list, in its order, with its version and whether it is on. The same mods, versions, states and order give the same text on any machine. Show it in a bug report or a speedrun's overlay so others can match your mod list.

In C, `buf` gets the text and a NUL, 15 bytes. A null `buf` or a `size` below 15 is `LUMA_E_ARGUMENT` (reported).

### watch_reload

Gets a `RELOAD` event after each hot reload of any mod in dev mode. Needs `mods` 1.2 or later.

```c
int32_t (*watch_reload)(const LumaMod* mod, LumaEventFn fn, void* user);
```

```lumascript
mods.watch_reload(fn(e: mods.Event)?)
```

Events: `RELOAD(data)`. `data` is the reload's result as JSON text, with the same fields as the result file LumaLink reads: `n`, `kind`, `ok`, `ms`, `count`, `why` and `restart`. `value` is the reload's time in milliseconds. A failed reload has the status `LUMA_E_FORMAT`, and the mod runs as it was.

Game thread. A later call replaces the function. Pass `none` (a null `fn` in C) to stop the events. Returns `LUMA_OK`. Outside dev mode, no reload happens, so no event comes.

## mods limits

| C constant | LumaScript | Value | Meaning |
|---|---|---|---|
| `LUMA_MODS_KIT_FILE_MOST` | `mods.KIT_FILE_MOST` | 4194304 | The largest kit file `kit_read` gives, in bytes (4 MiB). |
| `LUMA_MODS_EMIT_MOST` | `mods.EMIT_MOST` | 65536 | The most bytes of one message. |
| `LUMA_MODS_TOPICS_MOST` | `mods.TOPICS_MOST` | 64 | The most topics one mod watches at once. |
| `LUMA_MODS_TOPIC_WAITING_MOST` | `mods.TOPIC_WAITING_MOST` | 256 | The most messages waiting for one watcher of a topic. |
| `LUMA_MODS_TOPIC_WAITING_BYTES` | `mods.TOPIC_WAITING_BYTES` | 1048576 | The most bytes waiting for one watcher of a topic. |
| `LUMA_MODS_CHOICES_MOST` | `mods.CHOICES_MOST` | 256 | The most choices `set_option_choices` takes. |

## mods events

`handle` is 0.

The kinds are the header's `LumaModsEvent`:

| Kind | Value | LumaScript case | Description |
|---|---|---|---|
| `LUMA_MODS_EVENT_OPTION` | 1 | `mods.Event.Option(value)` | To `watch_options`' function. `value` is the option's place in `options` in `luma.json`, 0 for the first. No data. |
| `LUMA_MODS_EVENT_STOPPED` | 2 | `mods.Event.Stopped(data)` | To `watch_mods`' function. `data` is the stopped mod's ID as UTF-8 text, valid during the call. `value` is 0. |
| `LUMA_MODS_EVENT_FORGOTTEN` | 3 | `mods.Event.Forgotten(data)` | To `watch_mods`' function. `data` is the forgotten mod's ID. `value` is 0. |
| `LUMA_MODS_EVENT_RELOAD` | 4 | `mods.Event.Reload(data)` | To `watch_reload`'s function. `data` is the reload's result as JSON text. `value` is its time in milliseconds. Needs `mods` 1.2 or later. |
| `LUMA_MODS_EVENT_TOPIC` | 5 | `mods.Event.Topic(data, value)` | To `watch_topic`'s function. `data` is the message's bytes. `value` is the sender's `caller()` number. Needs `mods` 1.4. |

Each event's status is `LUMA_OK`, except a failed reload's, which is `LUMA_E_FORMAT`.

## mods structs and enums

### LumaModsInfo

`mods.Info` in LumaScript.

| Field | C type | LumaScript | Description |
|---|---|---|---|
| `size` | `uint32_t` | | `sizeof(LumaModsInfo)` as the mod was built. |
| `order` | `uint32_t` | `u32` | Its place in the list from the top, from 1. |
| `kind` | `LumaModsKind` | `mods.Kind` | What kind of mod it is. |
| `state` | `LumaModsState` | `mods.State` | Its state when the list was read. |
| `has_code` | `uint32_t` | `u32` | 1 when it has code for this platform, 0 when not. |
| `reserved` | `uint32_t` | | 0. |
| `id` | `char[68]` | `text` | Its ID. |
| `name` | `char[132]` | `text` | Its name as the **Mods** page shows it: its name in `luma.json`'s `text` for the player's language, else its `name`, else its ID. |
| `version` | `char[36]` | `text` | Its `version` in `luma.json`. Empty when it has none. |

### LumaModsStats

`mods.Stats` in LumaScript. Needs `mods` 1.2 or later. Its size in version 1.2 is 108 bytes.

| Field | C type | LumaScript | Description |
|---|---|---|---|
| `size` | `uint32_t` | | `sizeof(LumaModsStats)` as the mod was built. |
| `order` | `uint32_t` | `u32` | Its place in the list from the top, from 1. |
| `id` | `char[68]` | `text` | Its ID. |
| `frame_us` | `uint32_t` | `u32` | Its code's time in a frame, in microseconds, averaged over the last 120 frames. |
| `worst_us` | `uint32_t` | `u32` | Its code's longest time in one of those 120 frames, in microseconds. |
| `draw_prims` | `uint32_t` | `u32` | The primitives it drew in the last frame. |
| `hooks` | `uint32_t` | `u32` | The hooks it has installed now. |
| `reloads` | `uint32_t` | `u32` | Its hot reloads this session. |
| `guard_faults` | `uint32_t` | `u32` | The faults caught in its code this session. |
| `last_reload_ms` | `uint32_t` | `u32` | How long its last reload took, in milliseconds. 0 before any. |
| `last_reload_ok` | `int32_t` | `i32` | 1 when its last reload worked, 0 when it failed, -1 before any. |

### LumaModsKind

`mods.Kind` in LumaScript.

| C | LumaScript | Value | Meaning |
|---|---|---|---|
| `LUMA_MODS_LUMA` | `mods.Kind.Luma` | 0 | A `.luma` mod. |
| `LUMA_MODS_RIIVOLUTION` | `mods.Kind.Riivolution` | 1 | A Riivolution mod. |
| `LUMA_MODS_TEXTURES` | `mods.Kind.Textures` | 2 | A texture pack. |
| `LUMA_MODS_FILES` | `mods.Kind.Files` | 3 | Loose files. |

### LumaModsState

`mods.State` in LumaScript.

| C | LumaScript | Value | Meaning |
|---|---|---|---|
| `LUMA_MODS_RUNNING` | `mods.State.Running` | 0 | Its code runs, or it has no code and its content is in. |
| `LUMA_MODS_OFF` | `mods.State.Off` | 1 | The player turned it off. |
| `LUMA_MODS_REFUSED` | `mods.State.Refused` | 2 | The check refused it. Its page on the **Mods** page says why. |
| `LUMA_MODS_NOT_STARTED` | `mods.State.NotStarted` | 3 | On, but its code did not start: the player's answer is waiting, or a mod it needs is not running. |
| `LUMA_MODS_TAKEN_OUT` | `mods.State.TakenOut` | 4 | Taken out while the game runs. |

The list is fixed for the session, so no call gives `TakenOut`.

## mods.ids

The game identifies some things by number. Two mods that each pick a number could pick the same one. `mods.ids` gives each of your names a number that no other mod's name has, and the same number in every session.

### Spaces

| Space | C constant | Mods' numbers | What a number is for |
|---|---|---|---|
| `message` | `LUMA_MODS_SPACE_MESSAGE` | 0x01000000 to 0x01FFFFFF | A message one mod's actors send and another mod's actors receive. It is above every attack number, so it reaches a receiver's `receiveOtherMsg`, and the game's own actors ignore it. |
| `sensor` | `LUMA_MODS_SPACE_SENSOR` | 0x01000000 to 0x01FFFFFF | A sensor type of a mod's actors. The game takes it as a character's sensor, so it meets the player, rides, eyes, map objects and other characters. |

A space is added by Nebula, never by a mod. Stage switches, event flags, effect names and sound names are not numbered spaces: use the game's functions, the `save` service, and your mod's content for them.

### How numbers are given

* The key is `<your mod's id>/<name>`. A name is 1 to 64 of `a-z 0-9 _ - .`.
* The first request gives a number. Every later request of the same key gives the same number, in this session, the next, and after a reinstall.
* The first number tried is derived from the key, then the next free number upward. So every machine with the same mods gives the same numbers, whatever order they asked in, unless two keys meet. When two keys meet, the one that asked first on that machine keeps the number, and the mod log gets the note `Mods.IdMoved`.
* To send a number to another machine, as in co-op play, send the key and ask `get` or `of` on each side. Never send a raw number.
* Numbers are kept in `mod-ids.json` in Nebula's settings folder. A number is never given to another key, also after its mod is removed. A renamed mod with `takes_over` keeps its old ID's numbers.

### get

The number for `<your mod's id>/<name>` in `space`.

```c
int32_t (*get)(const LumaMod* mod, const char* space, const char* name, uint32_t* out);
```

```lumascript
ids.get(space: text, name: text) -> u32
```

Game thread. Returns `LUMA_OK` and the number. An unknown space, a name outside the rule, or a null `out` is `LUMA_E_ARGUMENT`. A full space is `LUMA_E_LIMIT`. Both are reported, and LumaScript then gives 0.

### of

Another mod's number, read only.

```c
int32_t (*of)(const LumaMod* mod, const char* space, const char* mod_id, const char* name, uint32_t* out);
```

```lumascript
ids.of(space: text, mod_id: text, name: text) -> u32?
```

Game thread.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_OK` | The number | That mod asked for `<mod_id>/<name>` in this or an earlier session. |
| `LUMA_E_NOT_FOUND` | `none` | It has not. |
| `LUMA_E_ARGUMENT` (reported) | `none` | A bad space, mod ID or name, or a null `out`. |

## mods.install

### request

Asks the player to install a `.luma` from your mod's data folder.

```c
int32_t (*request)(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
install.request(path: text, fn(e: install.DoneEvent)) -> install.Request?
wait install.request(path: text) -> u64?
```

| Parameter | Type | Description |
|---|---|---|
| `path` | `text` | A file ending in `.luma` in your mod's data folder, written there with `fs.write`. |

Game thread. The import screen opens and shows the mod. It has three choices: **Install**, **Not now**, and **Don't ask again**. When the same mod is installed at an older version, the button reads **Update** and the screen names both versions. An installed mod starts the next time Nebula starts. The mod log gets the note `Mods.InstallAsked`, naming the file's name but never its path.

| Returns | LumaScript | When |
|---|---|---|
| `LUMA_PENDING` | The request | The screen opens. A `DONE` event follows, never inside this call. The request is closed after it. |
| `LUMA_E_BUSY` | `none` | A request of your mod is open, any screen waiting on the player is up, or the game is held by a mod or in a cutscene the game marks unskippable. A **Not now** starts no waiting time: the next request shows the screen again, until the player chooses **Don't ask again**. |
| `LUMA_E_NOT_FOUND` | `none` | No file at `path`. |
| `LUMA_E_DENIED` | `none` | The player chose **Don't ask again** for your mod before. No screen opens. The player can change this on your mod's page, under "May ask to install mods". |
| `LUMA_E_ABSENT` | `none` | This game has no install screen. |
| `LUMA_E_ARGUMENT` (reported) | `none` | A path outside your data folder or not ending in `.luma`, or a null `fn` or `out`. |

### propose_stack

Asks the player to change which mods are on, and their order, to match a list. Needs `mods.install` 1.1 (Nebula 2.0.1). A mod that plays with others uses it so everyone has the same `session_hash`.

```c
int32_t (*propose_stack)(const LumaMod* mod, const char* list, LumaEventFn fn, void* user, LumaHandle* out);
```

```lumascript
install.propose_stack(list: text, fn(e: install.DoneEvent)) -> install.Request?
```

| Parameter | Type | Description |
|---|---|---|
| `list` | `text` | One mod a line from the top of the **Mods** list: `+` and the ID for on, `-` and the ID for off. At most 256 lines and `LUMA_MODS_STACK_BYTES_MOST` (18432) bytes. A mod the list does not name is turned off and stays below the named ones. |

Game thread. A screen names your mod and shows every mod that would be turned on, turned off or moved, and every mod of the list the player does not have. It has a switch, **Restore my mod list next launch** (on), and three choices: **Apply and restart**, **Not now**, and **Don't ask again**.

**Apply and restart** keeps the player's current list as the profile **Your list**, writes the new one and starts Nebula again. With the switch on, **Your list** is back the next time the player launches Nebula. Nothing is installed, and no answer about a mod's code or permissions changes: a mod turned on asks as it does at any first start.

| Returns | When |
|---|---|
| `LUMA_PENDING` | The screen opens. A `DONE` event follows, never inside this call. After **Apply and restart** the game starts again, and the event may not arrive. |
| `LUMA_E_EXISTS` | The list is as proposed already. No screen opens. |
| `LUMA_E_BUSY` | A request of your mod is open, another screen waits on the player, or the player said no to your list less than 60 seconds ago. |
| `LUMA_E_DENIED` | The player chose **Don't ask again** for your mod before. |
| `LUMA_E_ABSENT` | This game has no such screen, or Nebula cannot start itself again here (iPhone and iPad). |
| `LUMA_E_ARGUMENT` (reported) | A null list, a list of another form or with an ID twice, or a null `fn` or `out`. |

```lumascript
use svc.mods.install

on stage ready {
    install.propose_stack("+coin-race\n+big-mario\n-hard-mode", fn(e: install.DoneEvent) {
        log "answered"
    })
}
```

The `DONE` statuses of a proposal are `LUMA_OK` (written, the restart follows), `LUMA_E_DENIED` (the player said no) and `LUMA_E_IO` (the list could not be written and is unchanged).

### cancel

Ends a request. The screen closes as **Not now** when still open. No event is delivered after this returns.

```c
int32_t (*cancel)(const LumaMod* mod, LumaHandle handle);
```

```lumascript
install.cancel(handle: install.Request)
```

Returns `LUMA_OK`. A handle that is not your mod's open request is `LUMA_E_HANDLE`, reported.

### Events

The kinds are the header's `LumaModsInstallEvent`:

| Kind | Value | LumaScript record | Statuses |
|---|---|---|---|
| `LUMA_MODS_INSTALL_EVENT_DONE` | 1 | `install.DoneEvent` | `LUMA_OK` installed, on or off as the player chose; `LUMA_E_DENIED` the player said no, or closed the screen; `LUMA_E_FORMAT` the check refused the mod (the screen shows why), or the file changed while it was read; `LUMA_E_EXISTS` nothing was placed: the same files are installed, or a newer version of that ID is (the same version with other files replaces the installed one). `value` is 0. No data. |

No `mods.install` event carries `LUMA_E_CANCELLED`. `cancel`, your mod's stop and the game's end send nothing.

## Removed mods

A mod is removed when its folder is gone. Turning a mod off, or taking it out, does not remove it. A removed mod's numbers, its saved values and the progress in the galaxies it adds are kept, so they work again when it returns. While it is away, its stars do not count. The **Mods** page lists each removed mod with what it keeps, and **Forget** deletes all of it after the player confirms.

## Example

This library-style code reads each needing mod's kit files.

```lumascript
use svc.mods

fn load_all() {
    for m in mods.needing() {
        guard let info = mods.of_mod(m) else {
            continue
        }
        for name in mods.kit_names(m, "shapes") ?? [] {
            if let data = mods.kit_read(m, "shapes", name) {
                log "{info.id}: kit/shapes/{name}.json is {data.len()} bytes"
            }
        }
    }
}

on start {
    log "{mods.count()} mods in this session"
    if let me = mods.find("my-mod") {
        log "my place in the list: {me.order}"
    }
    load_all()
}
```

## Mod log messages

| Code | ID | Level | Message |
|---|---|---|---|
| 160 | `Mods.IdMoved` | Note | `{key} was given {number} in {space}; {other} already held its first choice.` |
| 161 | `Mods.IdsUnreadable` | Error | `The list of mod numbers could not be read. It was saved as mod-ids.json.bad and a new list was started.` |
| 162 | `Mods.Forgotten` | Note | `{mod}'s saved data was deleted.` |
| 163 | `Mods.InstallAsked` | Note | `{mod} asked to install {file}.` |
| 164 | `Mods.TookOver` | Note | `{mod} now uses the saved data of {old}.` |
| 165 | `Mods.OptionUnknown` | Error | `{mod} asked for an option it does not have: {key}.` |
| 166 | `Mods.OptionNotOwn` | Error | `{mod} asked for {key}, another mod's option; a mod reads only its own.` |
| 167 | `Mods.OptionBufferShort` | Error | `{mod} gave {size} bytes for its option {key}, which needs {needed}.` |
| 173 | `Mods.NotChecked` | Error | `{mod} was not checked, so it is off: its folder cannot be read, or the mod checker did not load (reinstall Nebula).` |

The services also use `Mods.KitNotNeeded` and `Mods.KitTooLarge`, and the common messages. For more information, see [Calling services](calling-services.md#mod-log-messages).

## Further reading

* [LumaKit](../lumakit/index.md), which reads kit data with these functions
* [save service](save.md)
* [luma.json](../luma-json.md)
