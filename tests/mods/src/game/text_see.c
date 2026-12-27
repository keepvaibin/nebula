/* The player's name as the game shows it now, at each MR::getRandom(n, 7217): its message is fetched as the game
   fetches it to draw it, and the first four code points are told as facts shown<n>_0 to shown<n>_3 (0 past its end).
   7218-text-taken-out. */
#include "../loader/lt.h"

/* The game's text in runs (Game/Util/TextRuns.hpp), as far as this reads it. */
typedef struct {
    uint32_t kind, first, count;
} Run;
typedef struct {
    const Run* runs;
    uint32_t run_num;
    const uint32_t* codes;
    const void* tags;
    const void* params;
    const void* arg_runs;
} Runs;

static const LumaFunction* message;

static int32_t see(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) != 7217) return 0;
    const char* id = "System_PlayerName000";
    void* args[] = {0, &id};
    Runs text = {0};
    message->invoke(args, &text);
    for (int i = 0; i < 4; i++) {
        char key[] = "shown0_0";
        key[5] = (char)('0' + LUMA_ARG(call, 1, int32_t));
        key[7] = (char)('0' + i);
        uint32_t code = 0;
        if (text.runs != 0 && text.run_num != 0 && text.runs[0].kind == 0 && (uint32_t)i < text.runs[0].count) {
            code = text.codes[text.runs[0].first + i];
        }
        lt_fact(key, code);
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_FUNCTION(message, "MR::getGameMessageDirect", "TextRuns(const char *)"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, see),
};

LT_START((void)0);
LUMA_MOD(imports, start, 0);
