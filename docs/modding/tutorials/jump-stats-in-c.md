---
title: Writing part of a mod in C
shortTitle: Part of a mod in C
intro: Count Mario's jumps in C, and have the C code call back into LumaScript when he sets a record.
contentType: tutorials
example: jump-stats-in-c
---

## Introduction

In this tutorial, you make a mod that counts Mario's jumps and finds his quickest pair of jumps. The counting is written in C, and the rest is LumaScript: the hook on the game's jump, the frame count and the log lines.

You learn how to:

* Add C files to a mod and read their declarations with `use c`.
* Call a C function from LumaScript with `extern c fn`.
* Call a LumaScript function from C with `export c fn`.
* Keep state in C between calls.

## Prerequisites

* Nebula, installed with Nebula Setup.
* LumaLink. For more information, see [Installing LumaLink](../get-started/installing-lumalink.md). LumaLink comes with the C compiler it needs, so you don't install one.
* We recommend that you complete [Hiding the HUD](hide-the-hud.md) first.

## Creating the mod

```sh
lumalink new jump-stats --id jump-stats --name "Jump Stats" --summary "Counts Mario's jumps in C and logs his quickest pair of jumps." --author YOUR-NAME
```

## Writing the C code

Your C files go in the mod's `source` folder, beside the `.lum` files. LumaLink compiles every `.c` and `.cpp` file there into the same library as your LumaScript.

Create `jump-stats/source/stats.h`. It declares the two functions that LumaScript calls:

<!-- sample file: source/stats.h -->
```c
#include <stdint.h>

/* Counts a jump made at `frame`, and gives the number of jumps so far. */
int32_t stats_jump(int32_t frame);

/* The fewest frames between two jumps so far, or 0 before the second jump. */
int32_t stats_best_gap(void);
```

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

* The three `static` variables keep their values between calls for as long as the mod runs.
* `new_record` is a LumaScript function. LumaLink writes `lm_exports.h` when it builds the mod, with a C declaration for every LumaScript function marked `export c fn`, so your C can call it like any C function.

## Writing the LumaScript code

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

* `use c "stats.h"` reads the header, and each `extern c fn` line declares one of its functions for LumaScript. The two must agree: an `int32_t` in C is an `i32` in LumaScript. For every type that crosses, see [Writing code in C](../how-tos/writing-code-in-c.md).
* `export c fn new_record` is the function the C code calls. It runs on the same thread as the rest of your mod, so it can log and call the game.
* `on frame` counts frames, so the C code can measure the time between jumps.
* `hook before Mario::tryJump()` runs each time the game starts one of Mario's jumps, as in the [Quickstart](../get-started/quickstart.md).
* `on stop` runs when the mod stops, for example when the player turns it off or quits. It writes the best gap to the mod log one last time.

## Building and checking the mod

```sh
lumalink build jump-stats
lumalink check jump-stats
```

`build` compiles your C with LumaLink's own compiler for every platform the game runs on. A mistake in your C shows as the compiler's error, with the file and line. The last line of the `check` output is `Errors: 0`.

## Testing the mod

The finished mod includes one test, `tests/jumps`. It enters Good Egg Galaxy, jumps twice, and passes when the mod log has `jump 1`, `jump 2` and a `new record` line.

To run the test, copy the `tests` folder from the finished mod into `jump-stats`, then run:

```sh
lumalink test jump-stats
```

## Playing the mod

1. Run the mod:

   ```sh
   lumalink run jump-stats
   ```

1. Enter any galaxy and jump a few times. Then jump twice as fast as you can.
1. Open the mod log. For more information, see [Reading the mod log](../how-tos/reading-the-mod-log.md). Each jump has its line, and each new record has a `new record` line.

## Troubleshooting

* **`call to undeclared function`**: the C calls a function that no header declares. Check the name against your `export c fn`, and that the C file includes `lm_exports.h`.
* **`conflicting types for 'stats_jump'`**: an `extern c fn` line and the header disagree on a type, such as `i64` against `int32_t`. LumaLink declares each `extern c fn` for the C compiler too, so the compiler names the function that differs.

## Next steps

* [Sharing code between mods](sharing-code.md)
* [Writing code in C](../how-tos/writing-code-in-c.md)
* [C and C++ in the same mod](../reference/lumascript/c-and-cpp.md)
