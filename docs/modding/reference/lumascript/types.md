---
title: Types
shortTitle: Types
intro: Built-in value types, containers, handles, type inference, conversions, and operators in LumaScript.
contentType: reference
---

## About types

LumaScript is statically typed. The table below lists every built-in and composite type along with its compiled C representation.

| Type | Description | C representation |
|---|---|---|
| `bool` | Boolean value (`true` or `false`) | `uint8_t` (`0` or `1`) |
| `i8`, `i16`, `i32`, `i64`, `u8`, `u16`, `u32`, `u64` | Signed and unsigned integers (`int` is an alias for `i32`) | Matching fixed-width C integer type |
| `f32`, `f64` | Floating-point numbers (`float` is an alias for `f32`, matching game floats) | `float`, `double` |
| `vec2`, `vec3`, `vec4`, `quat` | `f32` vector and quaternion components (`x`, `y`, `z`, `w`); `vec3` matches the game's `TVec3f`/`Vec3f` layout | Struct of `float` |
| `mat34` | 3x4 affine transformation matrix matching the game's `TPos3f`/`Mtx` | `float[3][4]` |
| `color` | RGBA color with `f32` channels in `0..1`, constructed from `#RRGGBB` or `#RRGGBBAA` | Struct of four `float` |
| `text` | Immutable UTF-8 string (`len` returns byte length; `chars` iterates Unicode code points) | Runtime handle |
| `bytes` | Owned byte buffer | Runtime handle |
| `list<T>`, `map<K, V>`, `set<T>` | Owned value containers (`K` must be an integer, `text`, `bool`, or a dataless enum) | Runtime handles |
| `T?` | Optional value holding either `T` or `none` | Tagged struct |
| `(A, B, ...)` | Tuple accessed by positional index (`.0`, `.1`) or destructuring (`let (a, b) = pair`) | C struct |
| `struct S { ... }` | User-defined value type with named fields | C struct |
| `enum E { A, B(int), C { x: f32 } }` | Tagged union whose variants may carry positional or named payloads | Tagged union |
| `fn(A, B) -> R` | Function pointer or capturing closure | Function pointer plus owned environment |
| `task` | Handle to a running task returned by `start f()`; call `t.stop()` to cancel it | Runtime handle |
| `pending<T>`, `pending<>` | Handle to an asynchronous result from a task or service; await with `wait p` or cancel with `p.stop()` | Runtime handle |
| `ref<C>` | Generation-checked handle to a game object of class `C` (or a mod-defined subclass); becomes empty when the object is destroyed | Generation-checked handle |
| Game classes `C` | Non-storable view of a live game object, valid only within the current statement or hook | Non-storable pointer |
| Game enums and value structs | Types imported from the game metadata | Matching native game ABI layout |

- **Type inference:** Local variables infer their types from initializers (`let x = 3` infers `int`; `let v = vec3()` infers `vec3`). Function parameters and return types must always be annotated explicitly. Integer literals adapt to the expected integer type if the value fits in range; otherwise compilation fails with an error naming both the target type and literal value.
- **Explicit conversions:** Convert values explicitly using `as` (for example, `x as f32` or `n as u8`). Converting an out-of-range integer raises a runtime script error; use `low_bits<u8>(n)` when you intentionally want truncating wraparound. There are no implicit conversions between integers and floats or across bit widths (except literal adaptation).
- **Equality and ordering:** `==` and `!=` work on all types except functions, object views, and service handles (use `same(a, b)` to compare identity on views or handles). Ordering operators (`<`, `<=`, `>`, `>=`) work on numeric types and `text`.
- **Operators:**
  - Arithmetic: `+`, `-`, `*`, `/`, `%` (integer overflow and division by zero trigger script errors; floating-point arithmetic follows IEEE 754).
  - Color math: `color * f32` and `color + color` operate per channel and clamp each channel to `0..1`.
  - Logical: `and`, `or`, `not`.
  - Bitwise (integers): `&`, `|`, `^`, `<<`, `>>`.
  - Vectors: `vec * float`, `vec + vec`, plus functions `dot`, `cross`, `length`, and `normal`.
  - Optionals and ranges: optional chaining `x?.y` (evaluates to `none` when `x` is `none`), null coalescing `x ?? y` (evaluates to `y` when `x` is `none`), half-open range `a..b`, and inclusive range `a..=b`.

## Further reading

* [LumaScript reference](index.md)
