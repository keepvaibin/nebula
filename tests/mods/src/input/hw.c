/* 2517-hardware (contract services-input 1.6). in-hw, at the first stage frames: the seats, the calls on a computer with
   no controller of its own (the harness gives the game none), the refusals, and the motion fields injected on player 0
   read back by input.game (a frame whose world ran twice reads at rest the second time, as inject promises, so most
   frames and not every one). Keys: none is pressed (a hidden window has no keyboard; the unit test presses them). */
#include "../loader/lt.h"
#include <luma_input.h>

static const LumaInputService* input;
static const LumaInputInjectService* inject;
static LumaHandle held;
static long long frames_seen, key_down, key_pressed, motion_read;
static int32_t in_stage;

static int32_t stage(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    in_stage = 1;
    return 0;
}

static void first(void) {
    lt_fact("seats_4", input->seats(lt_mod, 4));
    lt_fact("seats_0", input->seats(lt_mod, 0) == LUMA_E_ARGUMENT);
    lt_fact("seats_5", input->seats(lt_mod, 5) == LUMA_E_ARGUMENT);
    LumaInputGame third = {.size = sizeof(LumaInputGame)};
    lt_fact("game_3", input->game(lt_mod, 3, &third));
    lt_fact("game_4", input->game(lt_mod, 4, &third) == LUMA_E_ARGUMENT);
    lt_fact("light", input->set_light(lt_mod, 0, 255, 0, 0));
    lt_fact("light_red_256", input->set_light(lt_mod, 0, 256, 0, 0) == LUMA_E_ARGUMENT);
    lt_fact("light_off", input->light_off(lt_mod, 0));
    LumaInputRumble hard = {.size = sizeof(LumaInputRumble), .low = 2.0f, .seconds = 1.0f};
    lt_fact("rumble_2", input->rumble_ex(lt_mod, 0, &hard) == LUMA_E_ARGUMENT);
    hard.low = 0.5f;
    lt_fact("rumble_ex", input->rumble_ex(lt_mod, 0, &hard));
    LumaInputMotion motion = {.size = sizeof(LumaInputMotion)};
    lt_fact("motion", input->motion(lt_mod, 0, &motion));
    LumaInputTouch touch = {.size = sizeof(LumaInputTouch)};
    lt_fact("touch", input->touch(lt_mod, 0, &touch));
    LumaInputController pad = {.size = sizeof(LumaInputController)};
    lt_fact("info", input->controller_info(lt_mod, 0, &pad));
    LumaInputKey key = {.size = sizeof(LumaInputKey)};
    lt_fact("key_unknown", input->key_state(lt_mod, "NoSuchKey", &key) == LUMA_E_NOT_FOUND);
    lt_fact("key_null", input->key_state(lt_mod, 0, &key) == LUMA_E_ARGUMENT);
    lt_fact("key_first", input->key_state(lt_mod, "F2", &key));
    lt_fact("inject_begin", inject->begin(lt_mod, 0, &held));
}

static int32_t every_frame(LumaCall* call, void* user) {
    (void)call;
    (void)user;
    if (!in_stage) return 0;
    frames_seen++;
    if (frames_seen == 1) first();
    LumaInputKey key = {.size = sizeof(LumaInputKey)};
    if (input->key_state(lt_mod, "F2", &key) == LUMA_OK) {
        key_down += key.down;
        key_pressed += key.just_pressed;
    }
    if (frames_seen >= 2 && frames_seen <= 60) {
        LumaInputGame tilted = {.size = sizeof(LumaInputGame)};
        tilted.motion = LUMA_INPUT_MOTION_TILT | LUMA_INPUT_MOTION_DISTANCE;
        tilted.tilt[0] = 0.6f;
        tilted.tilt[2] = 0.8f;
        tilted.distance = 3.5f;
        inject->set(lt_mod, held, &tilted);
    }
    if (frames_seen >= 4 && frames_seen <= 60) {
        LumaInputGame g = {.size = sizeof(LumaInputGame)};
        if (input->game(lt_mod, 0, &g) == LUMA_OK && g.injected && (g.motion & LUMA_INPUT_MOTION_TILT) != 0 &&
            g.tilt[0] > 0.59f && g.tilt[0] < 0.61f && g.distance > 3.4f && g.distance < 3.6f) {
            motion_read++;
        }
    }
    if (frames_seen == 100) lt_fact("key_later", input->key_state(lt_mod, "F2", &key));
    if (frames_seen == 61) lt_fact("end", inject->end(lt_mod, held));
    if (frames_seen == 200) {
        lt_fact("motion_read", motion_read);
        lt_fact("key_down_frames", key_down);
        (void)key_pressed;
    }
    return 0;
}

static const LumaImport imports[] = {
    LUMA_SERVICE(input, LUMA_INPUT_NAME, "1.6"),
    LUMA_SERVICE(inject, LUMA_INPUT_INJECT_NAME, "1.0"),
    LUMA_HOOK_ON("MarioActor::movement", "void()", LUMA_BEFORE, every_frame),
    LUMA_HOOK_ON("MarioActor::movement", "void()", LUMA_AFTER, stage),
};

LT_START({})
LUMA_MOD(imports, start, 0);
