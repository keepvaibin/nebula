/* ju-panels (3818, ui 1.4): corner panels and the title badge. Run steps call MR::getRandom(0, 3800 + k) and the hook
   gives 1.
   k 1: a top-right panel ("open_tr") with six rows, one of each kind ("rows"); a second top-right one refused,
        LUMA_E_LIMIT ("second_tr"); a bottom-left one ("open_bl", empty); a corner outside the enum and a null out
        refused ("bad_corner", "null_out"); the badge "MODDED" in cyan ("badge").
   k 2: refused, each LUMA_E_ARGUMENT and nothing changed: 25 rows ("too_many"), null rows with a count ("null_rows"),
        a row of 8 bytes ("small_row"), a kind past the enum ("bad_kind"), a NaN fill ("nan_fill"), keys not of the
        form ("bad_keys", "upper_keys"), a badge with a line break ("badge_break"), a null badge ("badge_null"), a badge
        of 65 units ("badge_long"); a handle never given: LUMA_E_HANDLE ("unknown"); the bottom-left panel hidden and
        shown again ("hide", "show"); 0 rows empties the top-right one and its six come back ("empty", "again").
   k 3: the top-right panel closed ("close"), closed again LUMA_E_HANDLE ("close_again"); the badge taken away
        ("badge_off"). The bottom-left panel stays until the mod's end. */
#include "../loader/lt.h"
#include <luma_ui.h>

static const LumaUiService* ui;
static LumaUiPanel top_right;
static LumaUiPanel bottom_left;

static LumaUiPanelRow rows[6];

static void make_rows(void) {
    for (uint32_t i = 0; i < 6u; i++) {
        rows[i].size = sizeof(LumaUiPanelRow);
        rows[i].label = 0;
        rows[i].value = 0;
        rows[i].fill = 0.0f;
        rows[i].accent = 0u;
        rows[i].keys = 0;
    }
    rows[0].kind = LUMA_UI_ROW_TITLE;
    rows[0].label = "Speedrun";
    rows[0].value = "12.30";
    rows[1].kind = LUMA_UI_ROW_VALUE;
    rows[1].label = "Stars";
    rows[1].value = "42";
    rows[2].kind = LUMA_UI_ROW_BAR;
    rows[2].label = "Boost";
    rows[2].value = "60%";
    rows[2].fill = 0.6f;
    rows[3].kind = LUMA_UI_ROW_SEPARATOR;
    rows[4].kind = LUMA_UI_ROW_KEYS;
    rows[4].label = "Reset";
    rows[4].keys = "key:f5,mouse:middle";
    rows[5].kind = LUMA_UI_ROW_TEXT;
    rows[5].label = "Hold B to dash";
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 3800;
    if (k < 18 || k > 20) return 0;
    if (k == 18) {
        make_rows();
        lt_fact("open_tr", ui->panel_open(lt_mod, LUMA_UI_TOP_RIGHT, &top_right));
        lt_fact("rows", ui->panel_rows(lt_mod, top_right, rows, 6u));
        LumaUiPanel second = 0;
        lt_fact("second_tr", ui->panel_open(lt_mod, LUMA_UI_TOP_RIGHT, &second));
        lt_fact("open_bl", ui->panel_open(lt_mod, LUMA_UI_BOTTOM_LEFT, &bottom_left));
        LumaUiPanel bad = 0;
        lt_fact("bad_corner", ui->panel_open(lt_mod, (LumaUiCorner)7, &bad));
        lt_fact("null_out", ui->panel_open(lt_mod, LUMA_UI_BOTTOM_RIGHT, 0));
        lt_fact("badge", ui->set_title_badge(lt_mod, "MODDED", 0x4FD8FFFFu));
    }
    if (k == 19) {
        LumaUiPanelRow many[25];
        for (uint32_t i = 0; i < 25u; i++) {
            many[i] = rows[1];
        }
        lt_fact("too_many", ui->panel_rows(lt_mod, top_right, many, 25u));
        lt_fact("null_rows", ui->panel_rows(lt_mod, top_right, 0, 1u));
        LumaUiPanelRow one = rows[1];
        one.size = 8u;
        lt_fact("small_row", ui->panel_rows(lt_mod, top_right, &one, 1u));
        one = rows[1];
        one.kind = (LumaUiRowKind)9;
        lt_fact("bad_kind", ui->panel_rows(lt_mod, top_right, &one, 1u));
        one = rows[2];
        one.fill = __builtin_nanf("");
        lt_fact("nan_fill", ui->panel_rows(lt_mod, top_right, &one, 1u));
        one = rows[4];
        one.keys = "bogus";
        lt_fact("bad_keys", ui->panel_rows(lt_mod, top_right, &one, 1u));
        one.keys = "key:F5";
        lt_fact("upper_keys", ui->panel_rows(lt_mod, top_right, &one, 1u));
        lt_fact("badge_break", ui->set_title_badge(lt_mod, "two\nlines", 0u));
        lt_fact("badge_null", ui->set_title_badge(lt_mod, 0, 0u));
        char longest[66];
        for (uint32_t i = 0; i < 65u; i++) {
            longest[i] = 'x';
        }
        longest[65] = 0;
        lt_fact("badge_long", ui->set_title_badge(lt_mod, longest, 0u));
        lt_fact("unknown", ui->panel_visible(lt_mod, 999999u, false));
        lt_fact("hide", ui->panel_visible(lt_mod, bottom_left, false));
        lt_fact("show", ui->panel_visible(lt_mod, bottom_left, true));
        lt_fact("empty", ui->panel_rows(lt_mod, top_right, 0, 0u));
        lt_fact("again", ui->panel_rows(lt_mod, top_right, rows, 6u));
    }
    if (k == 20) {
        lt_fact("close", ui->panel_close(lt_mod, top_right));
        lt_fact("close_again", ui->panel_close(lt_mod, top_right));
        lt_fact("badge_off", ui->set_title_badge(lt_mod, "", 0u));
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ui, LUMA_UI_NAME, "1.4"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
