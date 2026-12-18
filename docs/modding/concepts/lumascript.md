---
title: About LumaScript
shortTitle: LumaScript
intro: LumaScript is the scripting language for Nebula mods. It validates game symbols at build time and compiles to native machine code.
contentType: concepts
---

## About LumaScript

LumaScript is a compiled language designed specifically for Nebula mods. You write LumaScript in `.lum` files under your mod's `source/` directory.

During a build, LumaLink translates your `.lum` files to C and invokes the platform compiler to produce native machine code inside your mod's library. Nebula does not embed a LumaScript interpreter, so mod code runs natively with zero interpretation overhead.

```lumascript
use kit.hud

var jumps: i64 = 0

hook before Mario::tryJump() {
    jumps += 1
    log "jump {jumps}"
}
```

## Accessing game symbols by name

Every game function, field, class, enum, and global—such as `MR::getPlayerPos` or `Kuribo::exeWander`—is directly in scope without manual imports.

When you build, LumaLink validates every symbol you reference against the game description file and generates your mod's import table automatically. Misspelled symbols or mismatched signatures fail at compile time instead of crashing in-game.

For more information, see [About the game description](the-game-description.md).

## Memory safety and error handling

LumaScript removes raw pointers and manual memory management while keeping predictable frame timing:

* **Safe object handles:** A handle to a game object evaluates to `none` as soon as that object is destroyed, preventing use-after-free reads.
* **Deterministic memory lifetime:** LumaScript has no garbage collector. Values are owned and freed when their owner ends, and temporary values are reclaimed at the end of each frame, avoiding GC pauses.
* **Contained script errors:** Runtime mistakes—such as out-of-bounds indexing, dereferencing an empty handle, integer overflow, or division by zero—trigger a script error. Nebula logs your mod ID, file, and line number, then resumes normal game execution.

> [!WARNING]
> Calling a native game function executes engine code directly. Nebula guards against calls whose required scene objects do not exist—returning an empty value and logging `Call.NotNow`—but a fault inside the engine's native code still terminates the game. For more information, see [When a mod fails](when-a-mod-fails.md).

## Core language features

* **Hooks:** Run code before, after, around, or in place of a game function with `hook before`, `hook after`, `hook wrap`, and `hook replace`.
* **Events:** Respond to lifecycle and runtime events such as startup, per-frame ticks, shutdown, or asynchronous service replies with `on start`, `on frame`, and `on stop`.
* **Tasks:** Write multi-frame coroutines that suspend for durations, frame counts, conditions, or async replies using `task`, `wait`, `frames`, and `seconds`.
* **Classes:** Subclass game classes and override virtual functions to create new object types.
* **States:** Define frame-by-frame object behavior using state machines.
* **Services:** Import Nebula host APIs with `use svc.NAME`, such as `use svc.net.local` or `use svc.save`.
* **Modules:** Split your mod across multiple source files, and import LumaKit modules with `use kit.NAME`.

## Interoperating with C and C++

You can combine LumaScript with C or C++ in the same mod. Call C functions from LumaScript using `use c "FILE.h"`, and expose LumaScript functions to C with `export c fn`. For more information, see [Writing code in C](../how-tos/writing-code-in-c.md).

## Further reading

* [LumaScript reference](../reference/lumascript/index.md)
* [Example programs](../reference/lumascript/example-programs.md)
* [Quickstart for Nebula mods](../get-started/quickstart.md)
