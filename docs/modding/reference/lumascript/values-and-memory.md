---
title: Values, views and memory
shortTitle: Values, views and memory
intro: How LumaScript manages game object views, safe handles, copy-on-write containers, scratch memory, and module state.
contentType: reference
---

## About values, views and memory

LumaScript provides deterministic memory management without a garbage collector or raw pointers. This page explains how object views, handles, owned values, scratch allocations, and module-level state behave at compile time and runtime.

## Views of game objects

A value of a game class type (such as `MarioActor`, `Kuribo`, or `LiveActor`) is a **view**: it provides direct access to the live object's fields and methods, but is valid only for the duration of the enclosing hook body or statement that obtained it.

The compiler rejects any attempt to store a view beyond that lifetime—including module-level `var` bindings, struct fields, containers, closures, or task locals preserved across a `wait`—and reports the offending line. To retain a game object across frames or callbacks, capture a handle with `let h = ref(self)`.

## Handles

A `ref<C>` handle tracks a live game object and automatically becomes empty once the object is destroyed. Calling `.get()` returns either a live view or `none`:

```lumascript
var target: ref<Kuribo>? = none
...
if let k = target?.get() { k.mVelocity = vec3() }   // nothing when it is gone
```

Force-unwrapping a handle (`target!.get()`) triggers a script error if the object has been destroyed. The runtime tracks object destruction by hooking class destructors (`LUMA_TELL` on `NameObj::~NameObj` and derived destructors). There is no global object list maintained by the game and zero overhead when a mod holds no active handles.

## Values and containers

All LumaScript types use value semantics: assignments and function arguments behave as independent copies. Containers (`list`, `map`, `set`), `text`, and `bytes` share their backing storage via reference-counted copy-on-write until a copy is mutated, making copies inexpensive without exposing aliasing. Storage is freed immediately when the final reference goes out of scope. Because containers store values rather than mutable references to other containers, reference cycles cannot form, eliminating both leaks and GC pauses.

## Scratch

Temporary strings created solely for a single game call (such as `const char *` arguments or log lines) are allocated in a per-frame scratch arena that the runtime resets at the end of every frame. This allocation strategy is transparent to scripts and avoids per-call heap allocations.

## Module state

Top-level `var` and `let` declarations persist for the entire lifetime of the mod, from `on start` until the mod is stopped. Top-level `let` bindings must be initialized with a constant expression or assigned during `on start`.

## Further reading

* [LumaScript reference](index.md)
