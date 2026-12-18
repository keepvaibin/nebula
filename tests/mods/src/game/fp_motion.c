/* 7204-first-person-motion, 7205-first-person-cut-seen, 7206-first-person-21x9, 7207-first-person-32x9 (LIVE/13; F1,
   F2, E2E P1-11). fp-motion: first person entered and left on a live EggStarGalaxy 1. The eye (MR::getCamPos) is read at
   every world step (time, on_step: a frame may run several, as a hidden test run's do) from MR::startSubjectiveCamera (a
   harness step) through the way in, and from
   MR::endSubjectiveCamera(2) (the player's own way out, eased; 0 and 1 are the forced cuts) through the way out.
   At MR::getRandom(0, 7204), for each way ("in", "out"):
     "<way>_steps"       steps the eye moved more than 0.2% of the way's length, of the 40 read;
     "<way>_most_pct10"  the largest one-step move, in tenths of a percent of the way's length (a cosine ease over 20
                         steps: about 78);
     "<way>_first_pct10" the first move, the same (the ease's: about 6);
     "<way>_last_pct10"  the last move, the same;
   and, read 30 steps into first person, "fovy_milli" (MR::getRenderFovy, the drawn picture's vertical view),
   "aspect_milli" (MR::getScreenAspect) and "hfov_milli" (its horizontal view, 2 atan(tan(fovy / 2) aspect)), each in
   thousandths (of a degree; E2E P1-11: the view keeps 16:9's height up to about 25.9:9, then 100 degrees across).
   -DCASE=2, fp-cut (planted; 7205-first-person-cut-seen): its after hook on CameraDirector::startSubjectiveCamera puts the
   way in at its last frame (mSubjectiveFrame 19): the eye jumps into his head at once, an uneased cut, which the same
   facts must show. */
#include "../loader/lt.h"
#include <luma_time.h>

#ifndef CASE
#define CASE 1
#endif

#define FRAMES_MOST 40
#define PI 3.14159265358979f

static const LumaTimeService* tm;
static const LumaFunction* cam_pos;
static const LumaFunction* render_fovy;
static const LumaFunction* screen_aspect;
#if CASE == 2
static int32_t frame_at;
#endif

typedef struct Way {
    float at[FRAMES_MOST][3];
    int32_t count;
} Way;

static Way ways[2];
static float seen_fovy;
static float seen_aspect;
static int32_t recording = -1; /* 0 the way in, 1 the way out */

static float root(float x) {
    if (x <= 0.0f) return 0.0f;
    float r = x > 1.0f ? x : 1.0f;
    for (int i = 0; i < 40; i++) r = 0.5f * (r + x / r);
    return r;
}

static float sine(float x) {
    float term = x, sum = x;
    for (int n = 1; n < 10; n++) {
        term *= -x * x / (float)((2 * n) * (2 * n + 1));
        sum += term;
    }
    return sum;
}

static float tangent(float x) {
    return sine(x) / sine(PI / 2.0f - x);
}

static float arctan(float y) {
    int halvings = 0;
    while (y > 0.2f && halvings < 8) { /* atan(y) = 2 atan(y / (1 + sqrt(1 + y^2))) */
        y = y / (1.0f + root(1.0f + y * y));
        halvings++;
    }
    float term = y, sum = y;
    for (int n = 1; n < 12; n++) {
        term *= -y * y;
        sum += term / (float)(2 * n + 1);
    }
    return sum * (float)(1 << halvings);
}

static void stepped(void* user, const LumaTimeNow* now) {
    (void)user;
    (void)now;
    if (recording < 0) return;
    Way* way = &ways[recording];
    if (way->count == FRAMES_MOST) return;
    float pos[3] = {0.0f, 0.0f, 0.0f};
    void* none[] = {0};
    cam_pos->invoke(none, pos);
    way->at[way->count][0] = pos[0];
    way->at[way->count][1] = pos[1];
    way->at[way->count][2] = pos[2];
    way->count++;
    if (recording == 0 && way->count == 30) {
        render_fovy->invoke(none, &seen_fovy);
        screen_aspect->invoke(none, &seen_aspect);
    }
}

static int32_t started(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    recording = 0;
    return 0;
}

static int32_t ended(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) == 2) recording = 1;
    return 0;
}

#if CASE == 2
static int32_t cut(LumaCall* call, void* user) {
    (void)user;
    *(int32_t*)((char*)call->args[0] + frame_at) = 19;
    return 0;
}
#endif

static void key_of(char* key, const char* a, const char* b) {
    char* at = lt_put(key, a);
    at = lt_put(at, b);
    *at = 0;
}

static void report(const char* name, const Way* way) {
    float moves[FRAMES_MOST];
    float length = 0.0f;
    int32_t steps = 0;
    for (int32_t i = 1; i < way->count; i++) {
        const float dx = way->at[i][0] - way->at[i - 1][0];
        const float dy = way->at[i][1] - way->at[i - 1][1];
        const float dz = way->at[i][2] - way->at[i - 1][2];
        moves[i - 1] = root(dx * dx + dy * dy + dz * dz);
        length += moves[i - 1];
    }
    /* the moves that are the way's (more than 0.2% of it); a head's idle sway is not */
    for (int32_t i = 0; i + 1 < way->count; i++) {
        if (moves[i] > length * 0.002f) moves[steps++] = moves[i];
    }
    float most = 0.0f;
    for (int32_t i = 0; i < steps; i++) most = moves[i] > most ? moves[i] : most;
    char key[32];
    key_of(key, name, "_steps");
    lt_fact(key, steps);
    key_of(key, name, "_most_pct10");
    lt_fact(key, length > 0.0f ? (long long)(most * 1000.0f / length + 0.5f) : -1);
    key_of(key, name, "_first_pct10");
    lt_fact(key, steps > 0 ? (long long)(moves[0] * 1000.0f / length + 0.5f) : -1);
    key_of(key, name, "_last_pct10");
    lt_fact(key, steps > 0 ? (long long)(moves[steps - 1] * 1000.0f / length + 0.5f) : -1);
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 7204) return 0;
    recording = -1;
    report("in", &ways[0]);
    report("out", &ways[1]);
    const float fovy = seen_fovy, aspect = seen_aspect;
    const float half = fovy * PI / 360.0f;
    const float hfov = 2.0f * arctan(tangent(half) * aspect) * 180.0f / PI;
    lt_fact("fovy_milli", (long long)(fovy * 1000.0f + 0.5f));
    lt_fact("aspect_milli", (long long)(aspect * 1000.0f + 0.5f));
    lt_fact("hfov_milli", (long long)(hfov * 1000.0f + 0.5f));
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(tm, LUMA_TIME_NAME, "1.0"),
    LUMA_FUNCTION(cam_pos, "MR::getCamPos", "const Vec3f()"),
    LUMA_FUNCTION(render_fovy, "MR::getRenderFovy", "f32()"),
    LUMA_FUNCTION(screen_aspect, "MR::getScreenAspect", "f32()"),
    LUMA_HOOK_ON("MR::startSubjectiveCamera", "void(s32)", LUMA_AFTER, started),
    LUMA_HOOK_ON("MR::endSubjectiveCamera", "void(s32)", LUMA_AFTER, ended),
#if CASE == 2
    LUMA_FIELD(frame_at, "CameraDirector.mSubjectiveFrame", "s32"),
    LUMA_HOOK_ON("CameraDirector::startSubjectiveCamera", "void(s32)", LUMA_AFTER, cut),
#endif
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({ lt_fact("on_step", tm->on_step(lt_mod, stepped, 0)); })
LUMA_MOD(imports, start, 0);
