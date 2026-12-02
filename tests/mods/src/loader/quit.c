/* lt-quit: a mod whose stop says it ran. Its stop runs when the game ends (N-2020: before, a stop ran only at a reload or
   a take-out, so a mod could not write what it kept in memory at the end). */
#include "lt.h"

static void stop(void) {
    lt_say("stop ran at the game's end");
}

LT_START((void)0)

LUMA_MOD_NO_IMPORTS(start, stop);
