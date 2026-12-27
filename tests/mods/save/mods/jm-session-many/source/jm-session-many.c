/* jm-session-many: a session save begun and ended again and again; each time the game resets to its title. */
#include "../../../../src/loader/lt.h"
#include <luma_save.h>
#include <luma_time.h>

#define RESETS 60u

static const LumaTimeService* s_time;
static const LumaSaveSessionService* s_session;
static unsigned frames, resets;

static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state == LUMA_TIME_BOOT || now->state == LUMA_TIME_LOADING || resets >= RESETS || ++frames % 240u != 0) return;
    const int64_t state = s_session->state(lt_mod);
    if (state != LUMA_SAVE_SESSION_OFF && state != LUMA_SAVE_SESSION_ON) return;
    const int32_t answer = state == LUMA_SAVE_SESSION_ON ? s_session->end(lt_mod) : s_session->begin(lt_mod);
    if (answer != LUMA_OK) return;
    resets++;
    if (resets == RESETS) lt_fact("resets", resets);
}

static const LumaImport imports[] = {
    LUMA_SERVICE(s_time, LUMA_TIME_NAME, "1.0"),
    LUMA_SERVICE(s_session, LUMA_SAVE_SESSION_NAME, "1.0"),
};

LT_START(s_time->on_frame(lt_mod, frame, 0))
LUMA_MOD(imports, start, 0);
