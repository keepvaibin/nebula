/* 3909 and 3910 (mii 1.2). Two heads over Beach Bowl's frozen lake, Glass (hair and glasses) with a Toad behind it and
   Cap; the test's calls step through: parts hidden one by one, Glass faded and tinted, one part tinted and glowing on
   Glass and one faded on Cap, then everything as attached again. The last step gives every refusal. */
#include "../loader/lt.h"
#include <luma_content_model.h>
#include <luma_draw_view.h>
#include <luma_mii.h>

static const LumaMiiService* mii;
static const LumaDrawViewService* view;
static const LumaContentModelService* model;
static const LumaFunction* f_player;
static int32_t position_at; /* LiveActor.mPosition */
static LumaMiiHead glass, cap;

static void* scene_player(void) {
    void* actor = 0;
    void* args[1] = {0};
    f_player->invoke(args, &actor);
    return actor;
}

static LumaMiiPartLook look_of(float r, float g, float b, float a, float mix) {
    LumaMiiPartLook look = {sizeof(LumaMiiPartLook), true, {r, g, b, a}, mix, {0.0f, 0.0f, 0.0f}};
    return look;
}

static void refusals(void) {
    const float nan = __builtin_nanf("");
    LumaMiiPartLook look = look_of(1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    lt_fact("part_low", mii->set_part_visible(lt_mod, glass, -2, true) == LUMA_E_ARGUMENT);
    lt_fact("part_high", mii->set_part_visible(lt_mod, glass, LUMA_MII_PART_COUNT, true) == LUMA_E_ARGUMENT);
    lt_fact("look_part", mii->set_part_look(lt_mod, glass, 9, &look) == LUMA_E_ARGUMENT);
    look.size = sizeof(look) - 4u;
    lt_fact("look_short", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, &look) == LUMA_E_ARGUMENT);
    look = look_of(1.5f, 1.0f, 1.0f, 1.0f, 0.0f);
    lt_fact("tint_over", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, &look) == LUMA_E_ARGUMENT);
    look = look_of(1.0f, 1.0f, 1.0f, nan, 0.0f);
    lt_fact("alpha_nan", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, &look) == LUMA_E_ARGUMENT);
    look = look_of(1.0f, 1.0f, 1.0f, 1.0f, -0.5f);
    lt_fact("mix_under", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, &look) == LUMA_E_ARGUMENT);
    look = look_of(1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
    look.emissive[2] = -1.0f;
    lt_fact("glow_under", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, &look) == LUMA_E_ARGUMENT);
    lt_fact("opacity_over", mii->set_opacity(lt_mod, glass, 1.5f) == LUMA_E_ARGUMENT);
    lt_fact("opacity_nan", mii->set_opacity(lt_mod, glass, nan) == LUMA_E_ARGUMENT);
    lt_fact("all_hidden", mii->set_part_visible(lt_mod, glass, LUMA_MII_PART_ALL, false));
    lt_fact("all_back", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, 0));
}

static void attach(void) {
    void* player = scene_player();
    const float* at = (const float*)((const char*)player + position_at);
    const LumaDrawViewEye eye = {{at[0] + 300.0f, at[1] + 300.0f, at[2] + 300.0f}, {at[0], at[1] + 200.0f, at[2]}, {0.0f, 1.0f, 0.0f}, 45.0f};
    lt_fact("eye", view->main_eye(lt_mod, &eye));
    LumaPlace place = {sizeof(LumaPlace), {-64.0f, 170.0f, -64.0f}, {0.0f, -45.0f, 0.0f}};
    lt_fact("glass", mii->attach_head(lt_mod, player, "80000011aabbccdd", "", &place, &glass));
    place.offset[0] = 78.0f;
    place.offset[2] = 78.0f;
    lt_fact("cap", mii->attach_head(lt_mod, player, "80000013aabbccdd", "", &place, &cap));
    mii->set_scale(lt_mod, glass, 2.6f);
    mii->set_scale(lt_mod, cap, 2.6f);
    mii->set_auto_blink(lt_mod, glass, false);
    mii->set_auto_blink(lt_mod, cap, false);
    LumaContentModel toad = 0;
    const LumaPlace behind = {sizeof(LumaPlace), {99.0f, 110.0f, -227.0f}, {0.0f, 45.0f, 0.0f}};
    lt_fact("toad", model->attach(lt_mod, player, "Kinopio", LUMA_CONTENT_MODEL_ACTOR, 0, &behind, &toad));
}

