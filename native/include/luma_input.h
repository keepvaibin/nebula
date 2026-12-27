/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's input services (docs/modding/reference/services/input.md).

   `input` 1.4, no permission: LUMA_SERVICE(slot, "input", "1.4").
   - The mod's own actions (1.0), which the player binds in Controls. An action is a `key` option of the mod's
     luma.json (luma-format revision 5): its `key` is the action's id, its `name` what Controls shows, its `default`
     the game control it follows until the player binds it (one of input_bindings.cpp's kTargetIds: "c" follows the
     game's C wherever the player has put it). The bindings live only in the game's settings (`modbind.` lines), kept
     while the mod is off or removed.
   - What the game gets from a player's controller this frame, the kind of device the player uses and an event when
     it changes, text typed with the system keyboard, and rumble (1.1).
   - What aims the main player's pointer (1.2).
   - The actions of a mod that needs this one, found by their ids (1.3).
   - A first-person look (1.4): the window holds the mouse, every pointer source turns the view, the pointer stays at
     the picture's middle.
   - The mouse itself, its wheel, and the game's controls held at rest while a mod's own controls play (1.5).

   `input.inject` 1.0, permission "input.inject" (the Mods page says the mod moves the player): the mod supplies a
   player's controller.

   `input.dev` 1.0, permission "input.devices": the computer's HID devices, listed and read raw. */
#ifndef LUMA_INPUT_H
#define LUMA_INPUT_H

#include <stdint.h>

#include "luma_services.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_INPUT_NAME "input"
#define LUMA_INPUT_MAJOR 1u
#define LUMA_INPUT_MINOR 6u

/* The most actions one mod has (its key options; luma-format allows 64 options of every kind). */
#define LUMA_INPUT_ACTIONS_MOST 64u
/* The players a call names: 0 the main player, 1 the co-star (the second player's pointer), and from 1.6 players 2
   and 3, the third and fourth controllers (seats). A mod built for 1.5 or earlier knew 2. */
#define LUMA_INPUT_PLAYERS 4u
/* The longest text a text request takes, in code points. */
#define LUMA_INPUT_TEXT_MOST 4096u

/* A controller port (1.2; LUMA_INPUT_PLAYERS of them). 4 bytes, a C enum. */
typedef enum LumaInputPad {
    LUMA_INPUT_PAD_MAIN = 0,   /* the main player's */
    LUMA_INPUT_PAD_CO_STAR = 1, /* the co-star's, the second controller */
    LUMA_INPUT_PAD_THIRD = 2,   /* 1.6: the third controller (seats) */
    LUMA_INPUT_PAD_FOURTH = 3   /* 1.6: the fourth */
} LumaInputPad;

/* What aims a player's pointer (1.2, pointer_source). */
typedef enum LumaInputPointerSource {
    LUMA_INPUT_POINTER_SOURCE_PLAYER = 0,   /* the player's own controls: the source that moved last (the default) */
    LUMA_INPUT_POINTER_SOURCE_INFRARED = 1, /* a Wii Remote's camera, as the player aims it */
    LUMA_INPUT_POINTER_SOURCE_GYRO = 2,     /* a controller's gyro, turned `sensitivity` times as far as the setting */
    LUMA_INPUT_POINTER_SOURCE_MOUSE = 3,    /* the mouse, where it points on the picture */
    LUMA_INPUT_POINTER_SOURCE_STICK = 4     /* the pointer stick (the right stick, as bound in Controls) */
} LumaInputPointerSource;

/* One of the mod's actions, as `action` gives it. Never 0; the same for the session. */
typedef LumaHandle LumaInputAction;

/* An action this game frame. `pressed` and `released` hold for the one frame the action went down or up; a press and
   a release inside one frame give both, with `down` as the frame ends. */
typedef struct LumaInputState {
    uint32_t size;     /* sizeof(LumaInputState) as the mod was built */
    uint8_t down;      /* 1 while held */
    uint8_t pressed;   /* 1 the frame it went down */
    uint8_t released;  /* 1 the frame it went up */
    uint8_t bound;     /* 1: the player bound it in Controls; 0: it follows its game control */
    float value;       /* 0 to 1: a trigger or stick bound to it pressed this far; 1 or 0 for a key or button */
    uint64_t frames;   /* game frames it has been down (0 while up) */
} LumaInputState;      /* 1.0: 24 bytes */

/* The game's buttons, as LumaInputGame.buttons holds them (the Wii Remote's and the Nunchuk's). */
enum {
    LUMA_INPUT_BUTTON_A = 1u << 0,
    LUMA_INPUT_BUTTON_B = 1u << 1,
    LUMA_INPUT_BUTTON_1 = 1u << 2,
    LUMA_INPUT_BUTTON_2 = 1u << 3,
    LUMA_INPUT_BUTTON_PLUS = 1u << 4,
    LUMA_INPUT_BUTTON_MINUS = 1u << 5,
    LUMA_INPUT_BUTTON_HOME = 1u << 6,
    LUMA_INPUT_BUTTON_UP = 1u << 7,
    LUMA_INPUT_BUTTON_DOWN = 1u << 8,
    LUMA_INPUT_BUTTON_LEFT = 1u << 9,
    LUMA_INPUT_BUTTON_RIGHT = 1u << 10,
    LUMA_INPUT_BUTTON_C = 1u << 11,
    LUMA_INPUT_BUTTON_Z = 1u << 12,
    LUMA_INPUT_BUTTONS_ALL = (1u << 13) - 1u
};

/* The kind of device a player plays with. */
enum {
    LUMA_INPUT_DEVICE_NONE = 0,         /* nobody plays this player, or the host samples no controls */
    LUMA_INPUT_DEVICE_KEYBOARD_MOUSE = 1,
    LUMA_INPUT_DEVICE_PAD = 2,          /* a controller: Xbox, PlayStation, Switch, Steam, a generic pad */
    LUMA_INPUT_DEVICE_TOUCH = 3,        /* a phone's on-screen controls */
    LUMA_INPUT_DEVICE_MOTION = 4        /* a Wii Remote */
};

/* 1.6. Which motion fields hold a value (bits). */
enum {
    LUMA_INPUT_MOTION_TILT = 1u << 0,
    LUMA_INPUT_MOTION_ROLL = 1u << 1,
    LUMA_INPUT_MOTION_DISTANCE = 1u << 2,
    LUMA_INPUT_MOTION_GYRO = 1u << 3,  /* motion only: LumaInputMotion.gyro */
    LUMA_INPUT_MOTION_ACCEL = 1u << 4  /* motion only: LumaInputMotion.accel */
};

/* A player's controller in one game frame, as the game reads it. */
typedef struct LumaInputGame {
    uint32_t size;          /* sizeof(LumaInputGame) as the mod was built */
    uint32_t buttons;       /* LUMA_INPUT_BUTTON_* held */
    float stick_x;          /* the move stick, -1 to 1: right */
    float stick_y;          /* -1 to 1: up */
    float pointer_x;        /* where the player points, -1 to 1 across the picture: right (pointer_on) */
    float pointer_y;        /* -1 to 1: down */
    uint8_t pointer_on;     /* 1: the player points at the picture */
    uint8_t shake;          /* 1: a spin this read (a shake of either hand) */
    uint8_t device;         /* LUMA_INPUT_DEVICE_*; read only (inject ignores it) */
    uint8_t injected;       /* 1: a mod supplied it (input.inject); read only */
    /* 1.6. */
    uint32_t motion;        /* LUMA_INPUT_MOTION_*: which of the fields below hold a measure (inject: which to use) */
    float tilt[3];          /* TILT: the main hand's lean from the player's neutral, a direction: right, forward, upright;
                               (0, 0, 1) at rest. Star Ball and Manta Ray riding read it */
    float sub_tilt[3];      /* TILT: the sub hand's */
    float roll[2];          /* ROLL: the pointer's roll as the screen sees it, a unit vector, (1, 0) level */
    float distance;         /* DISTANCE: from the screen, in sensor bar widths */
} LumaInputGame;            /* 1.1: 28 bytes; 1.6: 68 bytes */

/* 1.4. The main player's look in one game frame (look). */
typedef struct LumaInputLook {
    uint32_t size;     /* sizeof(LumaInputLook) as the mod was built */
    float yaw;         /* radians turned right this frame (left negative), times the asking mod's look scale (1: none) */
    float pitch;       /* radians it turned up (down negative) */
    uint32_t on;       /* 1: the look holds the controls this frame (look_mode on, in play, the window in front, no menu) */
    uint32_t device;   /* LUMA_INPUT_DEVICE_* that turned it last; 0 before any */
} LumaInputLook;       /* 1.4: 20 bytes */

/* 1.5. The mouse in one frame (mouse_state). */
typedef struct LumaInputMouse {
    uint32_t size;        /* sizeof(LumaInputMouse) as the mod was built */
    float x, y;           /* the cursor in layout units: the 16:9 screen space ui uses (0 to 1216 across, 0 to 684
                             down at 16:9; wider windows widen it as ui does) */
    float dx, dy;         /* window pixels it moved this frame */
    uint32_t buttons;     /* LUMA_INPUT_MOUSE_* held, a bit each */
    uint32_t over_window; /* 1: the cursor is over the game's picture */
} LumaInputMouse;         /* 1.5: 28 bytes */
enum {
    LUMA_INPUT_MOUSE_LEFT = 1u << 0,
    LUMA_INPUT_MOUSE_RIGHT = 1u << 1,
    LUMA_INPUT_MOUSE_MIDDLE = 1u << 2,
    LUMA_INPUT_MOUSE_X1 = 1u << 3,
    LUMA_INPUT_MOUSE_X2 = 1u << 4
};

/* What a text request takes. */
enum {
    LUMA_INPUT_TEXT_ANY = 0,
    LUMA_INPUT_TEXT_NUMBER = 1, /* digits, one leading minus and one point */
    LUMA_INPUT_TEXT_NAME = 2    /* no line breaks, no tabs, no control characters (a file or a player's name) */
};
typedef struct LumaInputTextRequest {
    uint32_t size;          /* sizeof(LumaInputTextRequest) as the mod was built */
    uint32_t kind;          /* LUMA_INPUT_TEXT_* */
    uint32_t max_length;    /* code points, 1 to LUMA_INPUT_TEXT_MOST */
    uint32_t reserved;
    const char* initial;    /* UTF-8 the field starts with (cut to max_length); null: empty */
} LumaInputTextRequest;     /* 1.1: 24 bytes */

/* The input events (LumaEvent.kind). */
enum {
    /* A player's device kind changed (watch_device): `value` the new LUMA_INPUT_DEVICE_*, `flags` the player. */
    LUMA_INPUT_EVENT_DEVICE = 1,
    /* A text request ended (text_request), `handle` the request: status LUMA_OK with `data` the UTF-8 text (no 0 at
       its end; `data_size` its bytes, `value` its code points), or LUMA_E_CANCELLED (the player cancelled it, the mod
       did, another request took the keyboard, or the window lost the keyboard) with no data. */
    LUMA_INPUT_EVENT_TEXT = 2,
    /* A raw report from an open device (input.dev open): `handle` the device, `data` the report as the device sent it
       (its report id first), `value` the reports dropped before it (0 normally), `flags` 1 when it was cut to
       LUMA_INPUT_REPORT_MOST; or status LUMA_E_CLOSED once when the device went away (no event after). */
    LUMA_INPUT_EVENT_REPORT = 3
};

/* 1.6. Rumble with each motor on its own (rumble_ex). */
typedef struct LumaInputRumble {
    uint32_t size;  /* sizeof(LumaInputRumble) */
    float low;      /* 0 to 1: the low (heavy, left) motor */
    float high;     /* 0 to 1: the high (light, right) motor */
    float low_hz;   /* HD rumble only: 41 to 626; 0: 160 */
    float high_hz;  /* HD rumble only: 82 to 1252; 0: 320 */
    float seconds;  /* 0 to 10 of game time; both motors 0 stops it */
} LumaInputRumble;  /* 24 bytes */

/* 1.6. A player's motion sensors now (motion). */
typedef struct LumaInputMotion {
    uint32_t size;      /* sizeof(LumaInputMotion) */
    uint32_t has;       /* LUMA_INPUT_MOTION_* */
    float gyro[3];      /* GYRO: turn rate in radians a second: pitch (about the pad's right), yaw (about up), roll */
    float accel[3];     /* ACCEL: in g: right, up out of the face, toward the player */
    float tilt[3];      /* TILT: as LumaInputGame.tilt */
    float sub_tilt[3];  /* TILT */
    float roll[2];      /* ROLL: a Wii Remote's pointer roll */
    float distance;     /* DISTANCE: a Wii Remote's, sensor bar widths */
} LumaInputMotion;      /* 68 bytes */

/* 1.6. The touchpad of a PlayStation or Steam controller (touch). */
typedef struct LumaInputTouch {
    uint32_t size; /* sizeof(LumaInputTouch) */
    uint32_t down; /* 1: a finger is on it */
    float x, y;    /* where, 0 to 1 across it, from the left and from the top; 0 while up */
} LumaInputTouch;  /* 16 bytes */

/* 1.6. The family a controller's button pictures belong to. */
enum {
    LUMA_INPUT_ICONS_KEYBOARD = 0,
    LUMA_INPUT_ICONS_XBOX = 1,
    LUMA_INPUT_ICONS_SWITCH = 2,
    LUMA_INPUT_ICONS_PLAYSTATION = 3,
    LUMA_INPUT_ICONS_STEAM = 4,
    LUMA_INPUT_ICONS_GENERIC = 5
};
/* 1.6. What a controller has (bits). */
enum {
    LUMA_INPUT_CAN_RUMBLE = 1u << 0,
    LUMA_INPUT_CAN_HD_RUMBLE = 1u << 1, /* rumble_ex's frequencies reach it */
    LUMA_INPUT_CAN_LIGHT = 1u << 2,     /* set_light reaches it */
    LUMA_INPUT_CAN_GYRO = 1u << 3,
    LUMA_INPUT_CAN_TOUCH = 1u << 4
};
#define LUMA_INPUT_MODEL_MOST 64u
/* 1.6. A player's controller (controller_info). */
typedef struct LumaInputController {
    uint32_t size;         /* sizeof(LumaInputController) */
    uint32_t icons;        /* LUMA_INPUT_ICONS_* */
    uint32_t capabilities; /* LUMA_INPUT_CAN_* */
    int32_t battery;       /* percent, 0 to 100; -1: it does not say */
    uint32_t charging;     /* 1: on its cable and charging */
    uint32_t wireless;     /* 1: Bluetooth or a radio receiver */
    char model[LUMA_INPUT_MODEL_MOST]; /* the name the system gives it, to show; its kind is `icons`. UTF-8, ends in 0 */
} LumaInputController;     /* 88 bytes */

/* 1.6. The modifiers held with a key (bits). */
enum {
    LUMA_INPUT_MOD_SHIFT = 1u << 0,
    LUMA_INPUT_MOD_CTRL = 1u << 1,
    LUMA_INPUT_MOD_ALT = 1u << 2
};

/* 1.6. A keyboard key's state (key_state). */
typedef struct LumaInputKey {
    uint32_t size;         /* sizeof(LumaInputKey) */
    uint32_t down;         /* 1: held */
    uint32_t just_pressed; /* 1: went down this game frame */
    uint32_t released;     /* 1: went up this game frame */
    uint32_t modifiers;    /* LUMA_INPUT_MOD_* held */
} LumaInputKey;            /* 20 bytes */

typedef struct LumaInputService {
    LumaServiceTable base;
    /* 1.0. Game thread. The mod's action `id` (its key option's key) into *out. LUMA_OK; LUMA_E_NOT_FOUND when the
       mod's luma.json has no key option of that key (an answer, not reported); a null id or out: LUMA_E_ARGUMENT,
       reported (Service.Argument). */
    int32_t (*action)(const LumaMod* mod, const char* id, LumaInputAction* out);
    /* 1.0. Game thread. The action's state this game frame into *out. LUMA_OK; an action that is neither this mod's nor
       one of a mod that needs it (a library reads its users' actions): LUMA_E_HANDLE, reported (Service.Handle); a null
       out: LUMA_E_ARGUMENT, a size below 1.0's: LUMA_E_ARGUMENT (Service.StructSize), both reported. While the player is in a menu of the host (Settings, the HOME menu) every
       action reads up. */
    int32_t (*read)(const LumaMod* mod, LumaInputAction action, LumaInputState* out);
    /* 1.1. Game thread. What the game got from `player`'s controller at its last read, after the player's bindings and
       any injection, into *out (`device` NONE: no device gives it, as in the headless host). LUMA_OK; LUMA_E_ABSENT
       when the game has not read that player (the co-star while nobody plays it): *out zeroed but its size; a player
       past LUMA_INPUT_PLAYERS, a null out or a size below 1.1's: LUMA_E_ARGUMENT, reported. */
    int32_t (*game)(const LumaMod* mod, uint32_t player, LumaInputGame* out);
    /* 1.1. Game thread. As `game`, but the player's own controller while a mod injects (what the player does, which
       the game does not get); the same as `game` otherwise. */
    int32_t (*game_raw)(const LumaMod* mod, uint32_t player, LumaInputGame* out);
    /* 1.1. Game thread. The kind of device `player` plays with into *out (LUMA_INPUT_DEVICE_*; NONE when nobody does or
       the host samples no controls). LUMA_OK; a bad player or a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*device)(const LumaMod* mod, uint32_t player, uint32_t* out);
    /* 1.1. Game thread. fn(user, event) at a frame's start each time a player's device kind changes
       (LUMA_INPUT_EVENT_DEVICE, the latest kind when it changed twice between frames); a null fn stops it. One watch a
       mod: a second replaces the first. LUMA_OK. */
    /* events: DEVICE(value, flags) */
    int32_t (*watch_device)(const LumaMod* mod, LumaEventFn fn, void* user);
    /* 1.1. Game thread. Opens the system keyboard (and its input method: composition, candidates) for the player to
       type; the game's controls are held while it is open (the game reads a controller at rest, every action reads
       up). The text arrives as LUMA_INPUT_EVENT_TEXT through fn when the player confirms (Enter) or cancels (Escape).
       *out: the request. LUMA_PENDING; a TEXT event follows (to fn), closed after its event. One request open at
       once in the game: a new one ends the open one CANCELLED. LUMA_E_ABSENT where the host has no text entry (see
       the contract); a null request, fn or out, a size below 1.1's, a bad kind, max_length 0 or past
       LUMA_INPUT_TEXT_MOST, or an initial that is not UTF-8: LUMA_E_ARGUMENT, reported. */
    int32_t (*text_request)(const LumaMod* mod, const LumaInputTextRequest* request, LumaEventFn fn, void* user,
                            LumaHandle* out);
    /* 1.1. Game thread. The open request's text so far (for the mod to draw the field): up to size - 1 bytes of UTF-8
       and a 0 into buffer (cut on a code point), its whole length in bytes into *length and the caret in code points
       into *caret (each may be null). LUMA_OK; a request that is not this mod's open one: LUMA_E_HANDLE, reported;
       a null buffer with size above 0: LUMA_E_ARGUMENT, reported. */
    int32_t (*text_peek)(const LumaMod* mod, LumaHandle request, char* buffer, uint32_t size, uint32_t* length,
                         uint32_t* caret);
    /* 1.1. Game thread. Ends the mod's open request: its event comes CANCELLED. LUMA_OK; one that is not its open
       one: LUMA_E_HANDLE, reported. */
    int32_t (*text_cancel)(const LumaMod* mod, LumaHandle request);
    /* 1.1. Game thread. Shakes `player`'s controller at `strength` (0 to 1) for `seconds` (at most 10) of game time,
       beside the game's own rumble (the stronger wins); a later call replaces the mod's earlier one, strength 0 stops
       it. The player's Vibration setting scales it as it does the game's. LUMA_OK; LUMA_E_ABSENT when the player's
       device has no motor (a keyboard, a phone's screen) or the host drives none; a bad player, a strength or seconds
       not a number, below 0 or past their most: LUMA_E_ARGUMENT, reported. */
    int32_t (*rumble)(const LumaMod* mod, uint32_t player, float strength, float seconds);
    /* 1.2. Game thread. What aims `pad`'s pointer from the next read: only `kind` moves it (the others are not
       read for it), until a mod sets another, LUMA_INPUT_POINTER_SOURCE_PLAYER gives it back to the player's
       controls, or the mod that set it stops. `sensitivity` (above 0, at most 8) for GYRO, else ignored. The
       player's settings (invert, speeds, recenter) still apply. LUMA_OK; LUMA_E_ABSENT when the player has no
       such device now (no Wii Remote for INFRARED, no controller with a gyro for GYRO, no mouse for MOUSE, no
       controller for STICK), or for pad 1 (the co-star's pointer follows its own controller); a pad past 1, an
       unknown kind or a GYRO sensitivity out of range: LUMA_E_ARGUMENT, reported. */
    int32_t (*pointer_source)(const LumaMod* mod, LumaInputPad pad, LumaInputPointerSource kind, float sensitivity);
    /* 1.3. Game thread. As `action`, the action `id` of the mod `of` (a mod as LumaScript's caller() gives it: its
       LumaMod pointer as a number), so a library starts what a mod using it defines by that mod's own keys; `read`
       reads it. `of` must be running and be `mod` itself or name `mod` in its luma.json `needs`. LUMA_OK;
       LUMA_E_NOT_FOUND when `of` has no key option of that key (an answer, not reported); any other `of`:
       LUMA_E_DENIED, reported (Mods.KitNotNeeded); a null id or out: LUMA_E_ARGUMENT, reported. */
    int32_t (*user_action)(const LumaMod* mod, uint64_t of, const char* id, LumaInputAction* out);
    /* 1.4. Game thread. A first-person look for `pad` (LUMA_INPUT_PAD_MAIN) on (`on` 1) or off (0). While on and the game
       is in play with its window in front and no menu over it (a pause, the HOME menu, the settings, text being typed):
       - the window holds the mouse: its cursor hidden and kept inside, its moves turning the view by their own counts;
       - the pointer stick and the pointer keys turn it at the player's pointer speed, a controller's gyro (when it
         points) as far as the controller turns, a controller's touch surface and a phone's finger by their travel;
       - the pointer stays at the picture's middle: the game's pointer is the crosshair (Star Bits are aimed by looking).
       A menu or the window losing focus gives the mouse back until play resumes. `scale` (above 0, at most 8) times
       every turn the mod reads: a mod's sensitivity option. Each mod's on is kept: the newest holds, and its off or
       its mod's end gives the look to the mod on before it. LUMA_OK; a pad other than LUMA_INPUT_PAD_MAIN, a scale out
       of range with on: LUMA_E_ARGUMENT, reported; no memory: LUMA_E_MEMORY. */
    int32_t (*look_mode)(const LumaMod* mod, LumaInputPad pad, int32_t on, float scale);
    /* 1.4. Game thread. The main player's look this game frame (the turn the game's read of the controller carries):
       LUMA_OK and *out; yaw and pitch 0 while no look is on or nothing turned it. A pad other than LUMA_INPUT_PAD_MAIN,
       a null out: LUMA_E_ARGUMENT, reported; an out smaller than 1.4's: LUMA_E_ARGUMENT, reported (Service.StructSize). */
    int32_t (*look)(const LumaMod* mod, LumaInputPad pad, LumaInputLook* out);
    /* 1.5. Game thread. The mouse wheel's notches this frame into *out, up and away positive (a touchpad's scroll in
       notches, fractions kept). 0 on a device without a mouse, or while a host menu is open. LUMA_OK; a null out:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*mouse_wheel)(const LumaMod* mod, float* out);
    /* 1.5. Game thread. The mouse this frame into *out. LUMA_OK; a device without a mouse: LUMA_E_ABSENT (an answer,
       not reported); a null out, an out smaller than 1.5's: LUMA_E_ARGUMENT, reported (Service.StructSize). Buttons
       read 0 while a host menu is open. */
    int32_t (*mouse_state)(const LumaMod* mod, LumaInputMouse* out);
    /* 1.5. Game thread. `on` 1: the game (Mario, the camera, the game's menus) reads a controller at rest while this
       mod's own actions, game_raw, the mouse and look keep reading the player; 0 lets go. Each mod's on is kept: the
       newest holds, and its off or its mod's end gives it to the mod on before it (as look_mode). Let go while
       Settings or the HOME menu is open, held again after. LUMA_OK; `on` other than 0 or 1: LUMA_E_ARGUMENT,
       reported. */
    int32_t (*capture_game_input)(const LumaMod* mod, int32_t on);
    /* 1.6. Game thread. How many players have a controller of their own: 1 (as without a mod: every controller drives
       player 0, co-star mode's aside) to 4. With 2 or more, the controllers attached after the first become players 1,
       2, 3 and stop driving player 0; read them with game(1..3) and drive extra players with player.set_input. The
       newest mod's number holds; 1, or its mod's end, gives it back to the mod before it. LUMA_OK; 0 or above 4:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*seats)(const LumaMod* mod, uint32_t players);
    /* 1.6. Game thread. The colour of the light bar of `player`'s controller (a DualSense's or DualShock 4's), each 0
       to 255, until light_off or the mod's end; the newest mod's colour holds. It shows while Nebula is in front.
       LUMA_OK; a controller without a light: LUMA_E_ABSENT (an answer; the colour is kept for one that has it); a
       player of LUMA_INPUT_PLAYERS or more, a colour above 255: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_light)(const LumaMod* mod, uint32_t player, uint32_t red, uint32_t green, uint32_t blue);
    /* 1.6. Game thread. `player`'s light is the game's again. LUMA_OK. */
    int32_t (*light_off)(const LumaMod* mod, uint32_t player);
    /* 1.6. Game thread. As rumble, with the two motors (and HD rumble's frequencies) apart. It plays beside the game's
       own rumble, which stands back while this is stronger. LUMA_OK; a device without a motor: LUMA_E_ABSENT; a bad
       player, strength, frequency or time, a size below 24: LUMA_E_ARGUMENT, reported. */
    int32_t (*rumble_ex)(const LumaMod* mod, uint32_t player, const LumaInputRumble* rumble);
    /* 1.6. Game thread. `player`'s motion now. LUMA_OK; nothing to measure with: LUMA_E_ABSENT (has 0). */
    int32_t (*motion)(const LumaMod* mod, uint32_t player, LumaInputMotion* out);
    /* 1.6. Game thread. `player`'s touchpad. LUMA_OK; no controller with one: LUMA_E_ABSENT. */
    int32_t (*touch)(const LumaMod* mod, uint32_t player, LumaInputTouch* out);
    /* 1.6. Game thread. The controller `player` plays with. LUMA_OK; keyboard, touch screen or nobody: LUMA_E_ABSENT. */
    int32_t (*controller_info)(const LumaMod* mod, uint32_t player, LumaInputController* out);
    /* 1.6. Game thread. The keyboard key named `key` (the names a key option takes: "A", "F5", "Space", "LeftShift").
       While Settings or the HOME menu is open, text is being typed or Nebula is not in front, every key reads up.
       There is no history and no text. The first call asks Nebula to start reading, and can answer LUMA_E_ABSENT until
       the next frame (motion, touch and controller_info do the same). LUMA_OK; a device without a keyboard: LUMA_E_ABSENT; a name that is no key:
       LUMA_E_NOT_FOUND; a null argument or a size below 20: LUMA_E_ARGUMENT, reported. */
    int32_t (*key_state)(const LumaMod* mod, const char* key, LumaInputKey* out);
} LumaInputService;

/* ---- input.inject 1.0 (permission "input.inject") ---------------------------------------------------------------- */

#define LUMA_INPUT_INJECT_NAME "input.inject"
#define LUMA_INPUT_INJECT_MAJOR 1u
#define LUMA_INPUT_INJECT_MINOR 0u
#define LUMA_INPUT_INJECT_PERMISSION "input.inject"

/* One mod's supply of one player's controller (begin to end). */
typedef LumaHandle LumaInputInject;

typedef struct LumaInputInjectService {
    LumaServiceTable base;
    /* Game thread. From the game's next read on, the mod supplies `player`'s controller: *out the injection.
       LUMA_OK; LUMA_E_BUSY when a mod injects that player already (an answer); a bad player or a null out:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*begin)(const LumaMod* mod, uint32_t player, LumaInputInject* out);
    /* Game thread. What the game reads at its next read of that player: buttons (bits past LUMA_INPUT_BUTTONS_ALL are
       dropped), stick, pointer and shake; `device` and `injected` are not read. A read the mod set nothing for gets a
       controller at rest, not the last one (a mod that stops calling holds no button). A stick or pointer value that is
       not a number reads 0 and one past 1 reads 1, said once a call (Service.Argument), the call still LUMA_OK.
       LUMA_OK; an injection that is not this mod's open one: LUMA_E_HANDLE; a null state or a size below 1.1's
       LumaInputGame: LUMA_E_ARGUMENT; both reported. */
    int32_t (*set)(const LumaMod* mod, LumaInputInject injection, const LumaInputGame* state);
    /* Game thread. The player's own controller again from the next read. LUMA_OK; LUMA_E_HANDLE as set. A mod taken
       out ends its injections. */
    int32_t (*end)(const LumaMod* mod, LumaInputInject injection);
} LumaInputInjectService;

/* ---- input.dev 1.0 (permission "input.devices") ------------------------------------------------------------------- */

#define LUMA_INPUT_DEV_NAME "input.dev"
#define LUMA_INPUT_DEV_MAJOR 1u
#define LUMA_INPUT_DEV_MINOR 0u
#define LUMA_INPUT_DEV_PERMISSION "input.devices"
/* The most devices `list` gives and the most a mod has open. */
#define LUMA_INPUT_DEVICES_MOST 64u
#define LUMA_INPUT_DEV_OPEN_MOST 8u
/* The longest report kept; a longer one is cut (flags 1 on its event). */
#define LUMA_INPUT_REPORT_MOST 1024u

typedef struct LumaInputDeviceInfo {
    uint32_t size;          /* sizeof(LumaInputDeviceInfo) as the mod was built */
    uint16_t vendor;        /* USB vendor id */
    uint16_t product;       /* USB product id */
    uint16_t usage_page;    /* its top collection's HID usage page and usage (1/5: a game pad) */
    uint16_t usage;
    uint16_t version;       /* release number */
    uint16_t input_bytes;   /* its longest input report, with the report id byte */
    char name[128];         /* the product's name, UTF-8 (may be empty) */
    char path[256];         /* what `open` takes: valid while it stays plugged in */
} LumaInputDeviceInfo;      /* 1.0: 400 bytes */

typedef struct LumaInputDevService {
    LumaServiceTable base;
    /* Game thread. The HID devices plugged in now, up to `capacity` into out[] (each with its size set by the mod), and
       how many there are into *found (may exceed capacity; at most LUMA_INPUT_DEVICES_MOST). The system's keyboards
       and mice are not listed (it keeps them). LUMA_OK; LUMA_E_ABSENT on a platform or host that gives no raw devices
       (see the contract); a null found, a null out with capacity above 0, or a size below 1.0's in an entry:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*list)(const LumaMod* mod, LumaInputDeviceInfo* out, uint32_t capacity, uint32_t* found);
    /* Game thread. Opens the device at `path` (from list) to read: each input report it sends arrives through fn as
       LUMA_INPUT_EVENT_REPORT at a frame's start, in order (64 kept between frames; past that the oldest is dropped and
       counted on the next event). *out the device. LUMA_OK; LUMA_E_NOT_FOUND (unplugged, or not a HID path),
       LUMA_E_BUSY (another program holds it); LUMA_E_LIMIT (LUMA_INPUT_DEV_OPEN_MOST open), reported; LUMA_E_ABSENT
       as list; a null or empty path, fn or out: LUMA_E_ARGUMENT, reported. */
    /* events: REPORT(socket, status, data, value, flags) */
    int32_t (*open)(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out);
    /* Game thread. Sends an output report (its report id first, 0 when the device numbers none). LUMA_OK; LUMA_E_IO
       when the device refused it; LUMA_E_HANDLE (not this mod's open device), a null data, size 0 or past
       LUMA_INPUT_REPORT_MOST: LUMA_E_ARGUMENT; both reported. */
    int32_t (*write)(const LumaMod* mod, LumaHandle device, const void* data, uint32_t size);
    /* Game thread. Closes it; no event comes after. LUMA_OK; LUMA_E_HANDLE as write. A mod taken out closes its own. */
    int32_t (*close)(const LumaMod* mod, LumaHandle device);
} LumaInputDevService;

#ifdef __cplusplus
}
#endif

#endif /* LUMA_INPUT_H */
