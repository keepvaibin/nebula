---
title: Hooks
shortTitle: Hooks
intro: Intercepting game functions with `before`, `after`, `wrap`, and `replace` hooks in LumaScript.
contentType: reference
---

## About hooks

Hooks let you execute LumaScript code before, after, around, or in place of any game function.

```lumascript
var frozen = false

hook before MarioActor::control() {
    if frozen { skip }                    // a void function: skip it
}

hook after MR::getStarPieceNum() -> n {  // the result, named
    result = n * 2                        // changes what the caller receives
}

wrap MR::addStarPiece(num) {             // the arguments, named; may be written
    num *= 2
    proceed()                           // the next wrap, then the game's own code
}

replace Kuribo::exeWander() {          // one mod only (a second is refused at load, naming both mods)
    self.mVelocity = vec3()
}

hook before `MR::isNear(const LiveActor *, const Vec3f &, f32)`(actor, at, dist) -> bool {
    if dist < 0.0 { skip false }          // a non-void function: skip needs the result (else a compile error)
}
```

- **`self`:** Inside member-function hooks, `self` is a view of the `this` receiver object.
- **Hook kinds:**
  - `before`: runs prior to the target function and may abort execution with `skip`. For non-void functions, `skip <value>` is required so callers always receive a return value.
  - `after`: runs after the target function and may reassign `result` to modify the returned value.
  - `wrap`: surrounds the call and may invoke `proceed()` zero or one times along each control-flow path. Calling `proceed()` more than once is a compile error, and any path in a non-void `wrap` that does not call `proceed()` must assign `result`.
  - `replace`: substitutes the function body completely without calling `proceed()`. Only one mod may `replace` a given function; a conflicting second `replace` fails at load time and identifies both mods.
- **Class-scoped hooks:** A hook declared inside a `class` body applies only to instances of that class (the compiler inserts an `is_a` check automatically).
- **Constructors and destructors:** Supported via `hook after Kuribo::Kuribo(name)` and `hook before Kuribo::~Kuribo`. Per kernel rules, constructors and destructors support only `before` and `after` hooks.
- **Virtual override hooks:** `hook ... every override of LiveActor::control` attaches to the base virtual method and every override listed in the game metadata.
- **Execution order:** Hooks within a single mod run in source declaration order; across multiple mods, hooks run in the player's mod load order.
- **Error recovery:** A runtime script error aborts only the current hook invocation: a `before` hook falls through without skipping, an unproceeded `wrap` calls `proceed()`, an `after` hook keeps the original return value, and a `replace` hook falls back to the original game implementation.

## Further reading

* [LumaScript reference](index.md)
