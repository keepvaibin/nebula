/* 3911 and 3912 (mii 1.3). active_save_mii from the boot to Peach's letter on a new save file whose icon is Testa: none on
   File Select, at the start ("select") and as the file is started with its Mii chosen ("picked"); Testa's ID before the
   opening's director is made ("init" 16, "id" 1), where the mod puts that Mii's name in the player's place, so the letter
   says it. "changes" counts how often the answer changed from one frame to the next: once. In 3912 the file's icon is
   Yoshi: no ID in play either. */
#include "../loader/lt.h"
#include <luma_game.h>
#include <luma_mii.h>
#include <luma_time.h>

static const LumaMiiService* mii;
static const LumaGameService* game;
static const LumaTimeService* tm;
static int64_t was = 1;
static int32_t changes = -1;

static int same(const char* a, const char* b) {
    while (*a != 0 && *a == *b) a++, b++;
    return *a == *b;
}

static void tick(void* user, const LumaTimeNow* now) {
    (void)user;
    (void)now;
    char id[17] = {0};
    const int64_t length = mii->active_save_mii(lt_mod, id, sizeof(id));
    if (changes < 0) lt_fact("select", length);
    if (length == was) return;
    was = length;
    lt_fact("changes", ++changes);
    lt_fact("last", length);
}

static int32_t on_pick(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    lt_fact("picked", mii->active_save_mii(lt_mod, 0, 0));
    return 0;
}

static int32_t on_prologue(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    char id[17] = {0};
    char small[16] = {'x', 0};
    lt_fact("init", mii->active_save_mii(lt_mod, id, sizeof(id)));
    lt_fact("id", same(id, "80000001aabbccdd"));
    lt_fact("asked", mii->active_save_mii(lt_mod, 0, 0));
    lt_fact("null_buf", mii->active_save_mii(lt_mod, 0, 17) == LUMA_E_ARGUMENT);
    lt_fact("short", mii->active_save_mii(lt_mod, small, sizeof(small)) == LUMA_E_TOO_LARGE && small[0] == 'x');
    LumaMiiInfo info = {sizeof(info)};
    if (id[0] == 0) return 0;
    lt_fact("found", mii->find(lt_mod, id, &info));
    lt_fact("name", game->set_player_name_replacement(lt_mod, info.name));
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(mii, LUMA_MII_NAME, "1.3"),
    LUMA_SERVICE(game, LUMA_GAME_NAME, "1.1"),
    LUMA_SERVICE(tm, LUMA_TIME_NAME, "1.0"),
    LUMA_HOOK_ON("GameSequenceFunction::startGameDataLoadSequence", "void(int, bool)", LUMA_BEFORE, on_pick),
    LUMA_HOOK_ON("PrologueDirector::init", "void(const TableIter &)", LUMA_BEFORE, on_prologue),
};

LT_START({ lt_fact("on_frame", tm->on_frame(lt_mod, tick, 0)); })
LUMA_MOD(imports, start, 0);
