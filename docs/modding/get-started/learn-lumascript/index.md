---
title: Learn LumaScript
shortTitle: Learn LumaScript
intro: Eight short chapters that take you from your first line of LumaScript to a photo mode with its own automated test.
contentType: landing
---

## About this course

This course teaches LumaScript by building small mods you can play right away. Each chapter takes 15 to 30 minutes. You don't need to know another programming language, but if you do, the table at the end of this page shows how LumaScript says the same things.

Every chapter has the same parts:

1. **What you make.** The mod you build in the chapter, in a few lines.
1. **How it works.** One picture of the idea the chapter is about.
1. **The script.** A complete mod, from 10 to 60 lines, that builds as it is.
1. **Try it.** How to play it in the game, and what to change while it runs.
1. **Challenge.** A small change for you to make, with a solution you can open.
1. **Watch out.** The mistakes people make most often at this point, with the message LumaLink shows and the fix.

## Before you start

* Install LumaLink. For more information, see [Installing LumaLink](../installing-lumalink.md).
* Install Nebula 2.0.0 with Nebula Setup, so you can play your mods. LumaLink builds and checks mods without it.
* Use any text editor. Visual Studio Code with the LumaScript extension colours the code and shows mistakes as you type. For more information, see [Setting up an editor](../../how-tos/setting-up-an-editor.md).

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

```lumascript
use kit.hud                             // a LumaKit module: ready-made parts of a mod

var jumps = 0                           // var changes; let never does

on stage ready {                        // runs when a stage is ready to play
    hud.popup("Hello", "Jumps so far: {jumps}")
}

hook before Mario::tryJump() {          // runs each time the game is about to make Mario jump
    jumps += 1
}
```

* A mod reacts to the game. `on` runs code when something happens: the game starts, a stage is ready, a frame begins. `hook` runs code when the game calls one of its own functions.
* Names of the game are in scope as they are: `Mario::tryJump`, `MR::addStarPiece`, `Kuribo`. LumaLink checks each one against the game when it builds.
* A value that might be missing has a `?` in its type, and you check it before you use it. LumaLink refuses to build a mod that skips the check.
* LumaLink compiles your script to native code. Nothing is interpreted while the game runs.

## If you know another language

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
