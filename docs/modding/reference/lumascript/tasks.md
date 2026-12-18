---
title: Tasks
shortTitle: Tasks
intro: Writing cooperative tasks that suspend across frames, await events, and return asynchronous values.
contentType: reference
---

## About tasks

A task is a cooperative routine that executes across multiple frames, suspending on frame delays, timers, boolean conditions, child tasks, or asynchronous service requests.

```lumascript
task blink(h: ref<LiveActor>) {
    for i in 0..6 {
        if not holds("stage") { stop }    // after a wait, the stage may be gone
        if let a = h.get() { MR::hideModel(a) } else { stop }
        wait 5 frames
        if not holds("stage") { stop }
        if let a = h.get() { MR::showModel(a) } else { stop }
        wait 5 frames
    }
}
...
start blink(ref(self))            // runs from the next frame; returns a task handle
```

- **Execution and `wait` forms:** Tasks run on the game thread at the start of each frame (immediately after `on frame`) until they reach a `wait`, execute `stop`, or return. Supported wait forms are:
  - `wait N frames` — suspends for `N` game frames.
  - `wait N seconds` — suspends for `N` seconds of game time (paused while the game is paused).
  - `wait until <condition>` — polls the condition once per frame until true.
  - `wait <task>` — suspends until another task finishes.
  - `wait event` — suspends until a service event fires.
  - `wait <pending>` — expression that awaits an asynchronous result (for example, `let data = wait fs.read("best.bin")` or `let i = wait screen.choose(...)`).
- **Compilation model:** The compiler lowers each task into a state struct (storing locals that live across suspension points and a step index) plus a step function that advances to the next `wait`. Tasks require no engine-level scheduler: the mod runtime steps active tasks from the mod's `time` frame callback, keeping zero call stack between frames.
- **Lifetime rule:** Locals that remain live across a `wait` cannot hold game object views; the compiler reports an error on the offending line. Store `ref<C>` handles instead.
- **Cancellation:** Call `stop` inside a task to terminate it, or call `t.stop()` on its handle from outside. A task does not automatically stop when a `ref<C>` parameter expires—check `.get()` explicitly after each `wait`, as shown above.

### A task with a result

A task declared with a return type (`task f(params) -> T { ... }`) produces an asynchronous value. Every `return v` is type-checked against `T`, and any control-flow path that reaches the end without returning triggers `S0101` (`MISSING_RETURN`), matching regular functions.

- Calling `f(args)` directly starts the task and returns a `pending<T>` handle, whereas `start f(args)` returns a `task` handle.
- `wait p` yields the returned `T` once the task completes.
- `p.stop()` cancels the task, running any active `defer` blocks during cleanup. If a waiting task executes `wait p` on a task that terminated without producing a value (canceled via `p.stop()`, exited via `stop`, failed with a script error, or already awaited), the waiting task stops as well and runs its cleanup blocks—`wait p` never fabricates a zero value of `T`.
- Exporting a `pub task f(...) -> T` from a library mod exposes the handle across the mod boundary (`pub task` in the library interface), and `wait` copies the result into the caller's memory.
- Dropping a `pending<T>` without awaiting it emits a compiler warning.

Calling a void task `f(args)` returns `pending<>`: `wait p` resumes when the task completes normally, and stops the waiter if the task was canceled or failed. Dropping a `pending<>` emits no warning, and `start f(args)` continues to return a `task` handle. Library mods can export void `pub task` definitions the same way (emitting `pending<>` in `lumi1`).

## Further reading

* [LumaScript reference](index.md)
