/* 2619 (audio 1.2). CASE 1 (au-fault): takes sixteen streams, two music layers and a replacement, then faults.
   CASE 2 (au-after): hears the mods' mix before and after au-fault is taken out: what it held is silent. */
#include "../loader/lt.h"
#include <luma_audio.h>

static const LumaAudioService* audio;

static int32_t step_of(LumaCall* call) {
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    return LUMA_ARG(call, 2, int32_t) - 4800;
}

#if CASE == 1
static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = step_of(call);
    if (k == 1) {
        int32_t open = 0;
        for (int i = 0; i < 16; i++) {
            LumaAudioStreamDesc desc = {sizeof(desc), 48000u, 2u, LUMA_AUDIO_BUS_EFFECTS, 1.0f, 0u};
            LumaHandle h = 0;
            open += audio->stream_open(lt_mod, &desc, 0, 0, &h) == LUMA_OK;
        }
        lt_fact("streams", open);
        lt_fact("replace", audio->replace_sound(lt_mod, "SE_PM_JUMP_M", "beep"));
        lt_fact("layer_0", audio->music_layer(lt_mod, 0, "beep", 1.0f, 0));
        lt_fact("layer_1", audio->music_layer(lt_mod, 1, "beep", 1.0f, 0));
    }
    if (k == 3) *(volatile int32_t*)0 = 1;
    return 0;
}
#else
static LumaHandle tap;
static float peak;

static void heard(void* user, const LumaEvent* event) {
    (void)user;
    if (event->kind != LUMA_AUDIO_EVENT_SAMPLES) return;
    const float* s = (const float*)event->data;
    for (int32_t i = 0; i < 2048; i++) {
        const float v = s[i] < 0.0f ? -s[i] : s[i];
        if (v > peak) peak = v;
    }
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = step_of(call);
    if (k == 1) lt_fact("tap", audio->tap_open(lt_mod, LUMA_AUDIO_TAP_MODS, heard, 0, &tap));
    if (k == 2) lt_fact("before", peak > 0.02f);
    if (k == 4) peak = 0.0f;
    if (k == 5) lt_fact("after", peak > 0.02f);
    return 0;
}
#endif

static const LumaImport imports[] = {
    LUMA_SERVICE(audio, LUMA_AUDIO_NAME, "1.2"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
