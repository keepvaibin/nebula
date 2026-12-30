---
title: Learn LumaScript
shortTitle: Learn LumaScript
intro: Eight hands-on chapters that take you from your first line of LumaScript to a complete photo mode mod with automated tests.
contentType: landing
---

## About this course

This course teaches LumaScript by building small, playable mods from scratch—no wall-to-wall theory before you see something happen in-game. Each chapter takes 15 to 30 minutes and builds on the last.

You do not need prior programming experience to start. If you already know Python, JavaScript, C#, Rust, or C++, use the interactive comparison table below to map familiar concepts straight to LumaScript.

Every chapter follows the same hands-on rhythm:

1. **What you will build:** A quick preview of the playable mod you are making.
2. **How it works:** A visual mental model of the core concept.
3. **Build it step by step:** Assemble the mod piece by piece, understanding every line.
4. **Try it in Nebula:** Run it live with hot reload and watch edits take effect while playing.
5. **Quick check & challenge:** Test your intuition with an interactive check, then stretch the mod with a guided coding challenge (complete with hints and a solution).
6. **Watch out:** Real compiler errors you are likely to hit—and how to fix them fast.

## Before you start

* **Install LumaLink.** See [Installing LumaLink](../installing-lumalink.md).
* **Install Nebula 2.1.0 or newer** via Nebula Setup so you can run and hot-reload your mods in-game. (`lumalink build` and `lumalink check` work even without Nebula installed.)
* **Set up your editor.** Any text editor works, and Visual Studio Code with the LumaScript extension adds syntax highlighting and live diagnostics as you type. See [Setting up an editor](../../how-tos/setting-up-an-editor.md).

## Chapters

| Article | What you learn |
|---|---|
| [Hello, Observatory](01-hello-observatory.md) | |
| [Values and safety](02-values-and-safety.md) | |
| [Events and time](03-events-and-time.md) | |
| [Services and the HUD](04-services-and-hud.md) | |
| [Tasks and waiting](05-tasks-and-waiting.md) | |
| [Data that lasts](06-data-and-reloads.md) | |
| [Hooks and your own objects](07-hooks-and-actors.md) | |
| [Final project: photo mode](08-final-project.md) | |

## LumaScript in 60 seconds

Here is a complete jump-counting mod in twelve lines:

```lumascript
use kit.hud                             // import LumaKit's HUD helpers

var jumps = 0                           // var is mutable; let is immutable

on stage ready {                        // runs whenever a stage finishes loading
    hud.popup("Hello", "Jumps so far: {jumps}")
}

hook before Mario::tryJump() {          // runs right before Mario jumps
    jumps += 1
}
```

Four things make LumaScript feel different from general-purpose languages:

* **Event-driven by default:** You rarely write a `main` loop. `on` handlers react to game lifecycle moments, and `hook` attaches directly to game functions.
* **Game symbols are built in:** Functions and classes like `Mario::tryJump`, `MR::addStarPiece`, and `Kuribo` are directly in scope and verified against the game at compile time.
* **No null crashes:** Values that might be absent carry `?` in their type (like `vec3?`). LumaLink refuses to compile until you handle the `none` case.
* **100% native speed:** LumaLink compiles your script to C and native machine code. Nothing is interpreted at runtime.

## If you know another language

Pick a language you already know to compare syntax side by side:

| LumaScript | Python | JavaScript | C# | Rust | C++ |
|---|---|---|---|---|---|
| `let n = 3` | `n = 3` | `const n = 3` | `var n = 3;` | `let n = 3;` | `const auto n = 3;` |
| `var n = 3` | `n = 3` | `let n = 3` | `var n = 3;` | `let mut n = 3;` | `auto n = 3;` |
| `var p: vec3? = none` | `p = None` | `let p = null` | `Vector3? p = null;` | `let mut p: Option<Vec3> = None;` | `std::optional<Vec3> p;` |
| `if let v = p { }` | `if p is not None:` | `if (p != null) { }` | `if (p is Vector3 v) { }` | `if let Some(v) = p { }` | `if (p) { auto v = *p; }` |
| `p ?? here` | `p if p is not None else here` | `p ?? here` | `p ?? here` | `p.unwrap_or(here)` | `p.value_or(here)` |
| `"{n} coins"` | `f"{n} coins"` | `` `${n} coins` `` | `$"{n} coins"` | `format!("{n} coins")` | `std::format("{} coins", n)` |
| `fn add(a: int, b: int) -> int { return a + b }` | `def add(a, b): return a + b` | `function add(a, b) { return a + b }` | `int Add(int a, int b) => a + b;` | `fn add(a: i32, b: i32) -> i32 { a + b }` | `int add(int a, int b) { return a + b; }` |
| `for i in 0..3 { }` | `for i in range(3):` | `for (let i = 0; i < 3; i++) { }` | `for (int i = 0; i < 3; i++) { }` | `for i in 0..3 { }` | `for (int i = 0; i < 3; i++) { }` |
| `list<int>`, `map<text, int>` | `list`, `dict` | `Array`, `Map` | `List<int>`, `Dictionary<string, int>` | `Vec<i32>`, `HashMap<String, i32>` | `std::vector<int>`, `std::map<std::string, int>` |
| `match x { A => 1, else => 0 }` | `match x: case A: ...` | `switch (x) { }` | `x switch { A => 1, _ => 0 }` | `match x { A => 1, _ => 0 }` | `switch (x) { }` |
| `wait 1 seconds` (in a task) | `await asyncio.sleep(1)` | `await new Promise(r => setTimeout(r, 1000))` | `await Task.Delay(1000);` | `sleep(Duration::from_secs(1)).await` | None built in |

## Further reading

* [LumaScript reference](../../reference/lumascript/index.md)
* [LumaKit reference](../../reference/lumakit/index.md)
* [Tutorials](../../tutorials/index.md)
