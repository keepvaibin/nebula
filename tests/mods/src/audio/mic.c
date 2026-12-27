/* 2618 (audio.microphone 1.1). The microphones are listed (their names are the player's and are not logged) and the
   refusals answered. No microphone is opened: a test never listens. */
#include "../loader/lt.h"
#include <luma_capture.h>

static const LumaAudioMicrophoneService* microphone;
static LumaAudioMicrophoneDevice list[LUMA_AUDIO_MICROPHONE_DEVICES_MOST];

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0 || LUMA_ARG(call, 2, int32_t) != 4801) return 0;
    for (uint32_t i = 0; i < LUMA_AUDIO_MICROPHONE_DEVICES_MOST; i++) list[i].size = sizeof(list[i]);
    uint32_t found = 999u, counted = 999u;
    lt_fact("status", microphone->devices(lt_mod, list, LUMA_AUDIO_MICROPHONE_DEVICES_MOST, &found));
    lt_fact("counted", microphone->devices(lt_mod, 0, 0, &counted));
    lt_fact("same", found == counted && found <= LUMA_AUDIO_MICROPHONE_DEVICES_MOST);
    int32_t whole = 1, defaults = 0;
    for (uint32_t i = 0; i < found && i < LUMA_AUDIO_MICROPHONE_DEVICES_MOST; i++) {
        whole &= list[i].id[0] != '\0' && list[i].name[0] != '\0';
        defaults += list[i].is_default != 0u;
    }
    lt_fact("whole", whole);
#if defined(__ANDROID__)
    lt_fact("one_default", defaults == 0);  // the system does not say which
#else
    lt_fact("one_default", found == 0u || defaults == 1);
#endif
    lt_fact("null_found", microphone->devices(lt_mod, list, 1u, 0) == LUMA_E_ARGUMENT);
    lt_fact("null_out", microphone->devices(lt_mod, 0, 1u, &found) == LUMA_E_ARGUMENT);
    list[0].size = 12u;
    lt_fact("short", microphone->devices(lt_mod, list, 1u, &found) == LUMA_E_ARGUMENT);
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(microphone, LUMA_AUDIO_MICROPHONE_NAME, "1.1"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
