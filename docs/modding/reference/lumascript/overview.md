---
title: LumaScript overview
shortTitle: LumaScript overview
intro: Core design principles and runtime guarantees of LumaScript.
contentType: reference
---

## About LumaScript

LumaScript is a compiled scripting language for Nebula mods, designed for mod authors who do not write C++. LumaLink compiles LumaScript into readable C and invokes the platform compiler to produce native machine code inside your mod's shared library. Nebula itself embeds no LumaScript runtime or interpreter.

LumaScript follows five core design principles:

1. **Native compilation.** Every language construct maps deterministically to straightforward C code. There is no interpreter, no bytecode VM, no runtime reflection, and no JIT code generation.
2. **Safe by construction.** LumaScript has no raw pointers, no manual memory management, and no use-after-free reads on destroyed game objects. Runtime faults that cannot be caught at compile time—such as out-of-bounds indexing, dereferencing an expired handle, dividing by zero, or integer overflow—trigger a contained script error that logs the mod, source file, and line number while allowing the game to continue normally.
3. **No garbage collector.** Values use value semantics, owned containers are freed deterministically when their last owner goes out of scope, and transient strings use a per-frame scratch arena. There are no GC pauses.
4. **Direct game symbol access.** Every function, field, class, enum, and global declared in the game metadata is directly in scope by name. The compiler validates every reference against the target metadata and automatically generates the mod's import table from the symbols you use.
5. **One canonical way.** When LumaKit already provides a higher-level helper, the core language does not introduce a duplicate mechanism.

## Further reading

* [LumaScript reference](index.md)
