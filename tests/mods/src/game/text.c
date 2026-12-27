/* 7216-text-replacements. game-text: in its start, the player's names and two words replaced, a third replacement added
   and taken away, and each planted mistake answered: a null or "" target, a replacement with a control character or past
   LUMA_GAME_TEXT_BYTES_MOST, a flag that is none, an old options size, a null out, a handle taken twice or never given,
   and the mod's 65th replacement. */
#include "../loader/lt.h"
#include <luma_game.h>

static const LumaGameService* game;

static void go(void) {
    LumaGameTextReplacement handle = 0, spare = 7;
    LumaGameTextOptions options = {sizeof(LumaGameTextOptions), LUMA_GAME_TEXT_MATCH_CASE};
    char longest[LUMA_GAME_TEXT_BYTES_MOST + 2];
    lt_fact("name", game->set_player_name_replacement(lt_mod, "Pico"));
    lt_fact("name_again", game->set_player_name_replacement(lt_mod, "Pico"));
    lt_fact("name_control", game->set_player_name_replacement(lt_mod, "a\tb"));
    lt_fact("word", game->add_text_replacement(lt_mod, "Toad", "Pumpkin", 0, &handle));
    lt_fact("word_handle", handle != 0);
    lt_fact("cased", game->add_text_replacement(lt_mod, "Peach", "Plum", &options, &handle));
    lt_fact("removed", game->remove_text_replacement(lt_mod, handle));
    lt_fact("removed_twice", game->remove_text_replacement(lt_mod, handle));
    lt_fact("removed_never", game->remove_text_replacement(lt_mod, 0));
    lt_fact("target_null", game->add_text_replacement(lt_mod, 0, "a", 0, &spare));
    lt_fact("out_cleared", spare == 0);
    lt_fact("target_empty", game->add_text_replacement(lt_mod, "", "a", 0, &spare));
    lt_fact("replacement_empty", game->add_text_replacement(lt_mod, "a", "", 0, &spare));
    lt_fact("control", game->add_text_replacement(lt_mod, "a", "b\n", 0, &spare));
    for (int n = 0; n <= (int)LUMA_GAME_TEXT_BYTES_MOST; n++) longest[n] = 'x';
    longest[LUMA_GAME_TEXT_BYTES_MOST + 1] = 0;
    lt_fact("too_long", game->add_text_replacement(lt_mod, "a", longest, 0, &spare));
    longest[LUMA_GAME_TEXT_BYTES_MOST] = 0;
    lt_fact("longest", game->add_text_replacement(lt_mod, longest, "a", 0, &handle));
    lt_fact("longest_removed", game->remove_text_replacement(lt_mod, handle));
    options.flags = 4;
    lt_fact("flag", game->add_text_replacement(lt_mod, "a", "b", &options, &spare));
    options.flags = 0;
    options.size = 4;
    lt_fact("small", game->add_text_replacement(lt_mod, "a", "b", &options, &spare));
    lt_fact("out_null", game->add_text_replacement(lt_mod, "a", "b", 0, 0));
    /* The name and "Toad" stand: 62 more fit, the next does not; the name, set already, still changes. */
    int added = 0;
    while (added < 100 && game->add_text_replacement(lt_mod, "zzzz", "y", 0, &spare) == LUMA_OK) added++;
    lt_fact("added", added);
    lt_fact("limit", game->add_text_replacement(lt_mod, "zzzz", "y", 0, &spare));
    lt_fact("name_at_limit", game->set_player_name_replacement(lt_mod, "Pico"));
}

static const LumaImport imports[] = {
    LUMA_SERVICE(game, LUMA_GAME_NAME, "1.1"),
};

LT_START(go());
LUMA_MOD(imports, start, 0);
