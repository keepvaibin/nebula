---
title: Writing code in C
shortTitle: Write code in C
intro: Add C or C++ source files to a mod, exchange data between C and LumaScript, and hook game functions through the LumaCore C API.
contentType: how-tos
---

## About C in a mod

While most mods are written in LumaScript, you can mix C or C++ files into any mod—or author a mod entirely in C. Use C or C++ when integrating an existing native library, porting an existing native mod, or working directly with low-level function hooks.

LumaLink compiles your C, C++, and LumaScript sources into a single native shared library for every target platform declared in `luma.json`. No code is interpreted at runtime.

You can also create a C-only mod with no `.lum` files by declaring your entry point with `LUMA_MOD` from `luma.h`. For details, see [Writing a mod in C alone](#writing-a-mod-in-c-alone) and [About LumaScript](../concepts/lumascript.md).

## Prerequisites

* LumaLink and an installed copy of Nebula. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md).
* A mod folder with a `code` entry in `luma.json`. For more information, see [Creating a mod](creating-a-mod.md).

> [!NOTE]
> You do not need to install a local C/C++ toolchain. LumaLink bundles cross-compilers for every supported target platform.

## Adding C files

Place `.c`, `.cpp`, and `.h` files inside your mod's `source/` directory alongside your `.lum` files:

```text
double-bits/
  luma.json
  source/
    main.lum
    bits.c
    bits.h
```

`lumalink build` compiles every `.c` and `.cpp` file under `source/` recursively. Include project headers using paths relative to `source/`.

## Calling C from LumaScript

1. Declare the C function in a header file (for example, `source/bits.h`):

   ```c
   #include <stdbool.h>

   bool bits_on(void);
   ```

1. Import the header in LumaScript with `use c` and declare the matching `extern c fn`:

   ```lumascript
   use c "bits.h"

   extern c fn bits_on() -> bool

   on start {
       if not bits_on() {
           log "double-bits: the game has no addStockedStarPiece to hook"
       }
   }
   ```

The LumaScript signature must match the C declaration exactly. The following types can cross the FFI boundary:

| LumaScript | C |
|---|---|
| `i8`–`i64`, `u8`–`u64` | `int8_t`–`int64_t`, `uint8_t`–`uint64_t` |
| `f32`, `f64` | `float`, `double` |
| `bool` | `bool` |
| `vec2`, `vec3`, `vec4`, `quat` | `lm_vec2`, `lm_vec3`, `lm_vec4`, `lm_quat` (`float x, y`, plus `z`, `w`) |
| `mat34` | `lm_mat34` (`float m[3][4]`) |
| `color` | `lm_color` (`float r, g, b, a`) |
| `c struct` | Generated C `struct` with the same name |
| `ref<C>` | `lumart_ref` handle (`lm_ref_get_C(r)` returns the object pointer, or `NULL` if destroyed) |
| `text`, `bytes` | Pointer + length pair, valid only for the duration of the call |
| `list<T>` (`T` any type above except `text` and `bytes`) | Element pointer + count (`const int32_t* xs, uint64_t n`), valid only for the duration of the call |

Return values support any type in the table except `text`, `bytes`, and `list<T>`. Maps, sets, and lists of strings or nested lists cannot cross the FFI boundary and fail compilation with `S0800`.

### Passing mutable arguments (`var`)

A `var` parameter of a primitive, vector, `bool`, `c struct`, or `ref` type crosses into C as a mutable pointer:

<!-- sample file: source/grow.c -->
```c
#include "lm_exports.h"

void grow(int32_t* n, lm_vec3* at) {
    *n += 1;
    at->y += 100.0f;
}
```

```lumascript
extern c fn grow(var n: i32, var at: vec3)     // void grow(int32_t* n, lm_vec3* at);

on start {
    var n = 4
    var at = vec3()
    grow(var n, var at)                         // your C changes n and at
}
```

In an `export c fn`, a `var` parameter writes back through the C pointer. If C passes a null pointer, the function body does not execute and returns zero.

