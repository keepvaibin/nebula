---
title: When a mod fails
shortTitle: When a mod fails
intro: When mod code triggers a runtime fault, Nebula's fault guard isolates the failure, disables the affected mod, and keeps the game running.
contentType: concepts
---

## About the fault guard

Nebula executes every mod entry point inside a fault guard—including hooks, lifecycle callbacks (`on start` and `on stop`), service event handlers, timers, and overridden methods on mod-defined classes. When no code mods are enabled, the guard is completely inactive.

If mod code triggers any of the following hardware faults, the guard aborts that call, disables the responsible mod, and returns control to the game as if the call had not run:

* **Access violation:** Reading from or writing to unowned memory.
* **Illegal instruction:** Executing an invalid CPU instruction.
* **Integer arithmetic fault:** Integer division by zero or signed integer division overflow.

## Faults across mod boundaries

Mods frequently call across boundaries: gameplay mods invoke functions exported by library mods, and library mods invoke callbacks provided by caller mods. When a fault occurs in a different mod than the one whose guarded entry point was entered, Nebula walks the dependency chain to attribute the fault:

1. Start at the mod whose code faulted.
1. While the immediate caller depends on that mod (listed in `needs`, directly or transitively through another library), move attribution to the caller.
1. Disable the mod where the walk stops.

Because a consumer mod explicitly declares a dependency on a library, faults triggered while calling into that library disable the consumer mod while keeping the library active. For example, if mod A calls library L1, L1 calls library L2, and L2 faults, Nebula disables mod A and keeps both L1 and L2 running.

Conversely, libraries do not depend on their callers. When a library invokes a callback belonging to another mod, the call crosses a mod boundary (`LumaCore.call_mod` in C, or any cross-mod function-value call in LumaScript). If that callback faults, Nebula disables only the callback's owner, returns without effect, and lets the library continue serving other mods on the same frame.

The log records three details for every guarded fault: the disabled mod, the faulting mod, and the faulting offset (for example, `guard-lib.dll+0x1a2b`).

### Interrupted calls (`cut` handlers)

Any intermediate mod that was active on the call stack between the faulting instruction and the guarded entry point—and remains enabled—had its execution cut short. Nebula notifies each interrupted mod once after the fault via its `cut` handler (`LumaModInfo.cut` in C, or `on mods.cut(c)` in LumaScript), passing the interrupted function, the calling mod, the disabled mod, and the faulting mod.

Use this callback to restore invariants left partially updated. If an interrupted mod does not register a `cut` handler, it stays enabled and Nebula logs a warning that its state may be incomplete.

Nebula's own runtime maintains no unclean state across a cut: no kernel code runs between a guarded entry point and mod code, and the guard restores per-call metadata (active mod, nesting depth, and startup/shutdown flags) automatically.

### Detecting faulty libraries

The guard tracks how many times faults inside a given mod cause another mod to be disabled. If a library faults while serving two different caller mods, Nebula logs that the defect likely resides in the library itself. The **Mods** page surfaces this warning and offers to disable the library or re-enable the affected caller mods.

In automated tests, inspect the `guard.under.ID` fact for `count`, `first`, and `second`.

## Behavior after a guarded fault

Once faulted, the disabled mod remains inactive for the rest of the session; none of its code—including `on stop`—runs again until the game restarts. On the next frame, Nebula unloads the mod along with any mods that depend on it.

Nebula completes the aborted call cleanly:

| Entry point | Recovery behavior |
| --- | --- |
| `hook before` | Does not skip the original game function. |
| `hook wrap`, `hook replace`, or class override | Calls the original game function if the mod had not already called it. |
| `on start` | Cancels mod startup. |
| Service event handler | Cancels the event callback. |

Nebula writes the mod name, fault location, fault type, and address to both the game log and the mod log, and displays a localized notice to the player. For more information, see [Reading the mod log](../how-tos/reading-the-mod-log.md).

> [!WARNING]
> Mutations performed before the faulting instruction remain in memory. For example, if a hook crashes after modifying half of an object's fields, those partial writes persist.

## When the game terminates instead

The guard resumes the game only when engine state is guaranteed intact. Nebula lets the game terminate—and attributes the crash to the active mod in the crash report—in four scenarios:

* **Stack overflow.**
* **Fault outside guarded mod code:** The crash occurred in engine, host, or OS code, or outside a guarded entry point. The crash report still identifies the mod and call site that invoked the crashing code.
* **Nested fault:** A second fault occurred while handling the first fault.
* **Re-entrant game call:** The mod called into the game, and the game called back into the mod; unwinding would skip partially executed engine code.

## The next start after a crash

When Nebula restarts after a crash with mods enabled, it inspects the crash record and applies recovery rules automatically:

* **Single mod blamed:** Nebula disables only that mod for the session while keeping other mods enabled. On the **Mods** page, players can choose **Keep it off**, **Turn it on again**, or **Remove**. Unless kept off, the mod re-enables on the following launch.
* **Repeated startup crash:** If a mod crashes the game during startup (before the first frame of the first scene) on two consecutive launches, Nebula keeps it disabled until the player manually re-enables it. Gameplay crashes never count toward this threshold.
* **No mod blamed, code mods active:** Nebula disables all code mods for the launch while keeping content-only mods enabled.
* **No mod blamed, no code mods active:** Nebula disables all mods for the launch and explains why on the **Mods** page.

> [!NOTE]
> In dev mode, the mod you are actively developing remains enabled after a crash. For more information, see [Reloading a mod while playing](../how-tos/reloading-a-mod-while-playing.md).

In automated tests, read the `crash.shown.ID` fact (`twice`, `enabled`, `text`, `focus`) and `crash.answer.ID` (`off`, `on`, `remove`, or `closed`). To test post-crash recovery, end a test with `"ends": "crash"` and chain a follow-up test from it. For more information, see [Test files](../reference/test-files.md).

## Measuring per-frame execution time

The fault guard also profiles how long each mod's code executes per frame. Open a mod's detail screen on the **Mods** page to view its average and peak frame times over the last 120 frames. In automated tests, the `kernel.guard_time` fact reports the same two measurements.

## Further reading

* [Reading the mod log](../how-tos/reading-the-mod-log.md)
* [How Nebula loads mods](how-nebula-loads-mods.md)
