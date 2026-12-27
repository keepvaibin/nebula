---
title: Lifecycle, options, frames and content
shortTitle: Lifecycle, options, frames and content
intro: Lifecycle `on` handlers, mod options, runtime availability proofs, and content lookups in LumaScript.
contentType: reference
---

## About lifecycle, options, frames and content

This page explains how LumaScript mods respond to game lifecycle events with `on` handlers, bind player-configurable options from `luma.json`, prove runtime preconditions for game calls, and reference bundled mod assets.

```lumascript
option speed: f32           // declared in luma.json "options"; the compiler checks the name and type
option colour: text

on start { log "ready, speed {speed}" }         // after every import is bound
on stop { }                                     // before a reload, when the mod is turned off, or when the game ends
on frame { }                                    // once per game frame, at the frame's start (service time)
on option speed { }                             // an option changed on the Mods screen
on load { gIsLuigi = true }                     // game data read at run time, before the stage that uses it loads
on stage "EggStarGalaxy" { }                    // a stage became ready (service time / LumaKit stage)
on stage ready { }                              // any stage became ready
on player ready { }                             // the ready stage's player is there
on play { }                                     // every frame of play
on stage ended { }                              // the ready stage is gone or going
on draw draw.Point.HudAfter { }                 // a drawing point of the frame (service draw); 2D or 3D by point
on layers -> list<text> { return [] }           // which `when.code` layers are on; once a start, before content
```

An `option`'s type follows its kind in `luma.json`: `bool` for a toggle; `int` for a number whose `default`, `min`, `max` and `step` are all whole, and `f32` otherwise; `text` for a choice, a text, a key, a color (`#RRGGBB`) and a Mii (its ID). A button has no value: handle it with `on option KEY { }`.

A `uint8_t` field of a service's struct, such as `input.State.pressed`, is a number in LumaScript: write `if state.pressed != 0 { }`.

- **Dynamic layer selection (`on layers`):** Returns the list of conditional layers marked `"when": {"code": true}` that should be enabled. It runs once per launch after all mods load and before any `on start` handler; it can read the mod's options and local assets, but no game systems or other mods have started yet. Unknown layer names are ignored and logged. Nebula prepares its virtual filesystem using the returned list; if the active layer set differs from the prepared cache (on first run or after an option change), Nebula automatically restarts once before rendering to apply the new layers. If the returned list changes again during that restart, the prepared layers remain active until the next launch and a note is logged. A fault in `on layers` disables the mod (just like `on start`). `on layers` does not re-run during live hot-reload. A mod without `on layers` enables none of its `when.code` layers. Each mod may define at most one `on layers` handler returning `list<text>`. C mods implement the same behavior via the `layers` callback in `luma_mod` (`luma.h`).

- **Game state available during each event:**

  | Event | When it runs | Available game state |
  |---|---|---|
  | `on layers` | Once per launch, after all mods load and before any `on start` | Mod options and local mod files only; no game state. |
  | `on load` | At mod startup, immediately before `on start` | Same as `on start`. |
  | `on start` | At the beginning of game startup | Mod options, mod files, and all SDK services; game messages, archives, layouts, scenes, and objects are not yet loaded. |
  | `on frame` | Every frame from frame 1, including boot frames | Game messages become available a few frames in once system files load; a scene exists, but no gameplay stage until one loads. |
  | `on stage "NAME"` | Once per stage load, when stage `NAME` is ready (scene created and intro finished) | Guarantee set `stage`. |
  | `on stage ready` | Once per stage load, when any stage becomes ready | Guarantee set `stage`. |
  | `on player ready` | Once per stage load, on the first frame after stage ready when the player actor exists | Guarantee set `player`. |
  | `on play` | Every active gameplay frame (excluding pause menus, cutscenes, and skips) while the player exists | Guarantee set `player`. |
  | `on stage ended` | Once per stage unload, on the first frame after a ready stage begins leaving or ends | Guarantee set `system`. |

  Guarantee sets correspond to the `guarantees` groups in `luma_functions.json`: `system` covers save files and the comet scheduler (initialized shortly after boot and persistent thereafter); `stage` adds the active scene and standard scene objects; `player` adds the live player actor. Nebula verifies every requirement in a guarantee set before dispatching a handler.

  Use `on start` to register types, galaxies, hooks, and tables, read options and mod data, and start background tasks. A `text "Key"` reference created in `on start` resolves to localized game text when evaluated later; if evaluated before game messages finish loading (for example, logged, compared, interpolated, or passed to the game), it falls back to its key string and logs a one-time notice. Logic that accesses live game objects, the scene, or the player belongs in `on stage`, `on player ready`, `on play`, or a hook on the game function that creates the target object.

