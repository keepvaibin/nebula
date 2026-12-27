/* A mod that shows the player's name as NAME: 7218-text-taken-out. */
#include "../loader/lt.h"
#include <luma_game.h>

static const LumaGameService* game;

static void go(void) {
    lt_fact("name", game->set_player_name_replacement(lt_mod, NAME));
}

static const LumaImport imports[] = {
    LUMA_SERVICE(game, LUMA_GAME_NAME, "1.1"),
};

LT_START(go());
LUMA_MOD(imports, start, 0);
