/* svc.display 1.0: a window with the game's camera whose drawing function writes to an address it may not, the 60th
   time it is called. The mod is taken out and its window closed; the game goes on. */
#include "../../../../src/loader/lt.h"
#include <luma_display.h>

static const LumaDisplayService* display;
static LumaDisplay window;
static int calls;

static void over(void* user, const LumaDisplayState* state) {
    (void)user;
    (void)state;
    if (++calls == 60) {
        lt_fact("fails", 1);
        *(volatile int*)16 = 1;
        lt_fact("survived", 1);
    }
}

static void open_window(void) {
    LumaDisplayDesc desc = {0};
    desc.size = sizeof(desc);
    desc.kind = LUMA_DISPLAY_WINDOW;
    desc.w = 640;
    desc.h = 360;
    lt_fact("open", display->open(lt_mod, &desc, 0, 0, &window));
    lt_fact("camera", display->game_camera(lt_mod, window));
    lt_fact("over", display->draw_at(lt_mod, window, LUMA_DISPLAY_OVER, over, 0));
}

static int32_t start(const LumaCore* core, const LumaMod* mod) {
    lt_core = core;
    lt_mod = mod;
    return 0;
}

static int32_t random_called(LumaCall* call, void* user) {
    (void)user;
    if (LUMA_ARG(call, 2, int32_t) == 3101) {
        open_window();
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(display, "display", "1.0"),
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, random_called),
};
LUMA_MOD(imports, start, 0);
