---
title: Closures
shortTitle: Closures
intro: First-class function values, by-value captures, and object-handle restrictions in LumaScript.
contentType: reference
---

## About closures

A closure is an anonymous function treated as a value. Closures are commonly passed to SDK services and LumaKit APIs as event handlers or asynchronous callbacks.

The expression `fn(x: int) -> int { return x + step }` creates a closure that captures referenced outer variables by value at creation time, so it never holds dangling references to stack locals. Closures can be stored and invoked later, but they cannot capture a live view of a game object—capture a `ref<C>` handle instead.

## Further reading

* [LumaScript reference](index.md)
