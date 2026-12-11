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
