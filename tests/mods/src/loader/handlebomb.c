/* lt-handlebomb: a mod that asks for handles without end (each service's own most, J S-9). From start, in a loop until
   refused: timers (LUMA_TIME_TIMERS_MOST, a 65th LUMA_E_LIMIT), audio streams (LUMA_AUDIO_STREAMS_MOST, a 17th
   LUMA_E_LIMIT), file reads (LUMA_FS_REQUESTS_MOST, a 33rd LUMA_E_LIMIT); none comes due or ends while start runs
   (the timers are due in 2^40 frames, a read's event comes at a frame's start). A timer cancelled makes room for one
   again. Each refusal is reported in the mod log; the game goes on. */
#include "lt.h"
#include <luma_audio.h>
#include <luma_fs.h>
#include <luma_time.h>

#define TRIES 200

static LumaHandle timers[TRIES];
static LumaHandle streams[TRIES];
static LumaHandle reads[TRIES];

static void quiet(void* user, const LumaEvent* event) {
    (void)user;
    (void)event;
}

/* The asks, outside LT_START: its body is one macro argument, which a braced initialiser's commas would split. */
static int32_t bomb(const LumaCore* core, const LumaMod* mod) {
    const LumaTimeService* const time = (const LumaTimeService*)core->service(mod, LUMA_TIME_NAME, LUMA_TIME_MAJOR, LUMA_TIME_MINOR);
    const LumaAudioService* const audio = (const LumaAudioService*)core->service(mod, LUMA_AUDIO_NAME, LUMA_AUDIO_MAJOR, LUMA_AUDIO_MINOR);
    const LumaFsService* const fs = (const LumaFsService*)core->service(mod, LUMA_FS_NAME, LUMA_FS_MAJOR, LUMA_FS_MINOR);
    if (time == 0 || audio == 0 || fs == 0) {
        lt_fact("services", 0);
        return 1;
    }
    int n = 0;
    int32_t result = 0;
    while (n < TRIES) {
        result = time->timer(mod, LUMA_TIME_FRAMES, 1ull << 40, 0, quiet, 0, &timers[n]);
        if (result != LUMA_PENDING) break;
        n++;
    }
    lt_fact("timers", n);
    lt_fact("timer_refused", result);
    if (n > 0) {
        lt_fact("timer_cancel", time->cancel(mod, timers[0]));
        lt_fact("timer_again", time->timer(mod, LUMA_TIME_FRAMES, 1ull << 40, 0, quiet, 0, &timers[0]));
    }

    const LumaAudioStreamDesc desc = {sizeof(LumaAudioStreamDesc), 48000u, 2u, LUMA_AUDIO_BUS_EFFECTS, 0.0f, 0u};
    n = 0;
    while (n < TRIES) {
        result = audio->stream_open(mod, &desc, quiet, 0, &streams[n]);
        if (result != LUMA_OK) break;
        n++;
    }
    lt_fact("streams", n);
    lt_fact("stream_refused", result);

    n = 0;
    while (n < TRIES) {
        result = fs->read(mod, "handlebomb.bin", quiet, 0, &reads[n]);
        if (result != LUMA_PENDING) break;
        n++;
    }
    lt_fact("reads", n);
    lt_fact("read_refused", result);
    return 0;
}

LT_START({
    if (bomb(core, mod) != 0) return 1;
})
LUMA_MOD_NO_IMPORTS(start, 0);
