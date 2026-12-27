/* audio-12 (audio 1.2) 2617, by run steps MR::getRandom(0, 4800 + k), its mods' tap measuring the loudest sample since
   the step before. 1: the refusals; stream A (full, placed 10000 units away). 2 "far": nothing heard; A placed nowhere.
   3 "near": heard; streams B (pitch 1) and C (pitch 2) filled, silent volume. 4 "faster": C took about twice B; B, C
   closed; A's volume 0. 5 "quiet": nothing heard; A closed; a stream on the speaker's bus. 6 "speaker_silent": not in
   the mods' tap; closed; replace_sound SE_PM_JUMP_M with "beep", game_play of it. 7: the replacement off; two music
   layers. 8 "layered": heard; slot 0 ended, then both. 9 "after": nothing heard. */
#include "../loader/lt.h"
#include <luma_audio.h>

static const LumaAudioService* audio;
static float wave[60000];
static LumaHandle a, b, c, tap;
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

static LumaHandle stream_of(uint32_t bus, float volume) {
    LumaAudioStreamDesc desc = {sizeof(desc), 48000u, 2u, bus, volume, 0u};
    LumaHandle h = 0;
    audio->stream_open(lt_mod, &desc, 0, 0, &h);
    return h;
}

static long long loudest(void) {
    const long long loud = peak > 0.02f;
    peak = 0.0f;
    return loud;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 4800;
    if (k < 1 || k > 9) return 0;
    if (k == 1) {
        for (int32_t i = 0; i < 30000; i++) {
            const int32_t at = i % 109;
            const float v = at < 55 ? (float)at / 27.0f - 1.0f : 1.0f - (float)(at - 55) / 27.0f;
            wave[i * 2] = wave[i * 2 + 1] = v * 0.25f;
        }
        LumaHandle h = 0;
        lt_fact("tap", audio->tap_open(lt_mod, LUMA_AUDIO_TAP_MODS, heard, 0, &tap));
        LumaAudioPlace far_away = {sizeof(far_away), LUMA_AUDIO_AT_CAMERA, {10000.0f, 0.0f, 0.0f}, 0u};
        a = stream_of(LUMA_AUDIO_BUS_EFFECTS, 1.0f);
        lt_fact("place", audio->stream_place(lt_mod, a, &far_away));
        audio->stream_push(lt_mod, a, wave, 24000);
        far_away.follow = 9u;
        lt_fact("bad_place", audio->stream_place(lt_mod, a, &far_away) == LUMA_E_ARGUMENT);
        lt_fact("place_stray", audio->stream_place(lt_mod, 12345u, 0) == LUMA_E_HANDLE);
        lt_fact("set_5", audio->stream_set(lt_mod, a, 5.0f, 1.0f) == LUMA_E_ARGUMENT);
        lt_fact("set_pitch_9", audio->stream_set(lt_mod, a, 1.0f, 9.0f) == LUMA_E_ARGUMENT);
        lt_fact("set_stray", audio->stream_set(lt_mod, 12345u, 1.0f, 1.0f) == LUMA_E_HANDLE);
        lt_fact("slot_8", audio->music_layer(lt_mod, LUMA_AUDIO_LAYERS_MOST, "beep", 1.0f, 0) == LUMA_E_ARGUMENT);
        lt_fact("layer_loud", audio->music_layer(lt_mod, 0, "beep", 5.0f, 0) == LUMA_E_ARGUMENT);
        lt_fact("replace_null", audio->replace_sound(lt_mod, 0, "beep") == LUMA_E_ARGUMENT);
        lt_fact("replace_missing", audio->replace_sound(lt_mod, "SE_PM_JUMP_M", "nothing") == LUMA_E_NOT_FOUND);
        lt_fact("replace_bad", audio->replace_sound(lt_mod, "SE_PM_JUMP_M", "bad") == LUMA_E_FORMAT);
        lt_fact("bus_5", audio->bus_volume(lt_mod, 5u, 1.0f) == LUMA_E_ARGUMENT);
        (void)h;
        peak = 0.0f;
    }
    if (k == 2) {
        lt_fact("far", loudest());
        audio->stream_place(lt_mod, a, 0);
        audio->stream_push(lt_mod, a, wave, 24000);
    }
    if (k == 3) {
        lt_fact("near", loudest());
        b = stream_of(LUMA_AUDIO_BUS_EFFECTS, 0.0f);
        c = stream_of(LUMA_AUDIO_BUS_EFFECTS, 0.0f);
        lt_fact("set", audio->stream_set(lt_mod, c, 0.0f, 2.0f));
        audio->stream_push(lt_mod, b, wave, 24000);
        audio->stream_push(lt_mod, c, wave, 24000);
    }
    if (k == 4) {
        const long long took_b = audio->stream_push(lt_mod, b, wave, 30000);
        const long long took_c = audio->stream_push(lt_mod, c, wave, 30000);
        lt_fact("took_b", took_b);
        lt_fact("took_c", took_c);
        lt_fact("faster", took_b > 0 && took_c > took_b * 3 / 2);
        audio->stream_close(lt_mod, b, 0);
        audio->stream_close(lt_mod, c, 0);
        audio->stream_set(lt_mod, a, 0.0f, 1.0f);
        audio->stream_push(lt_mod, a, wave, 24000);
        peak = 0.0f;
    }
    if (k == 5) {
        peak = 0.0f;
        audio->stream_push(lt_mod, a, wave, 24000);
    }
    if (k == 6) {
        lt_fact("quiet", loudest());
        audio->stream_close(lt_mod, a, 0);
        a = stream_of(LUMA_AUDIO_BUS_WIIMOTE_SPEAKER, 1.0f);
        lt_fact("speaker_open", a != 0);
        lt_fact("speaker_bus", audio->bus_volume(lt_mod, LUMA_AUDIO_BUS_WIIMOTE_SPEAKER, 1.0f));
        audio->stream_push(lt_mod, a, wave, 24000);
        peak = 0.0f;
    }
    if (k == 7) {
        lt_fact("speaker_silent", loudest() == 0);
        audio->stream_close(lt_mod, a, 0);
        LumaHandle sound = 0;
        lt_fact("replace", audio->replace_sound(lt_mod, "SE_PM_JUMP_M", "beep"));
        lt_fact("game_play", audio->game_play(lt_mod, "SE_PM_JUMP_M", 0, &sound));
        lt_fact("restore_sound", audio->replace_sound(lt_mod, "SE_PM_JUMP_M", 0));
        lt_fact("layer_0", audio->music_layer(lt_mod, 0, "beep", 1.0f, 100));
        lt_fact("layer_1", audio->music_layer(lt_mod, 1, "beep", 0.0f, 0));
        lt_fact("layer_again", audio->music_layer(lt_mod, 1, "beep", 0.5f, 200));
        peak = 0.0f;
    }
    if (k == 8) {
        lt_fact("layered", loudest());
        lt_fact("end_0", audio->music_layer(lt_mod, 0, 0, 0.0f, 0));
        lt_fact("end_1", audio->music_layer(lt_mod, 1, "", 0.0f, 0));
        peak = 0.0f;
    }
    if (k == 9) {
        peak = 0.0f;
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(audio, LUMA_AUDIO_NAME, "1.2"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
