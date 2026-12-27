/* jm-shown-names: the still models a stage shows before an item is collected (game.change_object, DISPLAY_MODEL), each
   changed to a name of no model, then to the name of a layout, then to a model without the row's animations. The stage
   loads after each: the placeholder or the model shows and the game goes on. */
#include "../../../../src/loader/lt.h"
#include <luma_game.h>
#include <luma_inspect.h>
#include <luma_time.h>

static const LumaTimeService* s_time;
static const LumaGameService* s_game;
static const LumaInspectService* s_inspect;
static unsigned frames, round_at;

static const char* const rows[] = {"Coin", "Kinopio", "SpinDriver", "SuperSpinDriver", "StarPieceDummy", "Tico", "KeySwitch", "PowerStar",
                                   "KinokoOneUp", "Kuribo", "BlueChip", "YellowChip", "StrayTico", "GrandStar", "KinokoLifeUp"};
static const char* const becomes[] = {"%s%n%d", "PauseMenu", "Dossun", "Kinopio", 0};

static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state != LUMA_TIME_PLAY || round_at > 5) return;
    if (++frames % 120u != 0) return;
    if (round_at < 5) {
        unsigned changed = 0;
        for (unsigned i = 0; i < sizeof(rows) / sizeof(rows[0]); i++) {
            const char* name = round_at < 4 ? becomes[round_at] : rows[i]; /* its own name: the original again */
            changed += s_game->change_object(lt_mod, LUMA_GAME_OBJECTS_DISPLAY_MODEL, rows[i], name) == LUMA_OK;
        }
        if (changed != sizeof(rows) / sizeof(rows[0])) lt_fact("refused", round_at);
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
