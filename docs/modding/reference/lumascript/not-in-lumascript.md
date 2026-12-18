---
title: Not in LumaScript
shortTitle: Not in LumaScript
intro: Language features intentionally omitted from LumaScript 1 and how to handle those use cases.
contentType: reference
---

## About features LumaScript does not have

LumaScript 1 intentionally omits the following features to keep compilation predictable and safe:

- **User-defined generics**
- **Struct inheritance** (inheritance is supported only via `class X : GameClass` for derivable game classes)
- **Operator overloading**
- **Direct multithreading** (SDK services that perform background work manage worker threads internally and deliver results as game-thread events)
- **`unsafe` blocks** (write low-level code in C or C++ within the same mod instead; see [C and C++ in the same mod](c-and-cpp.md))
- **Macros**

Any of these features can be added in a future language revision without changing the semantics of existing valid LumaScript 1 programs.

---

## Further reading

* [LumaScript reference](index.md)
