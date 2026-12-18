---
title: Writing part of a mod in C
shortTitle: Part of a mod in C
intro: Track Mario's jump statistics in C and invoke a LumaScript callback whenever he sets a new record.
contentType: tutorials
example: jump-stats-in-c
---

## Introduction

In this tutorial, you will build a hybrid C and LumaScript mod that counts Mario's jumps and tracks his fastest pair of consecutive jumps. You will write the state tracking and gap calculation in C, while LumaScript hooks the game's jump function, counts elapsed frames, and writes to the mod log.

You will learn how to:

* Add `.h` and `.c` source files to a mod and import declarations with `use c`.
* Call C functions from LumaScript with `extern c fn`.
* Expose a LumaScript function to C with `export c fn` and `lm_exports.h`.
* Maintain persistent module state in C `static` variables.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink installed and available on your `PATH`. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md). LumaLink bundles its own C compiler toolchain, so you do not need to install a separate compiler.
* Completion of [Hiding the HUD](hide-the-hud.md) is recommended.

## Step 1: Create the mod project

Create the `jump-stats` mod folder:

```sh
lumalink new jump-stats --id jump-stats --name "Jump Stats" --summary "Counts Mario's jumps in C and logs his quickest pair of jumps." --author YOUR-NAME
```

Replace `YOUR-NAME` with your name or handle.

## Step 2: Declare the C interface

LumaLink compiles every `.c` and `.cpp` file in `source/` alongside your `.lum` files into the same mod library.

Create `jump-stats/source/stats.h` to declare the two C functions that LumaScript will call:

<!-- sample file: source/stats.h -->
```c
#include <stdint.h>

/* Counts a jump made at `frame`, and gives the number of jumps so far. */
int32_t stats_jump(int32_t frame);

/* The fewest frames between two jumps so far, or 0 before the second jump. */
int32_t stats_best_gap(void);
```

Using fixed-width types like `int32_t` ensures exact binary compatibility with LumaScript's `i32` across every target platform.

## Step 3: Implement the C tracking logic

Create `jump-stats/source/stats.c`:

<!-- sample file: source/stats.c -->
```c
#include "stats.h"
#include "lm_exports.h"

static int32_t jumps = 0;
static int32_t last_frame = -1;
static int32_t best_gap = 0;

int32_t stats_jump(int32_t frame) {
    if (last_frame >= 0) {
        int32_t gap = frame - last_frame;
        if (best_gap == 0 || gap < best_gap) {
            best_gap = gap;
            new_record(gap);
        }
    }
    last_frame = frame;
    jumps += 1;
    return jumps;
}

int32_t stats_best_gap(void) {
    return best_gap;
}
```

Here is how the C code connects back to LumaScript:

* The three `static` variables (`jumps`, `last_frame`, and `best_gap`) retain their values for as long as the mod remains loaded.
* `#include "lm_exports.h"` brings in a header that LumaLink generates automatically during builds. It contains a C prototype for every LumaScript function annotated with `export c fn`, allowing `stats_jump` to call `new_record(gap)` like a regular C function.

## Step 4: Connect C and LumaScript in `main.lum`

Create `jump-stats/source/main.lum`:

```lumascript
use c "stats.h"

extern c fn stats_jump(frame: i32) -> i32
extern c fn stats_best_gap() -> i32

var frames: i32 = 0

on frame {
    frames += 1
}

// The C code calls this when two jumps come closer together than ever before.
export c fn new_record(gap: i32) {
    log "new record: {gap} frames between jumps"
}

hook before Mario::tryJump() {
    let n = stats_jump(frames)
    log "jump {n}"
}

on stop {
    let best = stats_best_gap()
    if best > 0 {
        log "quickest pair of jumps: {best} frames apart"
    }
}
```

Here is what each piece does:

* `use c "stats.h"` loads the header so LumaLink can verify your `extern c fn` declarations against C types (`i32` matches `int32_t`). For the complete type mapping table, see [Writing code in C](../how-tos/writing-code-in-c.md).
* `export c fn new_record(gap: i32)` generates the C prototype in `lm_exports.h` and runs on the same mod thread when called from C, so it can safely log or call game APIs.
* `on frame` increments `frames` on every rendered frame to give `stats_jump` a monotonic frame timestamp.
* `hook before Mario::tryJump()` runs whenever Mario initiates a jump, calls into C via `stats_jump(frames)`, and logs the updated jump count.
* `on stop` reads the final record from C when the mod unloads or the game exits and logs a summary line.

## Step 5: Build and validate the mod

Compile both the C sources and LumaScript, then run the validator:

```sh
lumalink build jump-stats
lumalink check jump-stats
```

`lumalink build` cross-compiles your C code using LumaLink's bundled compiler for every platform configured in `luma.json`. Any C syntax or type error prints the exact filename and line number. Confirm that `lumalink check` ends with `Errors: 0`.

## Step 6: Run the automated test

The finished mod includes `tests/jumps`, which enters Good Egg Galaxy, performs two jumps, and passes when the mod log contains `jump 1`, `jump 2`, and a `new record` entry.

Copy the `tests/` folder from the finished mod into `jump-stats/`, then run:

```sh
lumalink test jump-stats
```

Confirm that `tests/jumps` reports `pass`.

## Step 7: Run and verify in Nebula

1. Launch Nebula directly with your mod enabled:

   ```sh
   lumalink run jump-stats
   ```

1. Enter any galaxy, jump a few times, and then perform two jumps as close together as possible.
1. Open the mod log (see [Reading the mod log](../how-tos/reading-the-mod-log.md)). Confirm that each jump logs `jump 1`, `jump 2`, and so on, and that setting a faster pair logs `new record: <N> frames between jumps`.

## Troubleshooting

* **`call to undeclared function`**: Your C file calls a LumaScript function without a visible prototype. Confirm that the function is marked `export c fn` in `.lum`, the name matches exactly, and the `.c` file includes `#include "lm_exports.h"`.
* **`conflicting types for 'stats_jump'`**: Your `extern c fn` signature in `main.lum` disagrees with `stats.h` (for example, `i64` versus `int32_t`). Update the declaration so both sides use the same bit width and signedness.

## Quick check

Where does `lm_exports.h` come from when you `#include "lm_exports.h"` in `source/stats.c`?

- **A.** You must create and maintain `source/lm_exports.h` manually for every exported function.
- **B.** LumaLink generates `lm_exports.h` automatically at build time with C prototypes for every `export c fn` in your LumaScript files.
- **C.** It is downloaded from the Nebula SDK during `lumalink new`.

<details><summary>Check your answer</summary>

**Answer: B.** LumaLink generates `lm_exports.h` automatically during `lumalink build` so C code can call any `export c fn` LumaScript function with compiler-checked signatures.

</details>

### Try it yourself

Add a third C function `int32_t stats_total_jumps(void)` to `stats.h` and `stats.c`, declare it with `extern c fn stats_total_jumps() -> i32` in `main.lum`, and log the total jump count inside `on stop`.

## Next steps

* [Sharing code between mods](sharing-code.md)
* [Writing code in C](../how-tos/writing-code-in-c.md)
* [C and C++ in the same mod](../reference/lumascript/c-and-cpp.md)
