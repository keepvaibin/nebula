/* 7202-star-bits-motion (LIVE/12; F4 d382f974b7, E2E P1-10 0216ad6a2e). star-motion: the Star Bits of a live
   EggStarGalaxy 1 as they run. Its after hook on StarPiece::spin notes each piece (up to PIECES_MOST) and its spin a step
   (mSpinSpeed); its before hook on StarPiece::emitGettableEffect notes the world step a piece's sparkle starts (its step
   handler keeps the step: a frame may run several, as a hidden test run's do).
   At MR::getRandom(0, 7202), facts:
     "pieces"           pieces seen spinning;
     "spin_slow_milli"  the slowest spin, in thousandths of a degree a step (the console's is 15000);
     "spin_fast_milli"  the fastest;
     "spin_kinds"       distinct spins among them;
     "sparkles"         sparkles started;
     "sparkle_pieces"   pieces that sparkled;
     "most_together"    the most sparkles started on one step;
     "most_together_pct" that, in hundredths of the pieces that sparkled (F4's bound: 8 of 32, 25);
     "period_kinds"     distinct sparkle periods (mSparklePeriod) among the pieces, as the game holds them;
     "gap_kinds"        distinct gaps, in steps, between one piece's sparkles (not judged: a piece off the camera is
                        clipped and does not run, so its count waits and its gaps vary in any field).
   -DCASE=2, star-lockstep (planted; 7203-star-bits-lockstep-seen): before every spin each piece is given the console's
   phase (sparkle period 90, start 0, spin 15 degrees a step; its count started again at the first), as before F4 (a
   piece that appears again is given its own phase again by the game, so once is not enough): the same facts must
   show the pieces sparkling together at one period and spinning at the console's speed, or 7202 could pass a field that
   strobes. */
#include "../loader/lt.h"
#include <luma_time.h>

#ifndef CASE
#define CASE 1
#endif

#define PIECES_MOST 512
#define GAPS_MOST 64

static const LumaTimeService* tm;
static int32_t spin_at;
static int32_t period_at;
static int32_t start_at;
static int32_t step_at;

static void* pieces[PIECES_MOST];
static float spins[PIECES_MOST];
static int32_t periods_of[PIECES_MOST];
static uint64_t last_sparkle[PIECES_MOST];
static unsigned char sparkled[PIECES_MOST];
static int32_t piece_count;
static int32_t sparkles;
static uint64_t step_now;
static uint64_t step_seen;
static int32_t together_now;
static int32_t most_together;
static int32_t gaps[GAPS_MOST];
static int32_t gap_count;

static void stepped(void* user, const LumaTimeNow* now) {
    (void)user;
    step_now = now->step;
}

static int32_t piece_of(void* piece, int add) {
    for (int32_t i = 0; i < piece_count; i++) {
        if (pieces[i] == piece) return i;
    }
    if (!add || piece_count == PIECES_MOST) return -1;
    pieces[piece_count] = piece;
    return piece_count++;
}

#if CASE == 2
static int32_t lockstep(LumaCall* call, void* user) {
    (void)user;
    char* const piece = (char*)call->args[0];
    if (piece_of(piece, 0) < 0) *(int32_t*)(piece + step_at) = -1;
    *(int32_t*)(piece + period_at) = 90;
    *(int32_t*)(piece + start_at) = 0;
    *(float*)(piece + spin_at) = 15.0f;
    return 0;
}
#endif

static int32_t spun(LumaCall* call, void* user) {
    (void)user;
    char* const piece = (char*)call->args[0];
    const int32_t i = piece_of(piece, 1);
    if (i >= 0) {
        spins[i] = *(const float*)(piece + spin_at);
        periods_of[i] = *(const int32_t*)(piece + period_at);
    }
    return 0;
}

static int32_t sparkle(LumaCall* call, void* user) {
    (void)user;
    const int32_t i = piece_of(call->args[0], 1);
    const uint64_t step = step_now;
    sparkles++;
    if (step != step_seen) {
        step_seen = step;
        together_now = 0;
    }
    if (++together_now > most_together) most_together = together_now;
    if (i < 0) return 0;
    if (sparkled[i]) {
        const int32_t gap = (int32_t)(step - last_sparkle[i]);
        int known = 0;
        for (int32_t g = 0; g < gap_count; g++) known = known || gaps[g] == gap;
        if (!known && gap_count < GAPS_MOST) gaps[gap_count++] = gap;
    }
    sparkled[i] = 1;
    last_sparkle[i] = step;
    return 0;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 7202) return 0;
    lt_fact("pieces", piece_count);
    int32_t slow = 0x7fffffff;
    int32_t fast = 0;
    int32_t kinds = 0;
    int32_t period_kinds = 0;
    int32_t sparkle_pieces = 0;
    for (int32_t i = 0; i < piece_count; i++) {
        const int32_t milli = (int32_t)(spins[i] * 1000.0f + 0.5f);
        if (milli < slow) slow = milli;
        if (milli > fast) fast = milli;
        int seen = 0;
        for (int32_t j = 0; j < i && !seen; j++) seen = spins[j] == spins[i];
        kinds += !seen;
        int period_seen = 0;
        for (int32_t j = 0; j < i && !period_seen; j++) period_seen = periods_of[j] == periods_of[i];
        period_kinds += !period_seen;
        sparkle_pieces += sparkled[i];
    }
    lt_fact("spin_slow_milli", piece_count > 0 ? slow : 0);
    lt_fact("spin_fast_milli", fast);
    lt_fact("spin_kinds", kinds);
    lt_fact("sparkles", sparkles);
    lt_fact("sparkle_pieces", sparkle_pieces);
    lt_fact("most_together", most_together);
    lt_fact("most_together_pct", sparkle_pieces > 0 ? most_together * 100 / sparkle_pieces : 100);
    lt_fact("period_kinds", period_kinds);
    lt_fact("gap_kinds", gap_count);
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(tm, LUMA_TIME_NAME, "1.0"),
    LUMA_FIELD(spin_at, "StarPiece.mSpinSpeed", "f32"),
    LUMA_FIELD(period_at, "StarPiece.mSparklePeriod", "s32"),
    LUMA_FIELD(start_at, "StarPiece.mSparkleStart", "s32"),
    LUMA_FIELD(step_at, "StarPiece.mGettableEffectStep", "s32"),
#if CASE == 2
    LUMA_HOOK_ON("StarPiece::spin", "void()", LUMA_BEFORE, lockstep),
#endif
    LUMA_HOOK_ON("StarPiece::spin", "void()", LUMA_AFTER, spun),
    LUMA_HOOK_ON("StarPiece::emitGettableEffect", "void(f32)", LUMA_BEFORE, sparkle),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({ lt_fact("on_step", tm->on_step(lt_mod, stepped, 0)); })
LUMA_MOD(imports, start, 0);
