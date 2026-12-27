/* J's ui 1.5 conformance mods, one case each (-DCASE=n). Run steps call MR::getRandom(0, 3900 + k) and the hook gives 1.
   CASE 1 (ju-toast):
     k 1: toasts refused (null and "" title, seconds 0, 16 and NaN, a title that is not UTF-8, an icon never given);
          eight taken, one of them with an icon and a title and body too long for their room; the ninth LUMA_E_LIMIT.
     k 2: the HUD: a part outside the enum refused ("bad_part"), every part hidden ("hide_all").
     k 3: the health wheel and the Star Bit counter shown again ("show_two").
     k 4: the CoinCounter layout opened; a picture of the mod's in its first picture pane ("set_texture"); a text pane
          and an ended handle refused.
     k 5: the layout's own picture back ("unset_texture"), then set again and left to the mod's stop.
     k 6: a corner panel with pad inputs and chords ("chord_rows"); a chord of five and a lone bare name refused.
   CASE 3 (ju-toast-title): a toast at start, before any scene: it shows on the title screen.
   CASE 4 (ju-toast-warp): k 1: a toast of 15 s and a warp to the Observatory: the toast goes on over the new stage.
   CASE 2 (ju-toast-b): start: the mod hides the lives counter; k 1: three toasts, between ju-toast's. */
#include "../loader/lt.h"
#include <luma_draw.h>
#include <luma_game.h>
#include <luma_ui.h>

static const LumaUiService* ui;
static const LumaDrawService* draw;
#if CASE == 4
static const LumaGameService* game;
#endif

#ifndef CASE
#error CASE
#endif

#if CASE == 1
static LumaDrawTexture checker;
static LumaUiScreen screen;
static LumaUiPane picture;
static uint32_t pixels[32 * 32];

static void make_checker(void) {
    for (uint32_t y = 0; y < 32u; y++) {
        for (uint32_t x = 0; x < 32u; x++) {
            pixels[y * 32u + x] = ((x / 8u + y / 8u) & 1u) != 0u ? 0xFF00D0FFu : 0xFF20E020u;
        }
    }
    lt_fact("checker", draw->texture_from_pixels(lt_mod, 32u, 32u, pixels, 0u, &checker));
}
#endif

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 3900;
    if (k < 1 || k > 6) return 0;
