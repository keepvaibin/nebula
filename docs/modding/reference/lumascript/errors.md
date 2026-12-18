---
title: Errors
shortTitle: Errors
intro: Compile-time diagnostics reported by LumaLink and contained runtime script errors reported by Nebula.
contentType: reference
---

## About errors

LumaLink catches type, scope, and contract mistakes at build time. Conditions that can only be detected during gameplay—such as out-of-bounds access or expired handles—are reported by Nebula as runtime script errors in the mod log.

## When building

Every compile-time error reports the source file, line, column, actual construct, expected construct, and a diagnostic code (`S<number>`), localized in any of LumaLink's 14 supported languages. See [Build codes](build-codes.md) for the complete list of codes and messages. The compiler collects and reports all diagnostics in a pass rather than stopping at the first error.

## While the game runs

When a runtime script error occurs, Nebula handles it deterministically:

1. **Abort the current execution unit.** The failing statement and its enclosing hook, task step, or event handler terminate immediately. A `before` hook falls through to the original game function, an `after` hook preserves the game's return value, a `wrap` hook that has not yet called `proceed` invokes the original function, and a `replace` hook falls back to the original game result. An error during `on start` disables the mod.
2. **Log one diagnostic entry.** Nebula writes a single entry to the on-screen mod log and the game log containing the mod name, `file.lum:line`, and the failure reason (for example, `index 7 is outside a list of 5`, `the handle to Kuribo is empty`, `division by zero in a / b`, or `i32 overflow in a + b`).
3. **Deduplicate repeated messages.** Identical consecutive errors increment a repeat counter instead of flooding the log.
4. **Keep the mod running.** Because a script error never writes to unowned memory, it does not trigger a native fault. Native fault guards catch crashes in C code (custom C files, libraries, or generated C) and disable the offending mod. A native crash inside a game function called by a script terminates the game; see [When a mod fails](../../concepts/when-a-mod-fails.md).

Generated C files include `#line` directives so debuggers, crash reports, and profilers map back directly to `file.lum:line`.

## Further reading

* [LumaScript reference](index.md)
