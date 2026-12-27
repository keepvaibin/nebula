/* jm-placed-names: an object of the stage changed to one whose model goes by a number the place does not have (a dome of the
   Observatory as dome -1). The stage loads: the placeholder stands there and the game goes on. */
#include "../../../../src/loader/lt.h"
#include <luma_game.h>
#include <luma_inspect.h>
#include <luma_time.h>

static const LumaTimeService* s_time;
static const LumaGameService* s_game;
static const LumaInspectService* s_inspect;
static unsigned frames, round_at;
static const char* const becomes[] = {"AstroDome", "AstroDomeEntrance", "Kuribo"};
#define ROUNDS (sizeof(becomes) / sizeof(becomes[0]))

static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state != LUMA_TIME_PLAY || round_at > ROUNDS || ++frames % 120u != 0) return;
    if (round_at < ROUNDS) {
        if (s_game->change_object(lt_mod, LUMA_GAME_OBJECTS_PLACED, "Kuribo", becomes[round_at]) != LUMA_OK) lt_fact("refused", round_at);
        s_inspect->stage_reload(lt_mod);
    } else {
        lt_fact("done", 1);
    }
    round_at++;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(s_time, LUMA_TIME_NAME, "1.0"),
    LUMA_SERVICE(s_game, LUMA_GAME_NAME, "1.2"),
    LUMA_SERVICE(s_inspect, LUMA_INSPECT_NAME, "1.1"),
};

LT_START(s_time->on_frame(lt_mod, frame, 0))
LUMA_MOD(imports, start, 0);
