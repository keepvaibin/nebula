/* save.session 1.0 (docs/modding/reference/services/save.md): the conformance mod. A test's step calls
   MR::getRandom(0, 6000 + k) and the hook answers 1. The frame handler says every change of state ("state"), and, armed,
   ends the game by a stack overflow in a chosen state, so the test can read what the player's save holds afterwards.
     1 begin    2 end    3 clear    4 export (facts export_len, export_magic)    5 seed with the last export
     6 seed with bytes that are no save    7 seed with 0 bytes    8 state now (fact "now")    9 save.set in the file
     loaded    10 save.get it (fact "kept")    11 the game's own save    12 export again, equal the kept one? ("same")
     13 begin, end, export, seed, clear without a session: their answers (facts no_*)   14 save.get again ("kept_after")
     20 + s: crash once the state is s for CRASH_AFTER frames (s: 1 starting, 2 on, 3 ending) */
#include "../loader/lt.h"
#include <luma_save.h>
#include <luma_time.h>

#define KEPT 0x5E55u
#define CRASH_AFTER 3

static const LumaSaveSessionService* session;
static const LumaSaveService* save;
static const LumaTimeService* clock_service;
static const LumaFunction* save_start; /* void GameSequenceFunction::startGameDataSaveSequence(bool, bool) */

static unsigned char kept_export[1 << 20];
static unsigned char again[1 << 20];
static int64_t kept_length;
static int32_t last_state = -1;
static int crash_state;
static int crash_frames;

static int deeper(volatile int n) {
    volatile unsigned char room[4096];
    room[0] = (unsigned char)n;
    return n == 0 ? 0 : deeper(n + 1) + room[0];
}

static void on_frame(void* user, const LumaTimeNow* now) {
    (void)user;
    (void)now;
    const int32_t state = session->state(lt_mod);
    if (state != last_state) {
        last_state = state;
        lt_fact("state", state);
    }
    if (crash_state != 0 && state == crash_state && ++crash_frames >= CRASH_AFTER) {
        lt_fact("crashing", state);
        lt_fact("never", deeper(1));
    }
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 6000;
    if (k < 0 || k > 29) return 0;
    if (k == 1) {
        lt_fact("begin", session->begin(lt_mod));
        lt_fact("begin_twice", session->begin(lt_mod));
    } else if (k == 2) {
        lt_fact("end", session->end(lt_mod));
    } else if (k == 3) {
        lt_fact("clear", session->clear(lt_mod));
    } else if (k == 4) {
        kept_length = session->export_save(lt_mod, kept_export, sizeof(kept_export));
        lt_fact("export_len", kept_length);
        lt_fact("export_room", session->export_save(lt_mod, 0, 0) == kept_length);
        lt_fact("export_magic", kept_length > 4 && kept_export[0] == 'N' && kept_export[1] == 'B' && kept_export[2] == 'S' &&
                                    kept_export[3] == 'V');
    } else if (k == 5) {
        lt_fact("seed", session->seed(lt_mod, kept_export, (uint64_t)kept_length));
    } else if (k == 6) {
        static const unsigned char junk[16] = {'n', 'o', 't', ' ', 'a', ' ', 's', 'a', 'v', 'e'};
        lt_fact("seed_junk", session->seed(lt_mod, junk, sizeof(junk)));
        lt_fact("seed_null", session->seed(lt_mod, 0, 4));
        lt_fact("seed_huge", session->seed(lt_mod, junk, (uint64_t)LUMA_SAVE_SESSION_SEED_MOST + 1));
    } else if (k == 7) {
        lt_fact("seed_empty", session->seed(lt_mod, 0, 0));
    } else if (k == 8) {
        lt_fact("now", session->state(lt_mod));
    } else if (k == 9) {
        const uint32_t value = KEPT;
        lt_fact("set", save->set(lt_mod, "kept", &value, sizeof(value)));
    } else if (k == 10) {
        uint32_t value = 0;
        const int64_t length = save->get(lt_mod, "kept", &value, sizeof(value));
        lt_fact("kept", length == (int64_t)sizeof(value) ? (long long)value : (long long)length);
    } else if (k == 11) {
        uint8_t remind = 0;
        uint8_t quit_message = 0;
        void* args[] = {0, &remind, &quit_message};
        save_start->invoke(args, 0);
        lt_fact("asked", 1);
    } else if (k == 12) {
        const int64_t length = session->export_save(lt_mod, again, sizeof(again));
        int same = length == kept_length && length > 0;
        for (int64_t i = 0; same && i < length; i++) same = again[i] == kept_export[i];
        lt_fact("same", same);
    } else if (k == 14) {
        uint32_t value = 0;
        const int64_t length = save->get(lt_mod, "kept", &value, sizeof(value));
        lt_fact("kept_after", length == (int64_t)sizeof(value) ? (long long)value : (long long)length);
    } else if (k == 13) {
        lt_fact("no_end", session->end(lt_mod));
        lt_fact("no_export", session->export_save(lt_mod, 0, 0));
        lt_fact("no_seed", session->seed(lt_mod, 0, 0));
        lt_fact("no_clear", session->clear(lt_mod));
        lt_fact("no_state", session->state(lt_mod));
    } else if (k > 20) {
        crash_state = k - 20;
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(session, LUMA_SAVE_SESSION_NAME, "1.0"),
    LUMA_SERVICE(save, LUMA_SAVE_NAME, "1.0"),
    LUMA_SERVICE(clock_service, LUMA_TIME_NAME, "1.0"),
    LUMA_FUNCTION(save_start, "GameSequenceFunction::startGameDataSaveSequence", "void(bool, bool)"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({
    last_state = -1;
    crash_state = 0;
    crash_frames = 0;
    kept_length = 0;
    clock_service->on_frame(mod, on_frame, 0);
})
LUMA_MOD(imports, start, 0);
