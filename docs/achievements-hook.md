---
title: Achievements for other programs
shortTitle: Achievements hook
intro: Read Nebula's achievements from a file it keeps up to date, or receive each unlock as it happens through a file, a pipe, a socket or a host extension.
contentType: reference
---

## About the achievements hook

Nebula keeps its achievements in `achievements.ini` in the settings folder. Other programs, such as an overlay, a stream widget or a tracker, can follow them in two ways:

* Read `achievements_state.json`, the state file beside `achievements.ini`. Nebula writes it with every unlock.
* Receive events: one JSON object a line, sent the moment an achievement unlocks.

RecompLauncher has a channel of its own, which needs no option here: [Playing through RecompLauncher](using-nebula/recomplauncher.md).

Both use schema 1. A later schema only adds fields, so a reader should ignore fields it does not know.

The game never waits for a listener. Events go through a queue to a thread of their own. When the listener is gone or too slow, events are dropped (the queue holds 256 at most). The state file always has the whole picture.

## The state file

`achievements_state.json` is written atomically, so a reader never sees half a file. If it is missing at start, Nebula writes it before the first unlock.

While `achievements.ini` is there but cannot be read (another program holds it open, or access is denied), Nebula loads nothing from it and writes nothing over it or over the state file. Unlocks made meanwhile are kept, and written together with the file's own once it can be read again. A torn or damaged file is mended from `achievements.ini.bak`, the last copy that read cleanly.

The achievements that count Power Stars count only the stars a save on the drive holds. A star collected and then not saved (the save declined, the drive refused the write, the game closed first) unlocks nothing until a save holds it.

```json
{
  "schema": 1,
  "unlocked": 2,
  "total": 35,
  "achievements": [
    {"id": "first_star","group": "story","name": "A Star Is Born","unlocked": "2026-12-05T10:00:00Z"},
    {"id": "comets","group": "challenge","name": "Comet Chaser","unlocked": null}
  ],
  "mods": [
    {"id": "mod:example/first","unlocked": "2026-12-05T10:05:00Z"}
  ]
}
```

| Field | Meaning |
|---|---|
| `schema` | 1. |
| `unlocked`, `total` | How many of the game's achievements are unlocked, and how many there are. Mods' achievements are not counted. |
| `achievements` | Every achievement of the game, in the order the game lists them. `group` is `story`, `challenge` or `extra`. `name` is the English name. `unlocked` is the time of the unlock (UTC, ISO 8601), or `null` while it is locked. |
| `mods` | The achievements mods unlocked: `id` is `mod:` followed by the mod's own key, and `unlocked` the time. |

## Events

Name a target with `--achievement-hook`:

| Target | Where the events go |
|---|---|
| `jsonl:FILE` | Appended to FILE, one line each. |
| `pipe:NAME` | Windows: the named pipe `\\.\pipe\NAME`, which your program creates. Linux, macOS and Android: NAME is the path of a named pipe (made with mkfifo) your program has opened for reading. |
| `socket:PORT` | A TCP connection to PORT on 127.0.0.1, where your program listens. `socket:127.0.0.1:PORT` and `socket:localhost:PORT` are the same. No other host is accepted. |

A target Nebula does not accept is written to the log with the reason, and no events are sent.

Nebula connects to a pipe or socket when it has an event to send. When no listener is there, the event is dropped and the log says so once. A new connection always gets a `catalog` event first, then the event that opened it.

### catalog

Sent at start, and first on each new connection. It is the state file's object on one line, with `"event": "catalog"` after `schema`:

```json
{"schema":1,"event":"catalog","unlocked":2,"total":35,"achievements":[...],"mods":[...]}
```

### unlocked

Sent at each new unlock, never twice for the same achievement:

```json
{"schema":1,"event":"unlocked","id":"comets","group":"challenge","name":"Comet Chaser","mod":false,"time":"2026-12-05T10:00:00Z","unlocked":3,"total":35}
```

| Field | Meaning |
|---|---|
| `id` | The achievement's id, or `mod:` and the mod's key for a mod's. |
| `group` | `story`, `challenge` or `extra`; `mod` for a mod's. |
| `name` | The English name; `null` for a mod's. |
| `mod` | `true` for a mod's achievement. |
| `time` | When it unlocked (UTC, ISO 8601). |
| `unlocked`, `total` | The game's counts after this unlock. |

## Host extensions

A host extension (`native/include/nebula_host_extension.h`) receives the same lines by setting either or both of these functions:

```c
void (*on_achievement_unlocked)(void* user, const char* event_json);
void (*on_achievements_catalog)(void* user, const char* catalog_json);
```

Each line has no line end and is valid only during the call. The calls come on the hook's thread, in order, never on the game's thread. An extension built before these fields existed is given none.

## When no events are sent

* **A benchmark.** Nothing unlocks during one, and events are dropped.
* **The HDR calibration.** While it is open, events wait, and are sent when it closes.
* **Test runs.** A start with a hidden window, `--seconds`, `--start-check`, or host extensions that take no achievement events sends none. An extension that takes them receives them.

## Further reading

* [Command-line arguments](using-nebula/command-line-arguments.md)
