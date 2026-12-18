---
title: The game by name
shortTitle: The game by name
intro: Accessing game functions, fields, classes, enums, and globals directly by name in LumaScript.
contentType: reference
---

## About the game by name

Every function, field, class, enum, and global declared in the game metadata is in scope by name. This page explains symbol resolution syntax, type marshaling across the game boundary, and build-time symbol validation.

## Names

- **Game functions:** Call any function listed in the game metadata directly (for example, `MR::getPlayerPos` or `GameDataFunction::setGameEventValue("Name", 3)`). When an overloaded function cannot be resolved from the argument types alone, qualify the exact signature in backticks—for example, `` `MR::isNear(const LiveActor *, const Vec3f &, f32)` `` instead of `MR::startAction(self, "Walk")`. Ambiguous calls fail compilation and list every matching overload.
- **Fields and methods on views:** Access members on a view using dot notation (`self.mVelocity`, `self.exeWander`, `self.getSensor("body")`). Inherited base-class members resolve automatically as in C++. Inside a `class` body or a member-function hook, you may omit `self.` when referencing members of the current class (for example, `kill` or `makeActorAppeared`).
- **Globals:** Reference static and global variables by their qualified name (such as `game.sInstance`).
- **Enums and constants:** Game enum values (`MarioStatus_Swim`, `ACTMES_SPIN_ATTACK`) and constant data (`Mario::kReactionDecay`) are directly readable by name. Compile-time `const` game data is read-only because the game's compiled code inlines constant values at each use site; to alter behavior that reads a constant, hook the calling function instead. Mutable runtime globals (`gIsLuigi`) and runtime tables (`set_table`) can be modified directly.
- **Game tables:** `set_table(name, steps..., value) -> bool` modifies a field or element inside a runtime game table for the active mod. Pass the table name as listed in `luma_numbers.json`, followed by string field names or integer array indices, and finally the typed replacement value. The table name and field names must be string literals rather than variables (`S0151`). Returns `true` if the write succeeded; original game bytes are restored automatically when the mod is unloaded. Use `table(name, steps...)` to read the current typed value (or `none` if unavailable).
- **Safe downcasting:** `as_class<T>(x)` casts `x` to a game class or mod-defined class `T`, returning `none` if the object is not an instance of `T`. Upcasts are implicit—a `Kuribo` is accepted wherever a `LiveActor` is expected.

```lumascript
on start {
    if set_table("Game/Player/MarioConst.cpp#gMarioConstDefault", "mJumpHeight", 0, 30.0) {
        if let h = table("Game/Player/MarioConst.cpp#gMarioConstDefault", "mJumpHeight", 0) {
            log "jump height {h}"
        }
    }
}

fn is_goomba(a: LiveActor) -> bool {
    return as_class<Kuribo>(a) != none
}
```

## Types across the boundary

| Game type | LumaScript equivalent |
|---|---|
| `bool`, integer, and floating-point types (`s32`, `u16`, `f32`, ...) | Matching LumaScript primitive type |
| `TVec3f`, `Vec3f`, `TVec2f`, `TPos3f`, `Mtx` (by value or `const &`) | `vec3`, `vec2`, `mat34` (copied across the call boundary) |
| Mutable `T &` or `T *` to a vector or matrix written by the game | `var` argument (for example, `MR::calcGravityVector(self, var g)`) |
| Returned `Vec3f *` or `const TVec3f &` (such as `MR::getPlayerPos`) | `vec3` value copied when the call returns |
| `const char *` | `text` |
| Output parameters (`s32 *`, `f32 *`) | `var` argument |
| Game class pointer or reference (`LiveActor *`, `const Kuribo &`) | Object view; optional (`LiveActor?`) when the game may return null |
| Raw buffers, function pointers, `void *`, or other unmanaged pointers | Not callable from LumaScript (compile error naming the parameter); wrap in C within the same mod |

## Checks

The kernel loader binds all game symbol imports by name atomically when the mod loads (either all symbols resolve or the mod does not load). At compile time, LumaLink checks every referenced symbol against the game metadata for all Nebula versions matched by `luma.json`'s `nebula` range. Referencing a symbol missing from any targeted version fails compilation and names the affected version—unless marked `optional MR::foo`, which produces an optional handle that evaluates to `none` on versions without that symbol.

## Further reading

* [LumaScript reference](index.md)
