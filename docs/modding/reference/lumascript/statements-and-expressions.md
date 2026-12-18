---
title: Statements and expressions
shortTitle: Statements and expressions
intro: Variable bindings, control flow, pattern matching, `guard`, `defer`, and expression semantics in LumaScript.
contentType: reference
---

## About statements and expressions

This page covers variable declarations, control flow statements, pattern matching, and expression rules in LumaScript.

```lumascript
let speed = 12.0                 // a constant local
var count = 0                    // a variable local
count += 1
if count > 3 { log "many" } else if count == 0 { log "none" }
while count < 10 { count += 1 }
for i in 0..10 { }               // ranges
for item in items { }            // lists, sets: the values; maps: (key, value) pairs
for (i, item) in items.indexed { }
match shape {
    Shape.Circle(r) => area = 3.14159 * r * r
    Shape.Box { w, h } => area = w * h
    else => area = 0.0
}
defer log "left"                 // runs when the block ends, however it ends
return value
```

- **Exhaustive `match`:** Every `match` must handle all variants of the matched type or include an `else` arm. Missing cases fail compilation and name the uncovered variant.
- **Early-exit `guard`:** In `guard <condition or let> else { ... }`, the `else` block must exit the enclosing function, task, or loop via `return`, `stop`, `break`, or `continue`. Any bindings introduced by `guard let` remain in scope after the `guard` statement. Compound conditions such as `guard let a = x, let b = y, a > 0 else` evaluate left to right.
- **Conditional expressions:** Both `if` and `match` can be used as expressions when every branch yields a compatible value (for example, `let s = if big { 2.0 } else { 1.0 }`).

## Further reading

* [LumaScript reference](index.md)