- **Precondition proofs (`S0154`):** Many game functions require specific runtime objects to exist (such as the active scene, a scene object, the player, or save data), declared under `needs` in `luma_functions.json` and documented on each function's reference page. LumaLink rejects a call (`S0154`) unless every precondition is statically proved at the call site, listing both the missing prerequisites and valid ways to prove them. Valid proof sources include:

  - The enclosing lifecycle handler's guarantee set, up to the first `wait` (because a stage may unload across a `wait`).
  - Inside a hook, the prerequisites of the hooked game function (since the game is actively invoking it); inside an `override fn`, both the virtual method's prerequisites and the `stage` guarantee set (since Nebula constructs and updates mod actors while a stage is live).
  - Conditional guards: `if can(F) { }` proves `F`'s requirements inside the block; `guard can(F) else { return }` and `if not can(F) { return }` prove them for the remainder of the scope; `and` combines proofs. `can(F)` queries `LumaCore.can_call` at runtime (passing a backtick-quoted overload such as `` can(`MR::f(int)`) `` checks that specific signature; otherwise all overloads of that name are checked).
  - Guarantee-set guards: `if holds("player") { }` proves all requirements of `"system"`, `"stage"`, or `"player"` via `LumaCore.holds`.
  - Null-check guards: `if let x = G() { }` proves any requirement listed under `G`'s `null_when` metadata.
  - Short-circuit logic: the right-hand side of `a and b` inherits proofs established by `a` (for example, `holds("player") and MR::isOnGroundPlayer()`); the right-hand side of `a or b` inherits proofs established by `not a`.
  - Postconditions: calling a function with `makes` metadata proves the created object for subsequent statements (for example, `MR::declareCoin` proves the `CoinHolder` required by `MR::appearCoinPop`).
  - Caller propagation: ordinary mod functions carry no implicit proofs—any unproved requirement in a function body propagates to its callers. Function values, deferred closures, tasks, exported functions, and state-machine bodies have no statically visible caller and must prove their own requirements. Immediate built-in closures (such as `any`, `map`, and `filter`) inherit proofs from the enclosing scope.

  Any loop containing a `wait` resets loop-carried proofs on subsequent iterations. `on frame`, `on start`, `on step`, service event callbacks, and tasks start with no active proofs—check `holds` or `can` explicitly. Nebula also enforces prerequisites at runtime: if a requirement is missing when called, the game function is not invoked, returns the zero/empty value for its return type (`0`, `none`, or an empty struct), and logs `Call.NotNow` once with the function name and missing prerequisite. C mods can query the same checks with `LumaCore.can_call` and `LumaCore.holds`. LumaKit applies the same guards, returning empty values safely during boot frames and on the title screen.

- **Compile-time content literals:** Reference bundled mod assets by path under `layers/` or by message key: `model "GoldBall"`, `effect "Burst"`, `sound "Throw"`, `layout "Timer"`, `text "Timer.Title"`, `font "Lyrics"`, `movie "Trailer"`, and `data "lyrics.json"` (returns raw bytes for use with APIs such as `json.decode`). LumaLink validates every literal against the mod's files at build time and reports a compile error if an asset is missing.
- **Dynamic content lookups:** `sound_named(name)`, `model_named(name)`, and sibling functions perform runtime lookup from a computed string, returning `none` if no matching asset exists. Because dynamic lookups cannot be verified at compile time, LumaLink lists every dynamic lookup in the build report.
- **Logging:** `log "..."` writes a message to the Nebula log attributed to your mod; `log fact "key" value` emits a structured assertion fact for the test harness.

## Further reading

* [LumaScript reference](index.md)