static void step(int32_t number) {
    LumaMiiPartLook look;
    switch (number) {
    case 1:
        attach();
        break;
    case 2:
        lt_fact("no_hair", mii->set_part_visible(lt_mod, glass, LUMA_MII_PART_HAIR, false));
        break;
    case 3:
        mii->set_part_visible(lt_mod, glass, LUMA_MII_PART_HAIR, true);
        lt_fact("no_glasses", mii->set_part_visible(lt_mod, glass, LUMA_MII_PART_GLASSES, false));
        break;
    case 4:
        mii->set_part_visible(lt_mod, glass, LUMA_MII_PART_GLASSES, true);
        lt_fact("no_cap", mii->set_part_visible(lt_mod, cap, LUMA_MII_PART_CAP, false));
        break;
    case 5: /* a ghost: pale blue, 0.35 */
        mii->set_part_visible(lt_mod, cap, LUMA_MII_PART_CAP, true);
        look = look_of(0.65f, 0.82f, 1.0f, 1.0f, 0.6f);
        lt_fact("tint", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, &look));
        lt_fact("fade", mii->set_opacity(lt_mod, glass, 0.35f));
        break;
    case 6: /* the same with the drawn face's own colours */
        look = look_of(1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
        lt_fact("face", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_MASK, &look));
        break;
    case 7: /* solid, the hair lit by itself: judged against the same hair in the first picture */
        mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, 0);
        mii->set_opacity(lt_mod, glass, 1.0f);
        look = look_of(1.0f, 1.0f, 1.0f, 1.0f, 0.0f);
        look.emissive[0] = 0.4f;
        look.emissive[1] = 0.2f;
        lt_fact("lit", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_HAIR, &look));
        break;
    case 8: /* solid: Glass's hair red and glowing; Cap's cap alone faded */
        mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, 0);
        mii->set_opacity(lt_mod, glass, 1.0f);
        look = look_of(1.0f, 0.15f, 0.1f, 1.0f, 0.8f);
        look.emissive[0] = 0.35f;
        lt_fact("glow", mii->set_part_look(lt_mod, glass, LUMA_MII_PART_HAIR, &look));
        look = look_of(1.0f, 1.0f, 1.0f, 0.35f, 0.0f);
        lt_fact("one_faded", mii->set_part_look(lt_mod, cap, LUMA_MII_PART_CAP, &look));
        break;
    case 9:
        mii->set_part_look(lt_mod, glass, LUMA_MII_PART_ALL, 0);
        mii->set_part_look(lt_mod, cap, LUMA_MII_PART_ALL, 0);
        lt_say("mii-parts: as attached again");
        break;
    case 10: /* after the last picture: the refusals' notices stand over none */
        refusals();
        mii->detach_head(lt_mod, glass);
        lt_fact("ended_visible", mii->set_part_visible(lt_mod, glass, 0, true) == LUMA_E_HANDLE);
        lt_fact("ended_look", mii->set_part_look(lt_mod, glass, 0, 0) == LUMA_E_HANDLE);
        lt_fact("ended_opacity", mii->set_opacity(lt_mod, glass, 1.0f) == LUMA_E_HANDLE);
        break;
    default:
        break;
    }
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 1, int32_t) == 0) {
        step(LUMA_ARG(call, 2, int32_t) - 4800);
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(mii, LUMA_MII_NAME, "1.2"),
    LUMA_SERVICE(view, "draw.view", "1.0"),
    LUMA_SERVICE(model, "content.model", "1.0"),
    LUMA_FUNCTION(f_player, "MarioAccess::getPlayerActor", "MarioActor *()"),
    LUMA_FIELD(position_at, "LiveActor.mPosition", "Vec3f"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