### Sharing structs (`c struct`)

Prefix a LumaScript struct with `c struct` to emit a C-layout struct definition into `lm_exports.h`. Its fields can use any FFI-compatible type except `text` and `bytes`:

```lumascript
c struct Spot { at: vec3, radius: f32, lit: bool }
```

Generated C declaration in `lm_exports.h`:

```c
typedef struct Spot {
    lm_vec3 at;
    float radius;
    bool lit;
} Spot;
```

## Calling LumaScript from C

Expose a LumaScript function to your mod's C code with `export c fn`:

```lumascript
var times: i32 = 2

export c fn bits_times() -> i32 {
    return times
}
```

LumaLink generates `lm_exports.h` containing all exported functions, `c struct` definitions, FFI typedefs, and `ref` accessor helpers. Include it from your C or C++ files:

```c
#include "lm_exports.h"

int n = bits_times();
```

> [!NOTE]
> Exported functions are private to your mod's own C/C++ translation units. Neither the game nor other mods can call them.

## Using the game from C

Two headers expose the Nebula runtime to C code:

* `luma.h` (provided by Nebula): Core API for function lookup, hooks, field access, services, memory allocation, and logging.
* `lumart.h` (provided by LumaLink): Exposes `luma_rt_core` (the `LumaCore` function table) and `luma_rt_self` (your mod handle).

```c
#include "luma.h"
#include "lumart.h"

luma_rt_core->log(luma_rt_self, "double-bits: on");
```

Allocate heap memory with `luma_rt_core->alloc(luma_rt_self, size, align)` so usage is tracked on the **Mods** page and automatically reclaimed when the mod stops. Release memory earlier with `luma_rt_core->free`.

### Services

Each runtime service provides its own header (such as `luma_audio.h` for audio). Request a service table by name and semantic version:

```c
#include "luma_audio.h"

void bits_ding(void) {
    const LumaAudioService* audio = (const LumaAudioService*)luma_rt_core->service(
        luma_rt_self, LUMA_AUDIO_NAME, LUMA_AUDIO_MAJOR, LUMA_AUDIO_MINOR);
    LumaHandle voice;
    if (audio != 0) {
        audio->play(luma_rt_self, "Ding", 0, 0, 0, &voice);
    }
}
```

`service` returns `NULL` if the game does not provide that service version or if the player denied the required permission. For more information, see [Services](../concepts/services.md).

## Hooking a game function

A hook intercepts calls to a native game function. The following example multiplies every Star Bit Mario collects by the multiplier returned from LumaScript:

```c
#include "luma.h"
#include "lumart.h"
#include "lm_exports.h"
#include "bits.h"

/* Runs before the game adds star bits, and multiplies how many. */
static int32_t more_bits(LumaCall* call, void* user) {
    (void)user;
    int* count = (int*)call->args[1];
    *count *= bits_times();
    return 0; /* 0: run the original game function next with the new count */
}

bool bits_on(void) {
    const LumaFunction* add = luma_rt_core->function("GameDataFunction::addStockedStarPiece", "void(int)");
    return add != 0 && luma_rt_core->hook(luma_rt_self, add, LUMA_BEFORE, more_bits, 0) == 0;
}
```

1. Call `function(name, signature)` to resolve the target game function by symbol name and C++ signature. It returns `NULL` if the symbol does not exist.
1. Call `hook(mod, function, kind, callback, user)` to install your hook. `user` is forwarded to every invocation.
1. Inspect or modify the `LumaCall` struct inside your callback:
   * `call->args[0]` points to the receiver object (`this`), or `NULL` for static/free functions.
   * `call->args[1]` and subsequent entries point to each argument (allowing in-place mutation; reference parameters point directly to the referenced object).
   * `call->result` points to the return value slot.

Hook kinds:

