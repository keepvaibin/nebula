#include <stdint.h>

/* Counts a jump made at `frame`, and gives the number of jumps so far. */
int32_t stats_jump(int32_t frame);

/* The fewest frames between two jumps so far, or 0 before the second jump. */
int32_t stats_best_gap(void);
