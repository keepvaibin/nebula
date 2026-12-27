/* 3904 (mii 1.1). Testa's record is exported, put on the player's head from its bytes and drawn as an icon from them;
   bytes that are no Mii, wrong sizes and null pointers are refused; a thousand records of noise do no harm. */
#include "../loader/lt.h"
#include <luma_mii.h>

static const LumaMiiService* mii;
static const LumaFunction* f_player;
static uint8_t record[LUMA_MII_RECORD_BYTES], noise[LUMA_MII_RECORD_BYTES];
static LumaMiiHead head;
static uint32_t dice = 0x2545f491u;

static void* scene_player(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static void first(void) {
    const void* data = 0;
    uint64_t bytes = 0;
    lt_fact("export", mii->export_bytes(lt_mod, "80000001aabbccdd", &data, &bytes));
    lt_fact("bytes", (long long)bytes);
    if (data == 0 || bytes != sizeof(record)) return;
    for (uint32_t i = 0; i < sizeof(record); i++) record[i] = ((const uint8_t*)data)[i];
    lt_fact("name", record[3] == 'T' && record[5] == 'e');
    lt_fact("unknown", mii->export_bytes(lt_mod, "0123456789abcdef", &data, &bytes) == LUMA_E_NOT_FOUND);
    lt_fact("empty", mii->export_bytes(lt_mod, "", &data, &bytes) == LUMA_E_NOT_FOUND);
    lt_fact("null_id", mii->export_bytes(lt_mod, 0, &data, &bytes) == LUMA_E_ARGUMENT);
    lt_fact("null_data", mii->export_bytes(lt_mod, "80000001aabbccdd", 0, &bytes) == LUMA_E_ARGUMENT);
    LumaPlace place = {sizeof(LumaPlace), {0.0f, 160.0f, 0.0f}, {0.0f, 0.0f, 0.0f}};
    void* player = scene_player();
    lt_fact("zeros", mii->attach_head_bytes(lt_mod, player, noise, sizeof(noise), "Head", &place, &head) == LUMA_E_FORMAT);
    lt_fact("short", mii->attach_head_bytes(lt_mod, player, record, 73u, "Head", &place, &head) == LUMA_E_ARGUMENT);
    lt_fact("null_bytes", mii->attach_head_bytes(lt_mod, player, 0, sizeof(record), "Head", &place, &head) == LUMA_E_ARGUMENT);
    lt_fact("no_joint", mii->attach_head_bytes(lt_mod, player, record, sizeof(record), "NoJoint", &place, &head) == LUMA_E_NOT_FOUND);
    lt_fact("attach", mii->attach_head_bytes(lt_mod, player, record, sizeof(record), "Head", &place, &head));
    lt_fact("scale", mii->set_scale(lt_mod, head, 2.0f));
    LumaDrawTexture icon = 0;
    lt_fact("icon_first", mii->icon_bytes(lt_mod, record, sizeof(record), LUMA_MII_EXPRESSION_SMILE, &icon));
    lt_fact("icon_zeros", mii->icon_bytes(lt_mod, noise, sizeof(noise), LUMA_MII_EXPRESSION_SMILE, &icon) == LUMA_E_FORMAT);
    lt_fact("icon_short", mii->icon_bytes(lt_mod, record, 12u, LUMA_MII_EXPRESSION_SMILE, &icon) == LUMA_E_ARGUMENT);
    lt_fact("icon_expr", mii->icon_bytes(lt_mod, record, sizeof(record), (LumaMiiExpression)99, &icon) == LUMA_E_ARGUMENT);
}

/* Noise as another player might send it: each record is refused or taken, and a head taken is given back. */
static void storm(void) {
    int32_t odd = 0, taken = 0;
    for (int n = 0; n < 1000; n++) {
        for (uint32_t i = 0; i < sizeof(noise); i++) {
            dice ^= dice << 13, dice ^= dice >> 17, dice ^= dice << 5;
            noise[i] = n < 500 ? (uint8_t)dice : (uint8_t)(record[i] ^ ((dice & 31u) == 0u ? (dice >> 8) : 0u));
        }
        LumaDrawTexture icon = 0;
        const int32_t status = mii->icon_bytes(lt_mod, noise, sizeof(noise), LUMA_MII_EXPRESSION_NORMAL, &icon);
        if (status == LUMA_OK || status == LUMA_E_NOT_FOUND || status == LUMA_E_LIMIT) taken++;
        else if (status != LUMA_E_FORMAT) odd++;
    }
    for (uint32_t i = 0; i < sizeof(noise); i++) noise[i] = 0;
    lt_fact("storm_odd", odd);
    lt_fact("storm_taken", taken > 0);
    lt_say("mii-bytes: noise done");
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) != 0) return 0;
    const int32_t step = LUMA_ARG(call, 2, int32_t) - 4800;
    LumaDrawTexture icon = 0;
    if (step == 1) first();
    if (step == 2) {
        lt_fact("icon_later", mii->icon_bytes(lt_mod, record, sizeof(record), LUMA_MII_EXPRESSION_SMILE, &icon));
        lt_fact("icon_set", icon != 0);
    }
    if (step == 3) storm();
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(mii, LUMA_MII_NAME, "1.1"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
