/* lt-membomb: a mod that allocates without end (loader contract 5, LUMA_MEMORY_MOST). 64 MiB blocks until alloc gives
   null: it stops at 512 MiB held (8 blocks), said once in the game's log, and the game goes on. One block given back
   makes room for one again; another past the most is refused again without a second line. */
#include "lt.h"

#define BLOCK (64ull * 1024ull * 1024ull)

static void* blocks[64];

LT_START({
    int count = 0;
    while (count < 64) {
        unsigned char* p = (unsigned char*)core->alloc(mod, BLOCK, 16);
        if (p == 0) break;
        p[0] = 1;
        p[BLOCK - 1] = 2;
        blocks[count++] = p;
    }
    lt_fact("blocks", count);
    int again = 0;
    if (count > 0) {
        core->free(mod, blocks[count - 1]);
        blocks[count - 1] = core->alloc(mod, BLOCK, 16);
        again = blocks[count - 1] != 0;
    }
    lt_fact("again", again);
    lt_fact("full_null", core->alloc(mod, 1, 1) == 0);
    core->free(mod, blocks[0]);
    void* small = core->alloc(mod, 4096, 64);
    lt_fact("room_after_free", small != 0);
})
LUMA_MOD_NO_IMPORTS(start, 0);
