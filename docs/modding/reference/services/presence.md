---
title: presence service
shortTitle: presence
intro: Show your mod's own status on the player's Discord profile, and let friends ask to join.
contentType: reference
---

## About the presence service

`presence` puts your mod's status in place of the game's on the player's Discord profile: two lines of text, pictures, a timer and a party. No permission is needed. The player's DISCORD STATUS setting decides whether anything reaches Discord.

One mod holds presence at a time. When it clears its status and stops watching, or stops, Discord shows the game's galaxy and star again.

A party with a `join_secret` lets other players on Discord ask to join. Your mod hears `JOIN_REQUEST`, and answers with `reply`. When the player joins someone else's party from Discord, your mod hears `JOIN` with that party's secret. Put in the secret what your mod needs to connect, such as a session code. Treat a secret you receive as untrusted input.

Joining has two limits today: Discord's desktop app must be running, and the game and your mod must already be running. Discord does not start Nebula for a join.

```lumascript
use svc.presence

on start {
    let shown = presence.set(presence.Activity { details: "Race night", state: "Waiting for players", party_id: "race-42", party_size: 1, party_max: 4, join_secret: "race-42-code", large_text: "", small_image: "", small_text: "", start_seconds: 0, end_seconds: 0 })
    if not shown {
        log "presence is not available"
    }
    let watching = presence.watch(fn(e: presence.Event) {
        match e {
            presence.Event.Join(data) => {
                log "join with {data.secret}"
            }
            presence.Event.JoinRequest(data) => {
                let sent = presence.reply(data.id, 1)
            }
        }
    })
}
```

| Service | Version | Permission | C import | LumaScript |
|---|---|---|---|---|
| `presence` | 1.0 | None | `LUMA_SERVICE(slot, "presence", "1.0")` | `use svc.presence` |

The header is `native/include/luma_presence.h`. In LumaScript, a service is called by the last part of its name, such as `presence.` for `presence`. Each function below shows its LumaScript form first and its C form second. For how the forms are made, see [Calling services](calling-services.md). A C mod may import an earlier minor version when it calls only what that version has: each function says the version it needs when it is not 1.0.

## Limits and constants

| Name | Value | Description |
|---|---|---|
| `LUMA_PRESENCE_TEXT_MOST` | `128` | Bytes of details, state, party_id, join_secret, large_text and small_text. |
| `LUMA_PRESENCE_IMAGE_MOST` | `256` | Bytes of small_image. |

## Enumerations

### `LumaPresenceEvent`

| Name | Description |
|---|---|
| `LUMA_PRESENCE_EVENT_JOIN = 1` | The player joined a party from Discord: data, a `LumaPresenceJoin` (valid during the call) with its secret. |
| `LUMA_PRESENCE_EVENT_JOIN_REQUEST = 2` | Someone asks to join the party: data, a `LumaPresenceJoin` (valid during the call) with their id and name; answer with reply. |

### `LumaPresenceStatus`

What status() writes.

| Name | Description |
|---|---|
| `LUMA_PRESENCE_OFF = 0` | The player's DISCORD STATUS is off, or this system has no Discord. |
| `LUMA_PRESENCE_WAITING = 1` | On; Discord is not running or has not answered (tried every 15 s). |
| `LUMA_PRESENCE_SHOWN = 2` | Connected to Discord. |

## Structures

### `LumaPresenceActivity`

A status. Every text is UTF-8 without control characters, 2 bytes or more (Discord takes no shorter one), or null or "" to leave it out.

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPresenceActivity)`. |
| `uint32_t party_size` | Players in the party, 1 to party_max; 0 with party_max 0. |
| `uint32_t party_max` | Places in the party; 0: no count shown. |
| `uint32_t reserved` | 0. |
| `const char* details` | The first line. |
| `const char* state` | The second line. |
| `const char* party_id` | The party's name, the same for everyone in it. |
| `const char* join_secret` | What a joining player's game is given; with it, Discord offers to ask to join. Needs party_id (not equal to it) and party_max. Never written to a log. |
| `const char* large_text` | The large picture's words; left out: the game's name. |
| `const char* small_image` | A small picture: an https:// address, or an image of Nebula's Discord application. |
| `const char* small_text` | Its words; needs small_image. |
| `int64_t start_seconds` | Unix seconds the party's time started; 0: when the game started. |
| `int64_t end_seconds` | Unix seconds it ends (Discord counts down); 0: none. |

### `LumaPresenceJoin`

What a join event gives. Every text is 0-terminated; the ones the event has not are "".

| Name | Description |
|---|---|
| `uint32_t size` | `sizeof(LumaPresenceJoin)`. |
| `uint32_t reserved` | 0. |
| `char secret[132]` | JOIN: the party's join_secret. |
| `char id[32]` | JOIN_REQUEST: Discord's number of the account, digits: what reply takes. |
| `char name[128]` | JOIN_REQUEST: their name in UTF-8. |

## `presence` functions

In C, each function takes your mod (`const LumaMod* mod`) first. LumaScript passes it for you.

### `set`

```lumascript
presence.set(activity: presence.Activity) -> bool
```

```c
int32_t set(const LumaMod* mod, const LumaPresenceActivity* activity);
```

Shows `activity` in place of the game's status until clear or the mod stops. Everything is copied before it returns. Discord takes 5 changes in 20 s; past that the last one is sent when it may be. `LUMA_OK`; another mod holds presence: `LUMA_E_BUSY`; no Discord on this system: `LUMA_E_ABSENT`; a struct smaller than 1.0's, a text too long, too short, not UTF-8 or with a control character, a party count out of range, a join_secret without party_id and party_max, a time below 0: `LUMA_E_ARGUMENT` (reported).

### `clear`

```lumascript
presence.clear() -> bool
```

```c
int32_t clear(const LumaMod* mod);
```

The game's own status again. `LUMA_OK`, also when the mod shows none; another mod holds presence: `LUMA_E_BUSY`.

### `watch`

```lumascript
presence.watch(fn(e: presence.Event)?) -> bool
```

```c
int32_t watch(const LumaMod* mod, LumaEventFn fn, void* user);
```

Hears the two events at frames' starts; a null fn stops them. `LUMA_OK`; another mod holds presence: `LUMA_E_BUSY`; no Discord on this system: `LUMA_E_ABSENT`; an fn outside the mod's code: `LUMA_E_ARGUMENT` (reported).

Events: `JOIN(data)`, `JOIN_REQUEST(data)`.

### `reply`

```lumascript
presence.reply(user_id: text, accept: u32) -> bool
```

```c
int32_t reply(const LumaMod* mod, const char* user_id, uint32_t accept);
```

Answers a join request: accept 1 sends the invite (the other player's game then gets the join_secret), 0 turns it down. `LUMA_OK`; no unanswered request of that user_id: `LUMA_E_ABSENT`; not connected to Discord now: `LUMA_E_STATE`; accept not 0 or 1, a null user_id: `LUMA_E_ARGUMENT` (reported); another mod holds presence: `LUMA_E_BUSY`.

### `status`

```lumascript
presence.status() -> u32
```

```c
int32_t status(const LumaMod* mod, uint32_t* out);
```

Where presence stands, a `LumaPresenceStatus`. `LUMA_OK`; a null out: `LUMA_E_ARGUMENT` (reported).

## Further reading

* [Calling services](calling-services.md)
* [Services reference](index.md)
* [About services](../../concepts/services.md)
* [Permissions](../../concepts/permissions.md)
