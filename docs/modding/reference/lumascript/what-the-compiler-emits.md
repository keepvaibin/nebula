---
title: What the compiler emits
shortTitle: What the compiler emits
intro: High-level summary of the C source files, runtime library, and integration points generated from LumaScript.
contentType: reference
---

## About the compiler output

This page summarizes the C code and runtime artifacts LumaLink generates from LumaScript source files. For the full technical specification, see [The compiled form](compiled-form.md).

- **Generated C units:** One C file per LumaScript module (annotated with `#line` directives mapping back to `.lum` lines), one generated `imports.c` containing the `LumaImport` table built from every referenced game symbol and its metadata signature, and the mod's `luma_mod` descriptor with `start` and `stop` entry points.
- **Static runtime library:** Linked statically into the mod binary to provide copy-on-write containers, `text`, `bytes`, the per-frame scratch arena, generation-checked handles, tasks, and script error reporting. The runtime is freestanding (no C standard library dependency) and uses identical source across all platforms.
- **Threading model:** Generated code runs exclusively on the game thread unless explicitly documented otherwise by an SDK service.

| Component | Compiler and runtime contract |
|---|---|
| Kernel / `luma.h` | Structured script error reporting to the on-screen mod log with file and line (`LumaCore.report(mod, file, line, code, text)` or a `mods` service call); class destructor notifications via `LUMA_TELL`; support for mods with zero game imports. |
| Game metadata | Function overloads, `const` qualifiers, derivable class list, virtual methods and their overrides (B3), enum values, game struct layouts, and versioned constant data symbols. |
| `time` service | Per-frame start event, pause-aware game time, and load/pause state queries. |
| `mods` service | Access to mod options and option-change notifications. |
| `K.derive` | Auxiliary field storage attached to derived actor instances and class-scoped virtual overrides. |
| `luma.json` | Standard `source/` layout (`main.lum`) and single-source-of-truth option declarations validated by the compiler. |
| Validator | Enforces the same option-name, content-name, and permission checks at `.luma` installation time that the compiler enforces at build time. |

## Further reading

* [LumaScript reference](index.md)
