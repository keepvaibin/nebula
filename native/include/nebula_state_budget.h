/* How much memory all save states together may take (svc.state). A state copies the stage's memory, 30 to 60 MB in a
   large stage, and a device that lends memory it has not got (Android) ends the game later instead of refusing at once,
   so the limit is set before: a share of the device's memory, smaller on a phone or tablet. */
#ifndef NEBULA_STATE_BUDGET_H
#define NEBULA_STATE_BUDGET_H

#include <stdint.h>

/* `memory`: the device's physical memory in bytes, 0 when unknown; `handheld`: a phone or tablet. */
static inline uint64_t nebula_state_budget(uint64_t memory, int handheld) {
    const uint64_t mib = (uint64_t)1 << 20;
    if (memory == 0) {
        return 256 * mib;
    }
    const uint64_t share = memory / (handheld != 0 ? 16u : 8u);
    return share < 128 * mib ? 128 * mib : share;
}

/* Whether a state of `size` bytes may be held beside `held` bytes of other states. `budget` 0: no limit. */
static inline int nebula_state_fits(uint64_t budget, uint64_t held, uint64_t size) {
    return budget == 0 || (held <= budget && size <= budget - held);
}

#endif
