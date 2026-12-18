---
title: Standard modules
shortTitle: Standard modules
intro: Built-in modules and helper functions available automatically in every LumaScript file without `use`.
contentType: reference
---

## About standard modules

The following modules and functions are always in scope in every LumaScript module without an explicit `use` declaration:

- **`json`**: `encode`, `decode<T>`, and `Value` (with `.text`, `.int`, `.list`, and `.map` accessors).
- **`math` functions**: `min`, `max`, `abs`, `clamp`, `lerp`, `sqrt`, `sin`, `cos`, `atan2`, `dot`, `cross`, `length`, and `normal`.
- **Utilities**: `hash32(text)` for 32-bit string hashing, and `low_bits<T>(n)` to truncate an integer to the low bits of integer type `T`.

All other APIs come from SDK services (`use svc.*`) or library mods (`use kit.*`, `use <mod-id>.*`).

## Further reading

* [LumaScript reference](index.md)
