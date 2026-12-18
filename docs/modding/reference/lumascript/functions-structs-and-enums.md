---
title: Functions, structs and enums
shortTitle: Functions, structs and enums
intro: Declaring functions, pass-by-reference parameters, structs with methods, and tagged enums in LumaScript.
contentType: reference
---

## About functions, structs and enums

This page shows how to declare functions, value structs with methods, and tagged enums in LumaScript.

## Functions

```lumascript
fn area(w: f32, h: f32) -> f32 { return w * h }
pub fn greet(name: text, times: int = 1) { for i in 0..times { log "hi {name}" } }
```

Parameters are passed by value (containers share backing storage via copy-on-write until mutated). Prefix a parameter with `var` to pass it by mutable reference so the function can modify the caller's variable: declare `fn grow(var l: list<int>)` and pass `var` explicitly at the call site (`grow(var mine)`).

## Structs and their functions

```lumascript
struct Ball {
    pos: vec3
    vel: vec3 = vec3()
    life: int = 120
    fn step(var self) { self.pos += self.vel; self.life -= 1 }
    fn dead(self) -> bool { return self.life <= 0 }
}
let b = Ball { pos: vec3() }
```

## Enums

```lumascript
enum Phase { Idle, Flying(speed: f32), Done }
```

## Further reading

* [LumaScript reference](index.md)
