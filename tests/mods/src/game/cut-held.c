/* cut-held: the step a cutscene puts its figures in place and asks for its camera has no picture of its own, for the camera
   takes that view in the next step; nor has that one, whose view is of where the camera's target stood before. From
   MR::getRandom(0, 7650) on every step paints the top left of its picture:
     red    a step that asked for a camera without blending (CameraDirector::startEvent with 0 steps) or for an overlay
            (MR::overlayWithPreviousScreen)
     blue   the step after it
     green  every other step
   and "asked" is how many steps asked so far. Red and blue are never on the screen at a cutscene's start (7215).
   MR::getRandom(0, 7651) takes Major Burrows to his next state, whose cutscene starts in the steps after.
   Where they are on the screen (7216): MR::getRandom(0, 7652) takes the main camera, so the game's cuts are below it, and
   7653 cuts the game's camera (MR::resetCameraMan) while the player steers Mario, red in that step. */
#include "../loader/lt.h"

#include <luma_draw.h>
#include <luma_draw_view.h>

static const LumaDrawService* draw;
static const LumaDrawViewService* view;
static const LumaFunction *next_state, *reset_camera;
static void* burrows;
static int on, asked, asks_now, asked_before;

static void paint(void* user, const LumaDrawScreen* screen) {
    (void)user;
    (void)screen;
    const LumaDrawRect r = {0, 0, 200, 120};
    (void)draw->rect(lt_mod, &r, asks_now ? 0xE00000FFu : asked_before ? 0x0000E0FFu : 0x00E000FFu);
    asked_before = asks_now;
    asks_now = 0;
}

static void ask(void) {
    if (on && !asks_now) {
        asks_now = 1;
        lt_fact("asked", ++asked);
    }
}

static int32_t on_start_event(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 4, int32_t) == 0) ask();
    return 0;
}

static int32_t on_overlay(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    ask();
    return 0;
}

static int32_t on_burrows(LumaCall* call, void* user) {
    (void)user;
    burrows = call->args[0];
    return 0;
}

static int32_t on_code(LumaCall* call, void* user) {
    (void)user;
    const int32_t code = LUMA_ARG(call, 2, int32_t);
    if (code == 7650) {
        on = 1;
        lt_fact("at", draw->at(lt_mod, LUMA_DRAW_HUD_AFTER, paint, 0));
    }
    if (code == 7651 && burrows != 0) {
        void* args[] = {burrows};
        next_state->invoke(args, 0);
    }
    if (code == 7652) {
        const LumaDrawViewEye eye = {{0.0f, 9000.0f, 9000.0f}, {0.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, 45.0f};
        lt_fact("eye", view->main_eye(lt_mod, &eye));
    }
    if (code == 7653) {
        void* none[] = {0};
        reset_camera->invoke(none, 0);
        ask();
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(draw, LUMA_DRAW_NAME, "1.0"),
    LUMA_SERVICE(view, LUMA_DRAW_VIEW_NAME, "1.0"),
    LUMA_FUNCTION(next_state, "Dodoryu::nextState", "void()"),
    LUMA_FUNCTION(reset_camera, "MR::resetCameraMan", "void()"),
    LUMA_HOOK_ON("Dodoryu::init", "void(const TableIter &)", LUMA_AFTER, on_burrows),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, on_code),
    LUMA_HOOK_ON("MR::overlayWithPreviousScreen", "void(u32)", LUMA_AFTER, on_overlay),
    LUMA_HOOK_ON("CameraDirector::startEvent", "void(s32, const char *, const CameraTargetArg &, s32)", LUMA_AFTER, on_start_event),
};

LT_START({})
LUMA_MOD(imports, start, 0);
