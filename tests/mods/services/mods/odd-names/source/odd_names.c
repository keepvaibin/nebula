/* What ended the game once (every-call found all three): a name the game's files know but that is no model, drawn or put
   on an actor; the main camera on each actor of the scene, those with no model too; and a screen opened by a name that is
   no screen, or by the name of a screen whose model was loaded before. */
#include "../../../../src/loader/lt.h"
#include <luma_content_model.h>
#include <luma_draw.h>
#include <luma_draw_view.h>
#include <luma_inspect.h>
#include <luma_time.h>
#include <luma_ui.h>

static const LumaTimeService* s_time;
static const LumaDrawService* s_draw;
static const LumaDrawViewService* s_view;
static const LumaContentModelService* s_model;
static const LumaInspectService* s_inspect;
static const LumaUiService* s_ui;

/* A menu's layout twice, folders of archives, data with no model in it, a path into the files. */
static const char* const names[] = {"PauseMenu", "CounterLife", ".", "..", "/", "Luma", "ObjectData", "LightData", "NPCData", "Kuribo/.", "/ObjectData/Kuribo", "NoSuchModel"};
#define NAMES (sizeof(names) / sizeof(names[0]))
/* No screens: folders, a model that is loaded, one that is not, a path into the files. */
static const char* const screens[] = {"Luma", "ObjectData", "LayoutData", "Kuribo", "Coin", "CounterLife", ".", "..", "/", "/LayoutData/PauseMenu/blyt"};
#define SCREENS (sizeof(screens) / sizeof(screens[0]))
static LumaInspectActor all[4096];
static uint32_t count;
static unsigned frames, refused, asked, drawn_ok, placed, rigged, bare;

static void drawn(void* user, const LumaDrawScreen* screen) {
    (void)user;
    (void)screen;
    static const float here[12] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0};
    if (frames < 60 || asked >= NAMES + 1) return;
    if (asked == NAMES) {
        drawn_ok = s_draw->mesh(lt_mod, "Kuribo", here, 0xFFFFFFFFu) == LUMA_OK;
    } else {
        refused += s_draw->mesh(lt_mod, names[asked], here, 0xFFFFFFFFu) == LUMA_E_NOT_FOUND;
    }
    asked++;
}

static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state != LUMA_TIME_PLAY) return;
    frames++;
    if (frames == 100) {
        for (unsigned i = 0; i < 4096; i++) all[i].size = sizeof(LumaInspectActor);
        if (s_inspect->scene_actors(lt_mod, all, 4096, &count) != LUMA_OK) count = 0;
        if (count > 4096) count = 4096;
        LumaActor actor = 0;
        for (unsigned i = 0; i < count && placed == 0; i++) {
            if (s_inspect->actor_from_handle(lt_mod, all[i].handle, &actor) != LUMA_OK) continue;
            for (unsigned k = 0; k < NAMES; k++) {
                LumaContentModel model = 0;
                if (s_model->attach(lt_mod, actor, names[k], LUMA_CONTENT_MODEL_ACTOR, 0, 0, &model) != LUMA_OK) break;
                placed++;
            }
        }
    }
    if (frames == 105) {
        LumaUiScreen screen = 0;
        LumaContentModel model = 0;
        LumaActor actor = 0;
        unsigned no_screen = 0;
        for (unsigned k = 0; k < SCREENS; k++) no_screen += s_ui->open(lt_mod, screens[k], LUMA_UI_HUD, &screen) == LUMA_E_NOT_FOUND;
        lt_fact("no_screen", no_screen);
        /* The game has a model and a screen of this name: the one loaded first is not taken for the other. */
        for (unsigned i = 0; i < count && model == 0; i++) {
            if (s_inspect->actor_from_handle(lt_mod, all[i].handle, &actor) == LUMA_OK) s_model->attach(lt_mod, actor, "DPDPointer", LUMA_CONTENT_MODEL_ACTOR, 0, 0, &model);
        }
        lt_fact("both_model", model != 0);
        lt_fact("both_screen", s_ui->open(lt_mod, "DPDPointer", LUMA_UI_HUD, &screen) == LUMA_OK);
        s_ui->close(lt_mod, screen);
    }
    /* An actor a frame: its rig is worked out in the call, and again where the frame draws. */
    if (frames > 110 && frames - 111u < count) {
        LumaActor actor = 0;
        static LumaDrawViewCamera camera;
        camera.rig = frames % 2u != 0 ? LUMA_DRAW_VIEW_RIG_FOLLOW : LUMA_DRAW_VIEW_RIG_WORLD;
        camera.fov_y = 45.0f;
        camera.offset[1] = 300.0f;
        camera.offset[2] = 900.0f;
        if (s_inspect->actor_from_handle(lt_mod, all[frames - 111u].handle, &actor) == LUMA_OK) {
            LumaContentModel model = 0;
            camera.actor = actor;
            if (s_view->main_rig(lt_mod, &camera, 0) == LUMA_OK) {
                rigged++;
                /* attach refuses an actor with no model: that is how this mod tells one. */
                if (s_model->attach(lt_mod, actor, "Kuribo", LUMA_CONTENT_MODEL_ACTOR, 0, 0, &model) != LUMA_OK) bare++;
                else s_model->detach(lt_mod, model);
            }
        }
    }
    if (frames == 115u + count) {
        s_view->main_rig(lt_mod, 0, 0);
        lt_fact("refused", refused);
        lt_fact("asked", asked);
        lt_fact("kuribo", drawn_ok);
        lt_fact("placed", placed);
        lt_fact("actors", count);
        lt_fact("rigged", rigged);
        lt_fact("bare", bare);
        lt_fact("done", 1);
    }
}

LT_START({
    s_time->on_frame(lt_mod, frame, 0);
    s_draw->at(lt_mod, LUMA_DRAW_WORLD_AFTER, drawn, 0);
})
static void stop(void) {}

static const LumaImport imports[] = {
    {LUMA_IMPORT_SERVICE, 0, LUMA_TIME_NAME, "1.0", &s_time, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, 0, LUMA_DRAW_NAME, "1.2", &s_draw, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, 0, LUMA_DRAW_VIEW_NAME, "1.1", &s_view, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, 0, LUMA_CONTENT_MODEL_NAME, "1.0", &s_model, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, 0, LUMA_INSPECT_NAME, "1.1", &s_inspect, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, 0, LUMA_UI_NAME, "1.0", &s_ui, 0, 0, 0},
};
LUMA_MOD(imports, start, stop);
