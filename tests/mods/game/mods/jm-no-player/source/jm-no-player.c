/* jm-no-player: the player's start object changed to nothing, to a Goomba, to a planet and to a name of nobody, in every place an
   object is made, and the level loaded again each time. The player is there each time. */
#include "../../../../src/loader/lt.h"
#include <luma_game.h>
#include <luma_inspect.h>
#include <luma_time.h>

static const LumaTimeService* s_time;
static const LumaGameService* s_game;
static const LumaInspectService* s_inspect;
static const LumaFunction* s_player; /* Vec3f* MR::getPlayerPos() */
static unsigned frames, round_at, there;
static const char* const becomes[] = {0, "Kuribo", "EggStarPlanet", "NobodyOfThisName", "Mario"};
#define ROUNDS (sizeof(becomes) / sizeof(becomes[0]))

static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state != LUMA_TIME_PLAY || round_at > ROUNDS || ++frames % 120u != 0) return;
    void* place = 0;
    s_player->invoke(0, &place);
    if (place != 0) there++;
    if (round_at < ROUNDS) {
        for (unsigned where = LUMA_GAME_OBJECTS_PLACED; where <= LUMA_GAME_OBJECTS_TREASURE_BOX; where++) {
            if (s_game->change_object(lt_mod, where, "Mario", becomes[round_at]) != LUMA_OK) lt_fact("refused", round_at);
        }
        s_inspect->stage_reload(lt_mod);
    } else {
        lt_fact("there", there);
        lt_fact("done", 1);
    }
    round_at++;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(s_time, LUMA_TIME_NAME, "1.0"),
    LUMA_SERVICE(s_game, LUMA_GAME_NAME, "1.2"),
    LUMA_SERVICE(s_inspect, LUMA_INSPECT_NAME, "1.1"),
    LUMA_FUNCTION(s_player, "MR::getPlayerPos", "Vec3f *()"),
};

LT_START(s_time->on_frame(lt_mod, frame, 0))
LUMA_MOD(imports, start, 0);
