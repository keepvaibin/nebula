---
title: Text and service values
shortTitle: Text and service values
intro: Working with SDK service structs, enums, constants, string formatting, and localized mod message rows in LumaScript.
contentType: reference
---

## About text and service values

This page explains how LumaScript maps C service structs, enums, and constants into script values, formats them in interpolated strings, and resolves localized text rows from your mod's message files.

## Smallest example

```lumascript
use svc.input

on start {
    let pad = input.Pad.CoStar
    log "pad {pad}, name kind {input.TEXT_NAME}"
}
```

This writes `pad CoStar, name kind 2` to the Nebula log.

## A service struct with pointer fields

Pointer fields in C service structs are represented as safe value types in LumaScript. The compiler populates the underlying pointer and paired length or count fields automatically at call time, so scripts omit the length/count field altogether.

| C field | LumaScript field |
|---|---|
| `const char *x` | `text` |
| `const void *x` (or `const uint8_t *`) paired with `uint64_t` size | `bytes` (size field omitted) |
| `const <Prefix><T> *x` paired with `uint32_t` count | `list<<name>.<T>>` (count field omitted) |

Omitting a pointer-backed field in a struct literal passes `NULL` (with count or size `0`) in C. Every non-pointer field is required (`S0075`), and the compiler sets `size` automatically. Helper structs not directly owned by a service table are scoped under their associated service (for example, `LumaNetHeader` is exposed as `net.internet.Header`).

<!-- sample: S0075 -->
```lumascript
use svc.net.internet as internet

on start {
    internet.http(internet.HttpRequest { url: "https://example.com/" }, fn(e: internet.Event) {
        return
    })
}
```

Because `timeout_ms` and `flags` are non-pointer fields, omitting them triggers `S0075`.

```lumascript
use svc.net.internet as internet

on start {
    let r = internet.http(internet.HttpRequest {
        url: "https://example.com/scores"
        headers: [internet.Header { name: "Accept", value: "application/json" }]
        timeout_ms: 5000
        flags: 0
    }, fn(e: internet.Event) {
        match e {
            internet.Event.Done(socket, value) => log "done: {value}"
            internet.Event.Error(socket, answer, value) => {
                if let a = answer { log "failed: {a}" }
            }
            else => return
        }
    })
    if r == none { log "refused" }
}
```

Here `method` and `body` are omitted, producing a `GET` request with an empty body. Calling this endpoint requires declaring the `net.internet` permission for the target host (`lumalink add permission net.internet <folder> --host example.com`).

## Enums and constants of a service

- **Named enums:** A C enum `<Prefix><T>` becomes `<name>.<T>`. Variant names strip the shared enum prefix and convert to CamelCase (for example, `LUMA_INPUT_PAD_CO_STAR` becomes `input.Pad.CoStar`).
- **Unnamed enum constants:** Entries in an unnamed `enum { }` become uppercase numeric constants on the service, just like integer `#define` macros (for example, `LUMA_INPUT_TEXT_NAME` becomes `input.TEXT_NAME`, and `LUMA_INPUT_BUTTON_A` becomes `input.BUTTON_A`). Event enum values are exposed as events rather than constants.
- **Shared status enum (`svc.Answer`):** All services share the status enum `svc.Answer` with variants `Denied`, `Absent`, `NotFound`, `Exists`, `Io`, `Timeout`, `Closed`, `Memory`, `Busy`, `Format`, `TooLarge`, and `Unreachable`. Event `status` fields have type `svc.Answer?`, where `none` indicates success. Reference the type through any imported service (for example, `internet.Answer`).

Service enums, game enums, and `svc.Answer` format as their variant names when interpolated into strings, whereas constants format as integers.

```lumascript
use svc.net.internet as internet

fn said(answer: internet.Answer?) -> text {
    if let a = answer {
        return "failed: {a}"
    }
    return "ok"
}
```

Passing a host-permission refusal to `said` returns `failed: Denied`.

## The mod's text rows

`text "Key"` looks up message entry `Key` in the player's active language and returns a `text` value. Define localized entries in `layers/<layer>/merge/MessageData/messages.json`; Nebula merges them into the game's message tables on import.

Each entry may be a plain string or an object containing `default` plus per-language overrides keyed by BCP-47 code (`fr`, `fr-CA`) or Nebula language name (`EuGerman`). Resolution checks the exact player locale first, then its base language, then `default`, and finally falls back to the raw key string. Named `{name}` placeholders are substituted using matching `name:` keyword arguments after the key.

```json
{
  "lines": {
    "Shop_Price": { "default": "{item} costs {price} star bits.", "fr": "{item} coûte {price} fragments d'étoile." }
  }
}
```

```lumascript
on start {
    let price = 30
    log text "Shop_Price"(item: "A mushroom", price: price)
}
```

Every placeholder in a message row must be passed by name. When checking against your mod's message files, the validator rejects missing placeholders (`S0137`), unknown placeholder names (`S0138`), and unnamed positional arguments (`S0139`).

## Logging text

`log` accepts any `text` expression—including literals, interpolated strings, `text "Key"` lookups, variables, and function return values—and writes it to the Nebula log under your mod's name. `fail` accepts the same expressions.

```lumascript
fn greeting(name: text) -> text {
    return "hello, {name}"
}

on start {
    let line = greeting("Luigi")
    log line
    log greeting("Mario")
}
```

## Text of the game

Game functions returning `const char16_t *` map to `text?`, converting the game's UTF-16 encoding to UTF-8. Binary message tags are decoded into bracketed tag syntax (see [Message tags](message-tags.md)), literal `[` characters escape to `[[`, and lone UTF-16 surrogates become `U+FFFD`. Passing `text` back to a game function expecting `const char16_t *` re-encodes bracketed tags into binary tags.

A `text "Key"` created during `on start` (before game message tables finish loading) stores the key and resolves dynamically when evaluated later. If evaluated before game messages exist, it returns the raw key string and logs a one-time notice.

## Limits

- `text "Key"` requires a plain string literal with no interpolation (`S0015`).
- Message placeholder validation runs only when the checker has access to the mod's message files. `lumalink build` does not read `messages.json`, so an undefined key compiles and falls back to displaying the raw key at runtime.
- Service structs containing non-slice pointer fields (such as a pointer to a scalar or a writable `char *` output buffer) cannot be used from LumaScript, though they remain usable from C mods.

## Further reading

* [LumaScript reference](index.md)
