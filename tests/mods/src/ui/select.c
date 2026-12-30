/* ju-select (3819): the ui service on Star Select. ScenarioSelectLayout::control (after) opens, whenever its screen is
   not alive, the game's CoinCounter on the HUD with its Counter set to "34" and its StarPieceCounter on the pause
   layer, and once a top-right corner panel. Facts: "open", "pane", "text", "pause", "panel", "rows" (statuses),
   "opens"; before it opens again, what the ended handles give: "old_alive_status", "old_alive", "old_text". While the
   first screen has a menu, "chosen" counts the rows it takes. Run steps call MR::getRandom(0, 3800 + k):
   k 1: the HUD screen gets a menu of its one row Counter ("menu"): the presses are the menu's, not Star Select's.
   k 2: the menu taken away ("menu_off").
   k 3, in the stage: the two Star Select screens ended ("stage_alive", "stage_alive_pause" false, "stage_text",
        "stage_show" LUMA_E_HANDLE); the panel still the mod's ("panel_stays" LUMA_OK); a screen opened in the stage
        ("stage_open").
   k 4: that screen closed ("stage_close"), the panel closed ("panel_close"), closed again ("panel_close_again").
   SceneFunction::initAfterScenarioSelected, the load of the stage behind Star Select, asks for a screen once one was
   opened there: LUMA_E_BUSY ("load_open"). */
#include "../loader/lt.h"
#include <luma_ui.h>

static const LumaUiService* ui;
static LumaUiScreen hud;
static LumaUiScreen pause_screen;
static LumaUiScreen stage_screen;
static LumaUiPane counter;
static LumaUiPanel panel;
static int32_t opens;
static int32_t chosen;
static int32_t menu;

static void make_panel(void) {
    static LumaUiPanelRow rows[2];
    for (uint32_t i = 0; i < 2u; i++) {
        rows[i].size = sizeof(LumaUiPanelRow);
        rows[i].label = 0;
        rows[i].value = 0;
        rows[i].fill = 0.0f;
        rows[i].accent = 0u;
        rows[i].keys = 0;
    }
    rows[0].kind = LUMA_UI_ROW_TITLE;
    rows[0].label = "Star Select";
    rows[0].value = "1.4";
    rows[1].kind = LUMA_UI_ROW_VALUE;
    rows[1].label = "Best time";
    rows[1].value = "1:23.45";
    lt_fact("panel", ui->panel_open(lt_mod, LUMA_UI_TOP_RIGHT, &panel));
    lt_fact("rows", ui->panel_rows(lt_mod, panel, rows, 2u));
}

static int32_t on_select(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    bool alive = false;
    if (hud != 0) {
        ui->alive(lt_mod, hud, &alive);
    }
    if (!alive) {
        if (hud != 0) {
            lt_fact("old_alive_status", ui->alive(lt_mod, hud, &alive));
            lt_fact("old_alive", alive);
            lt_fact("old_text", ui->set_text(lt_mod, counter, "1"));
        }
        const int32_t status = ui->open(lt_mod, "CoinCounter", LUMA_UI_HUD, &hud);
        lt_fact("open", status);
        if (status != LUMA_OK) return 0;
        lt_fact("opens", ++opens);
        lt_fact("pane", ui->pane(lt_mod, hud, "Counter", &counter));
        lt_fact("text", ui->set_text(lt_mod, counter, "34"));
        lt_fact("pause", ui->open(lt_mod, "StarPieceCounter", LUMA_UI_PAUSE, &pause_screen));
        if (panel == 0) make_panel();
        return 0;
    }
    if (menu) {
        int32_t row = -1;
        ui->menu_chosen(lt_mod, hud, &row);
        if (row >= 0) lt_fact("chosen", ++chosen);
    }
    return 0;
}

static int32_t on_load(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    if (opens == 0) return 0;
    LumaUiScreen none = 0;
    lt_fact("load_open", ui->open(lt_mod, "CoinCounter", LUMA_UI_HUD, &none));
    return 0;
}

static int32_t trigger(LumaCall* call, void* user) {
    (void)user;
    const int32_t k = LUMA_ARG(call, 2, int32_t) - 3800;
    if (k < 1 || k > 4) return 0;
    if (k == 1) {
        LumaUiMenuRow row = {counter, true};
        lt_fact("menu", ui->menu_rows(lt_mod, hud, &row, 1u));
        menu = 1;
    }
    if (k == 2) {
        lt_fact("menu_off", ui->menu_rows(lt_mod, hud, 0, 0u));
        menu = 0;
    }
    if (k == 3) {
        bool alive = true;
        ui->alive(lt_mod, hud, &alive);
        lt_fact("stage_alive", alive);
        alive = true;
        ui->alive(lt_mod, pause_screen, &alive);
        lt_fact("stage_alive_pause", alive);
        lt_fact("stage_text", ui->set_text(lt_mod, counter, "2"));
        lt_fact("stage_show", ui->show(lt_mod, pause_screen, true));
        lt_fact("panel_stays", ui->panel_visible(lt_mod, panel, true));
        lt_fact("stage_open", ui->open(lt_mod, "CoinCounter", LUMA_UI_HUD, &stage_screen));
    }
    if (k == 4) {
        lt_fact("stage_close", ui->close(lt_mod, stage_screen));
        lt_fact("panel_close", ui->panel_close(lt_mod, panel));
        lt_fact("panel_close_again", ui->panel_close(lt_mod, panel));
    }
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(ui, LUMA_UI_NAME, "1.4"),
    LUMA_HOOK_ON("ScenarioSelectLayout::control", "void()", LUMA_AFTER, on_select),
    LUMA_HOOK_ON("SceneFunction::initAfterScenarioSelected", "void()", LUMA_AFTER, on_load),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, trigger),
};

LT_START({})
LUMA_MOD(imports, start, 0);
