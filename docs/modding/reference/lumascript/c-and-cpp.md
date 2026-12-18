---
title: C and C++ in the same mod
shortTitle: C and C++ in the same mod
intro: Interoperating between LumaScript and C or C++ source files within the same mod.
contentType: reference
---

## About C and C++ in the same mod

A single mod can combine LumaScript with C and C++ source files. This page explains how to import C functions into LumaScript, export LumaScript functions to C, share struct layouts, and pass values safely across the boundary.

```lumascript
use c "fastmath.h"                         // declarations from the mod's source/ C or C++ files
extern c fn fast_noise(x: f32, y: f32) -> f32
var balls: list<vec3> = []
export c fn ball_count() -> i32 { return balls.len() as i32 }

c struct Spot { at: vec3, radius: f32, lit: bool }   // C's layout, under its own name, in lm_exports.h
extern c fn spot_glow(s: Spot, from: vec3) -> color
```

The matching C header and implementation in the mod's `source/` folder:

<!-- sample file: source/fastmath.h -->
```c
#include "lm_exports.h"   /* Spot, lm_vec3, lm_color, ball_count */

float fast_noise(float x, float y);
lm_color spot_glow(Spot s, lm_vec3 from);
```

<!-- sample file: source/fastmath.c -->
```c
#include "fastmath.h"

/* Noise from 0 to 1 at (x, y): a hash of the whole cell, with no table and no maths library. */
float fast_noise(float x, float y) {
    unsigned int h = (unsigned int)(int)x * 374761393u + (unsigned int)(int)y * 668265263u;
    h = (h ^ (h >> 13)) * 1274126177u;
    return (float)(h ^ (h >> 16)) / 4294967296.0f;
}

/* The spot's light, seen from `from`: none when the spot is off or `from` is outside it. */
lm_color spot_glow(Spot s, lm_vec3 from) {
    float dx = s.at.x - from.x, dy = s.at.y - from.y, dz = s.at.z - from.z;
    int inside = dx * dx + dy * dy + dz * dz < s.radius * s.radius;
    lm_color c = {1.0f, 0.9f, 0.5f, s.lit && inside ? 1.0f : 0.0f};
    return c;
}
```

- **Supported boundary types:**
  - **By value:** Integers, floats, `bool`, `vec2`, `vec3`, `vec4`, `quat`, `mat34`, and `color` (mapped to `lm_vec3` and sibling types in `lumart.h`); `c struct` types composed of these fields (emitted with their declared name in `lm_exports.h`); and `ref<C>` handles (passed as `lumart_ref`, which C code may store and dereference on the game thread with `lm_ref_get_C(r)`, returning `NULL` after object destruction). Return values may be any by-value type.
  - **Slices (pointer + length):** `text`, `bytes`, and `list<T>` (where `T` is a by-value type) pass across the boundary as `(pointer, length)` for the duration of the call (for example, `const int32_t *, uint64_t`, or `const bool *` for `list<bool>`). When C calls an `export c fn`, LumaScript copies the slice into an owned value.
  - **Unsupported types:** `map`, `set`, and nested lists (such as `list<text>` or `list<list<T>>`) cannot cross the C boundary and produce compile error `S0800`.
- **Mutable `var` parameters:** A `var` parameter of any by-value type maps to a C pointer (`int32_t *`, `lm_vec3 *`, `bool *`). Calling an `extern c fn` with `f(var n)` lets C mutate the script variable; calling an `export c fn` from C mutates the caller's C variable, and passing `NULL` skips execution and returns the zero value for the return type.
- **SDK access and isolation:** C and C++ files in the mod link against the same `luma.h` SDK and can install hooks or access game symbols directly. Native faults inside C/C++ code are caught by Nebula's mod fault guard.

## Further reading

* [LumaScript reference](index.md)