#if CASE == 1
    if (k == 1) {
        make_checker();
        lt_fact("null_title", ui->toast(lt_mod, 0, "b", 0, 3.0f));
        lt_fact("empty_title", ui->toast(lt_mod, "", "b", 0, 3.0f));
        lt_fact("zero_seconds", ui->toast(lt_mod, "t", "b", 0, 0.0f));
        lt_fact("long_seconds", ui->toast(lt_mod, "t", "b", 0, 16.0f));
        lt_fact("nan_seconds", ui->toast(lt_mod, "t", "b", 0, __builtin_nanf("")));
        lt_fact("not_utf8", ui->toast(lt_mod, "\xff\xfe", "b", 0, 3.0f));
        lt_fact("bad_icon", ui->toast(lt_mod, "t", "b", 999999u, 3.0f));
        lt_fact("a1", ui->toast(lt_mod, "Lap saved", "Comet Sprint: 41.20 s, your best by 1.36 s.", checker, 4.0f));
        lt_fact("a2", ui->toast(lt_mod, "A title that goes on far past the sixty four units a banner keeps for its title",
                                "A body that goes on and on, long enough that it cannot be set in three lines at this width, "
                                "so its end is cut with an ellipsis where the third line ends, and then there is still more "
                                "of it that the player never sees at all.",
                                0, 4.0f));
        lt_fact("a3", ui->toast(lt_mod, "No body", 0, 0, 4.0f));
        static const char* const more[5] = {"A4", "A5", "A6", "A7", "A8"};
        static const char* const keys[5] = {"a4", "a5", "a6", "a7", "a8"};
        for (uint32_t i = 0; i < 5u; i++) {
            lt_fact(keys[i], ui->toast(lt_mod, more[i], "Waits its turn.", 0, 2.0f));
        }
        lt_fact("ninth", ui->toast(lt_mod, "A9", "", 0, 2.0f));
        /* The toast keeps its icon once the mod frees it. */
        lt_fact("free_icon", draw->texture_free(lt_mod, checker));
        make_checker();
    }
    if (k == 2) {
        lt_fact("bad_part", ui->set_vanilla_hud_visible(lt_mod, 99u, false));
        lt_fact("hide_all", ui->set_vanilla_hud_visible(lt_mod, LUMA_UI_HUD_ALL, false));
    }
    if (k == 3) {
        lt_fact("show_health", ui->set_vanilla_hud_visible(lt_mod, LUMA_UI_HUD_HEALTH, true));
        lt_fact("show_bits", ui->set_vanilla_hud_visible(lt_mod, LUMA_UI_HUD_STAR_BITS, true));
    }
    if (k == 4) {
        if (checker == 0) make_checker();
        lt_fact("open", ui->open(lt_mod, "CoinCounter", LUMA_UI_HUD, &screen));
        static const char* const names[6] = {"PicCoin", "PicTCoin", "PicCoinIcon", "PicIcon", "PicCoin00", "Coin"};
        int32_t found = -1;
        for (uint32_t i = 0; i < 6u && found < 0; i++) {
            if (ui->pane(lt_mod, screen, names[i], &picture) == LUMA_OK
                && ui->set_pane_texture(lt_mod, picture, checker) == LUMA_OK) {
                found = (int32_t)i;
            }
        }
        lt_fact("set_texture", found >= 0 ? 1 : 0);
        LumaUiPane text = 0;
        lt_fact("text_pane", ui->pane(lt_mod, screen, "Counter", &text));
        lt_fact("on_text_pane", ui->set_pane_texture(lt_mod, text, checker));
        lt_fact("ended_pane", ui->set_pane_texture(lt_mod, 999999u, checker));
        lt_fact("bad_texture", ui->set_pane_texture(lt_mod, picture, 999999u));
    }
    if (k == 5) {
        lt_fact("unset_texture", ui->set_pane_texture(lt_mod, picture, 0));
        lt_fact("set_again", ui->set_pane_texture(lt_mod, picture, checker));
    }
    if (k == 6) {
        LumaUiPanel panel = 0;
        LumaUiPanelRow rows[3];
        for (uint32_t i = 0; i < 3u; i++) {
            rows[i].size = sizeof(LumaUiPanelRow);
            rows[i].kind = LUMA_UI_ROW_KEYS;
            rows[i].value = 0;
            rows[i].fill = 0.0f;
            rows[i].accent = 0u;
        }
        rows[0].label = "Jump";
        rows[0].keys = "pad:a";
        rows[1].label = "Reset";
        rows[1].keys = "minus+plus";
        rows[2].label = "Save spot";
        rows[2].keys = "key:lctrl+key:f5";
        lt_fact("panel", ui->panel_open(lt_mod, LUMA_UI_BOTTOM_RIGHT, &panel));
        lt_fact("chord_rows", ui->panel_rows(lt_mod, panel, rows, 3u));
        LumaUiPanelRow bad = rows[0];
        bad.keys = "a+b+c+z+plus";
        lt_fact("five_parts", ui->panel_rows(lt_mod, panel, &bad, 1u));
        bad.keys = "plus";
        lt_fact("bare_alone", ui->panel_rows(lt_mod, panel, &bad, 1u));
    }
#elif CASE == 4
    if (k == 1) {
        lt_fact("kept", ui->toast(lt_mod, "Still here", "Posted before the stage was left.", 0, 15.0f));
        lt_fact("warp", game->warp(lt_mod, "AstroGalaxy", 1, 0));
    }
#elif CASE == 2
    if (k == 1) {
        lt_fact("b1", ui->toast(lt_mod, "B1", "From the second mod.", 0, 2.0f));
        lt_fact("b2", ui->toast(lt_mod, "B2", "From the second mod.", 0, 2.0f));
        lt_fact("b3", ui->toast(lt_mod, "B3", "From the second mod.", 0, 2.0f));
    }
#endif
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ui, LUMA_UI_NAME, "1.5"),
    LUMA_SERVICE(draw, LUMA_DRAW_NAME, "1.0"),
#if CASE == 4
    LUMA_SERVICE(game, LUMA_GAME_NAME, "1.2"),
#endif
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

#if CASE == 1 || CASE == 4
LT_START({})
#elif CASE == 3
LT_START(lt_fact("title", ui->toast(lt_mod, "Welcome back", "A banner over the title screen.", 0, 15.0f)))
#else
LT_START(lt_fact("hide_lives", ui->set_vanilla_hud_visible(lt_mod, LUMA_UI_HUD_LIVES, false)))
#endif
LUMA_MOD(imports, start, 0);