| Kind | Behavior |
|---|---|
| `LUMA_BEFORE` | Runs before the target function. Return `0` to continue normally, or non-zero to skip the original call (write `call->result` before skipping). |
| `LUMA_AFTER` | Runs after the target function and can inspect or modify `call->result`. |
| `LUMA_WRAP` | Surrounds the target function. Call `luma_rt_core->proceed(call)` where the original call should execute. |
| `LUMA_REPLACE` | Replaces the target function entirely. Only one mod can replace a given function. |

Return codes from `hook`:

| Code | Meaning |
|---|---|
| `0` | Hook installed successfully |
| `-1` | Rejected (constructors/destructors accept `LUMA_BEFORE` and `LUMA_AFTER` only; functions whose return type has no default value cannot be skipped) |
| `-2` | Another enabled mod already holds a `LUMA_REPLACE` hook on this function |
| `-3` | Called off the game thread (install hooks inside `on start` or another game-thread callback) |

Remove a hook early with `luma_rt_core->unhook` using the same parameters. Nebula automatically removes all remaining hooks when your mod stops.

> [!WARNING]
> Hooks execute on whichever thread invokes the hooked function. Call `luma_rt_core->game_thread()` (returns `1` on the game thread) before touching thread-affine state.

To browse available function names and exact signatures, inspect the game description. For more information, see [The game description](../concepts/the-game-description.md).

> [!TIP]
> If your mod is primarily LumaScript, prefer `before`, `after`, and `wrap` blocks directly in LumaScript for concise, statically checked hooks. Use C hooks when your logic already lives in C.

## Writing a mod in C alone

You do not need any `.lum` files to build a native mod. Declare the mod entry point with `LUMA_MOD(imports, start, stop)` from `luma.h`:

* `imports`: Static array declaring required functions, fields, hooks, and services. Nebula resolves all imports before invoking `start`; any missing symbol prevents the mod from loading and is reported on the **Mods** page.
* `start`: Initialization callback invoked when the mod loads. Return `0` on success, or non-zero to abort startup.
* `stop`: Optional teardown callback invoked when the mod unloads (pass `0` if unused).

Complete C-only example that doubles collected Star Bits:

```c
#include <luma.h>

/* Runs before the game adds star bits, and doubles how many. */
static int32_t more_bits(LumaCall* call, void* user) {
    (void)user;
    int* count = (int*)call->args[1];
    *count *= 2;
    return 0;
}

static int32_t start(const LumaCore* core, const LumaMod* mod) {
    core->log(mod, "double-bits: on");
    return 0;
}

static const LumaImport imports[] = {
    LUMA_HOOK_ON("GameDataFunction::addStockedStarPiece", "void(int)", LUMA_BEFORE, more_bits),
};

LUMA_MOD(imports, start, 0);
```

If your C-only mod has no static imports, use `LUMA_MOD_NO_IMPORTS(start, stop)`. For the full import macro reference, see [LumaCore C API](../reference/lumacore-c-api.md).

## Building and checking

```shell
lumalink build double-bits
lumalink check double-bits
```

`lumalink build` compiles all C, C++, and LumaScript files for every platform listed in `luma.json` and reports compiler diagnostics with exact file names and line numbers.

`lumalink check` validates your manifest, assets, and LumaScript game references. Because static checking cannot inspect dynamic string lookups passed to `luma_rt_core->function(...)` in C, always check for `NULL` at runtime as shown in the examples above.

## Troubleshooting

| Error | Resolution |
|---|---|
| `... has no code: no .lum, .c or .cpp file in source/` | Place at least one `.lum`, `.c`, or `.cpp` file in `source/`. |
| Compiler error with filename and line | Fix the reported C/C++ syntax or type error. |
| Unsupported FFI type (`S0800`) | Use only supported boundary types from [Calling C from LumaScript](#calling-c-from-lumascript). |

If C code crashes at runtime, Nebula's fault guard isolates the failure, disables the mod, and records the fault location on the **Mods** page and in the mod log. For more information, see [When a mod fails](../concepts/when-a-mod-fails.md).

## Further reading

* [About LumaScript](../concepts/lumascript.md)
* [The game description](../concepts/the-game-description.md)
* [Services](../concepts/services.md)
