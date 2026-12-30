/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's display service (docs/modding/reference/services/display.md): a second screen or a window of its own, with
   the game's whole 3-D scene, 2-D drawing, the mod's screens and its own touch, mouse and pen. Import:
   LUMA_SERVICE(slot, "display", "1.0"). Nebula 2.1.0 is the first that has it.

   A screen is a monitor or panel the system has (count, info). A display is what a mod opens (open): a second screen of
   its own (LUMA_DISPLAY_SECONDARY) or a window (LUMA_DISPLAY_WINDOW, on Windows, macOS and Linux, also with one monitor).

   A display's picture, from the back: its colour, the 3-D scene through its camera (none until set_camera, set_eye,
   set_rig or game_camera), its texture (set_texture), the functions set under (draw_at LUMA_DISPLAY_UNDER), the game's
   HUD (set_game_hud), the mod's screens given to it (attach_ui), the functions set over (LUMA_DISPLAY_OVER). It is drawn
   in the display's own pixels and shape. Its 2-D units are a screen's of that shape: 456 high, as wide as the shape
   makes it (`units_w` in the state).

   The scene on a display is the whole scene, drawn for its camera with the game's normal lighting: shadows, particles,
   mirrors, screen effects, the mods' world draw points and world post programs, the lens flare. Ray tracing, temporal upscaling and frame
   generation stay the main screen's. A display shows one picture for each step of the game (60 a second), or fewer
   (set_update); it never waits for its screen's refresh, so the main screen keeps its own pace.

   Positions and directions are the game world's. Every function is for the game thread (off it: LUMA_E_THREAD,
   reported); while the game takes the mod out: LUMA_E_CANCELLED. A display is one mod's and ends with it; one that is
   closed or another mod's: LUMA_E_HANDLE, reported. */
#ifndef LUMA_DISPLAY_H
#define LUMA_DISPLAY_H

#include <stdint.h>

#include "luma_draw.h"
#include "luma_draw_view.h"
#include "luma_services.h"
#include "luma_ui.h"

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_DISPLAY_NAME "display"
#define LUMA_DISPLAY_MAJOR 1u
#define LUMA_DISPLAY_MINOR 0u

#define LUMA_DISPLAYS_MOST 3u          /* displays open at once, all mods together */
#define LUMA_DISPLAY_TOUCHES_MOST 10u  /* fingers one display tells apart */
#define LUMA_DISPLAY_TITLE_MOST 128u   /* a window's title and a screen's name, UTF-8, with the NUL */
#define LUMA_DISPLAY_SIDE_LEAST 64u    /* a window's least width and height, pixels */
#define LUMA_DISPLAY_SIDE_MOST 8192u   /* a window's most, where the graphics card goes that far */
#define LUMA_DISPLAY_SCALE_LEAST 0.25f /* resolution_scale */
#define LUMA_DISPLAY_SCALE_MOST 2.0f   /* resolution_scale's most */
#define LUMA_DISPLAY_SHIFT_MOST 2.0f   /* set_lens_shift, either way */

/* What open opens. */
typedef enum LumaDisplayKind {
    LUMA_DISPLAY_SECONDARY = 0, /* a second screen, filled */
    LUMA_DISPLAY_WINDOW = 1     /* a window the player can move */
} LumaDisplayKind;

/* LumaDisplayDesc.flags, for a window. */
#define LUMA_DISPLAY_RESIZABLE 1u  /* the player can change its size */
#define LUMA_DISPLAY_BORDERLESS 2u /* no title bar and no edges */
#define LUMA_DISPLAY_ON_TOP 4u     /* stays over other windows */

/* When a display draws (set_update). */
typedef enum LumaDisplayUpdate {
    LUMA_DISPLAY_EVERY_FRAME = 0, /* each step of the game */
    LUMA_DISPLAY_HALF_RATE = 1,   /* every second one */
    LUMA_DISPLAY_ON_DEMAND = 2    /* after invalidate or present_now, and when its size or surface is new */
} LumaDisplayUpdate;

/* Where the game's HUD shows (set_game_hud). */
typedef enum LumaDisplayHud {
    LUMA_DISPLAY_HUD_MAIN = 0, /* only on the main screen (the default) */
    LUMA_DISPLAY_HUD_BOTH = 1, /* on both */
    LUMA_DISPLAY_HUD_HERE = 2  /* on this display alone */
} LumaDisplayHud;

/* draw_at's place in the picture. */
typedef enum LumaDisplayLayer {
    LUMA_DISPLAY_UNDER = 0, /* over the scene and the texture, under the HUD and the screens */
    LUMA_DISPLAY_OVER = 1   /* over everything */
} LumaDisplayLayer;

/* How set_texture fits its picture. */
typedef enum LumaDisplayFit {
    LUMA_DISPLAY_FIT_WHOLE = 0,  /* all of it, with the display's colour around it */
    LUMA_DISPLAY_FIT_FILL = 1,   /* fills the display, cropping what does not fit */
    LUMA_DISPLAY_FIT_STRETCH = 2 /* fills the display, stretched to its shape */
} LumaDisplayFit;

/* A screen's orientation, as the system turns it. */
typedef enum LumaDisplayOrientation {
    LUMA_DISPLAY_LANDSCAPE = 0, /* the usual way round */
    LUMA_DISPLAY_PORTRAIT = 1, /* turned a quarter clockwise */
    LUMA_DISPLAY_LANDSCAPE_FLIPPED = 2, /* upside down */
    LUMA_DISPLAY_PORTRAIT_FLIPPED = 3 /* turned a quarter the other way */
} LumaDisplayOrientation;

/* Events (LumaEvent.kind). The first two go to watch's fn; the others to the fn given to open, and `handle` is the
   display. */
typedef enum LumaDisplayEvent {
    LUMA_DISPLAY_EVENT_CONNECTED = 1,     /* a screen came; value: its id; data, a LumaDisplayInfo (valid during the call) */
    LUMA_DISPLAY_EVENT_DISCONNECTED = 2,  /* a screen went; value: its id; data: none. A display on it gets SURFACE_LOST too */
    LUMA_DISPLAY_EVENT_RESIZED = 3,       /* value: width << 32 | height, pixels; also for a new scale or a turned screen */
    LUMA_DISPLAY_EVENT_CLOSED = 4,        /* the player closed the window: the handle has ended */
    LUMA_DISPLAY_EVENT_FOCUS_CHANGED = 5, /* value: 1 the display has the focus, 0 not */
    LUMA_DISPLAY_EVENT_SURFACE_LOST = 6,  /* it shows nothing now (lid closed, sleep, unplugged); it stays open */
    LUMA_DISPLAY_EVENT_SURFACE_RESTORED = 7, /* it shows, for the first time or again */
    LUMA_DISPLAY_EVENT_TOUCH_DOWN = 16,   /* data, a LumaDisplayTouch (valid during the call) */
    LUMA_DISPLAY_EVENT_TOUCH_MOVE = 17,   /* data, a LumaDisplayTouch (valid during the call) */
    LUMA_DISPLAY_EVENT_TOUCH_UP = 18,     /* data, a LumaDisplayTouch (valid during the call); its cancelled 1: taken away, not lifted */
    LUMA_DISPLAY_EVENT_MOUSE_DOWN = 32,   /* value: the button (LUMA_DISPLAY_BUTTON_PRIMARY and the like); data, a LumaDisplayMouse (valid during the call) */
    LUMA_DISPLAY_EVENT_MOUSE_UP = 33,     /* value: the button (LUMA_DISPLAY_BUTTON_PRIMARY and the like); data, a LumaDisplayMouse (valid during the call) */
    LUMA_DISPLAY_EVENT_MOUSE_WHEEL = 34,  /* data, a LumaDisplayMouse (valid during the call), whose wheel is this event's alone */
    LUMA_DISPLAY_EVENT_PEN_DOWN = 48,     /* data, a LumaDisplayPen (valid during the call) */
    LUMA_DISPLAY_EVENT_PEN_MOVE = 49,     /* data, a LumaDisplayPen (valid during the call) */
    LUMA_DISPLAY_EVENT_PEN_UP = 50        /* data, a LumaDisplayPen (valid during the call) */
} LumaDisplayEvent;

/* A mouse's buttons (LumaDisplayMouse.buttons), and a pen's side buttons (LumaDisplayPen.buttons: SECONDARY, MIDDLE). */
#define LUMA_DISPLAY_BUTTON_PRIMARY 1u /* the left one, as most people have it set */
#define LUMA_DISPLAY_BUTTON_SECONDARY 2u /* the right one; a pen's first side button */
#define LUMA_DISPLAY_BUTTON_MIDDLE 4u /* the middle one or the wheel; a pen's second side button */
#define LUMA_DISPLAY_BUTTON_BACK 8u /* back */
#define LUMA_DISPLAY_BUTTON_FORWARD 16u /* forward */

/* An open display: the mod's until close, the window's close button or the mod's end. */
typedef LumaHandle LumaDisplay;

/* A screen of the system (info). */
typedef struct LumaDisplayInfo {
    uint32_t size;       /* sizeof(LumaDisplayInfo) as the mod was built */
    uint32_t w, h;       /* pixels, as it is turned now */
    float hz;            /* its refresh rate; 0: not known */
    float dpi_scale;     /* 1: 96 dots an inch (Windows, Linux), 160 (Android), one pixel a point (Apple) */
    LumaDisplayOrientation orientation; /* how the system turns it */
    float safe_left, safe_top, safe_right, safe_bottom; /* pixels a cutout or a rounded corner takes at each side */
    uint32_t is_primary; /* 1: the game's own screen (the main window's) */
    uint32_t is_touch;   /* 1: it takes touches */
    uint64_t id;         /* the same while the screen stays connected; never 0 */
    char name[LUMA_DISPLAY_TITLE_MOST]; /* UTF-8; may be empty */
} LumaDisplayInfo;

/* What open opens. Every field left at zero uses its default. */
typedef struct LumaDisplayDesc {
    uint32_t size;       /* sizeof(LumaDisplayDesc) as the mod was built */
    LumaDisplayKind kind;     /* a second screen or a window */
    uint64_t screen;     /* LumaDisplayInfo.id; 0: SECONDARY the first that is not the game's own, WINDOW the game's */
    uint32_t w, h;       /* WINDOW: the picture's pixels, LUMA_DISPLAY_SIDE_LEAST to _MOST, made smaller where the
                            screen is too small; 0, 0: half the screen's width and height */
    uint32_t flags;      /* WINDOW: LUMA_DISPLAY_RESIZABLE, _BORDERLESS, _ON_TOP */
    LumaDisplayUpdate update; /* when it draws */
    float resolution_scale; /* LUMA_DISPLAY_SCALE_LEAST to _MOST; 0: 1 */
    LumaColor clear;     /* 0xRRGGBBAA; the alpha is ignored */
    const char* title;   /* WINDOW: UTF-8, NUL-terminated, LUMA_DISPLAY_TITLE_MOST with it; null: the mod's name */
} LumaDisplayDesc;

/* A display now (state). */
typedef struct LumaDisplayState {
    uint32_t size;       /* sizeof(LumaDisplayState) as the mod was built */
    LumaDisplayKind kind;     /* a second screen or a window */
    uint32_t w, h;       /* its picture, pixels; 0, 0 before it first shows */
    float units_w, units_h; /* its 2-D units across and down (units_h 456) */
    float hz;            /* its screen's refresh rate; 0: not known */
    float dpi_scale;     /* as LumaDisplayInfo's */
    LumaDisplayOrientation orientation; /* its screen's */
    float safe_left, safe_top, safe_right, safe_bottom; /* pixels, as LumaDisplayInfo's; 0 for a window */
    float resolution_scale; /* as set_resolution_scale's */
    LumaDisplayUpdate update; /* when it draws */
    uint32_t showing;    /* 1: it has a surface and shows pictures; 0: lost, minimized or not up yet */
    uint32_t focused;    /* 1: it has the system's focus */
    uint64_t screen;     /* the id of the screen it is on */
    uint64_t pictures;   /* pictures it has been given since it opened */
} LumaDisplayState;

/* A finger on a display. */
typedef struct LumaDisplayTouch {
    uint32_t finger;     /* stays the same from down to up, unique among the fingers down */
    float x, y;          /* 0 to 1 across and down the picture */
    float px, py;        /* the same in pixels */
    float pressure;      /* 0 to 1; 1 where the screen does not measure it */
    uint32_t cancelled;  /* in TOUCH_UP: the system took the finger away, it was not lifted */
} LumaDisplayTouch;

/* The mouse over a display. */
typedef struct LumaDisplayMouse {
    float x, y;          /* 0 to 1 across and down the picture */
    float px, py;        /* the same in pixels */
    uint32_t inside;     /* 1: over this display (or pressed there and not yet let go) */
    uint32_t buttons;    /* the LUMA_DISPLAY_BUTTON_PRIMARY to FORWARD down now */
    float wheel_x, wheel_y; /* notches since the step before: right and up are more */
} LumaDisplayMouse;

/* A pen on or over a display. */
typedef struct LumaDisplayPen {
    float x, y;          /* 0 to 1 across and down the picture */
    float px, py;        /* the same in pixels */
    float pressure;      /* 0 to 1 */
    uint32_t inside;     /* 1: in reach of this display */
    uint32_t down;       /* 1: touching */
    uint32_t eraser;     /* 1: its eraser end */
    uint32_t buttons;    /* LUMA_DISPLAY_BUTTON_SECONDARY, _MIDDLE: its side buttons down now */
} LumaDisplayPen;

/* A function that draws on a display (draw_at): `display` is the display now (its units_w and units_h the picture's size
   in the 2-D units), good for the call. */
typedef void (*LumaDisplayDrawFn)(void* user, const LumaDisplayState* display);

typedef struct LumaDisplayService {
    LumaServiceTable base;

    /* 1.0. How many screens the system has now, the game's own among them (index 0): 1 or more; 0 for a call that is refused. */
    uint32_t (*count)(const LumaMod* mod);
    /* 1.0. Screen `index` (0 to count - 1; 0 the game's own). LUMA_OK and *out; past the last: LUMA_E_NOT_FOUND, not
       reported; a null out or a struct too small: LUMA_E_ARGUMENT, reported. */
    int32_t (*info)(const LumaMod* mod, uint32_t index, LumaDisplayInfo* out);
    /* 1.0. `fn` is called at a frame's start each time a screen comes or goes (one function a mod: a second replaces the
       first; a null fn stops the events). LUMA_OK. */
    /* events: CONNECTED(value, data), DISCONNECTED(value) */
    int32_t (*watch)(const LumaMod* mod, LumaEventFn fn, void* user);

    /* 1.0. Opens a display; `fn` gets its events, each at a frame's start (`fn` null: none). LUMA_OK and *out: it shows a
       few frames later (SURFACE_RESTORED; the state's `showing`).
       SECONDARY without a second screen, or a screen another display has: LUMA_E_NOT_FOUND, LUMA_E_BUSY; WINDOW where
       the system has no windows (Android, iPhone, iPad): LUMA_E_ABSENT; none of these reported. LUMA_DISPLAYS_MOST open:
       LUMA_E_LIMIT, reported. A field out of range or a null out: LUMA_E_ARGUMENT, reported. While svc.xr's session
       runs: LUMA_E_STATE, not reported. */
    /* events: RESIZED(socket, value), CLOSED(socket), FOCUS_CHANGED(socket, value), SURFACE_LOST(socket),
       SURFACE_RESTORED(socket), TOUCH_DOWN(socket, data), TOUCH_MOVE(socket, data), TOUCH_UP(socket, data),
       MOUSE_DOWN(socket, value, data), MOUSE_UP(socket, value, data), MOUSE_WHEEL(socket, data),
       PEN_DOWN(socket, data), PEN_MOVE(socket, data), PEN_UP(socket, data) */
    int32_t (*open)(const LumaMod* mod, const LumaDisplayDesc* desc, LumaEventFn fn, void* user, LumaDisplay* out);
    /* 1.0. Closes it and frees its memory: the window, or its picture on the second screen, disappears. LUMA_OK. */
    int32_t (*close)(const LumaMod* mod, LumaDisplay display);
    /* 1.0. LUMA_OK and *out; a null out or a struct too small: LUMA_E_ARGUMENT, reported. */
    int32_t (*state)(const LumaMod* mod, LumaDisplay display, LumaDisplayState* out);
    /* 1.0. A window's title (as LumaDisplayDesc.title). LUMA_OK; a second screen's: LUMA_E_STATE, not reported. */
    int32_t (*set_title)(const LumaMod* mod, LumaDisplay display, const char* title);
    /* 1.0. A window's picture made w x h pixels (as LumaDisplayDesc's w, h). LUMA_OK (RESIZED follows); a second
       screen's: LUMA_E_STATE, not reported; out of range: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_size)(const LumaMod* mod, LumaDisplay display, uint32_t w, uint32_t h);
    /* 1.0. A window's flags from now on (as LumaDisplayDesc.flags). LUMA_OK; a second screen's: LUMA_E_STATE, not
       reported; another bit: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_flags)(const LumaMod* mod, LumaDisplay display, uint32_t flags);
    /* 1.0. The 3-D scene's pixels as a share of the display's own, LUMA_DISPLAY_SCALE_LEAST to _MOST. 2-D keeps the
       display's own. LUMA_OK; out of range: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_resolution_scale)(const LumaMod* mod, LumaDisplay display, float scale);
    /* 1.0. The colour behind everything. LUMA_OK. */
    int32_t (*set_clear)(const LumaMod* mod, LumaDisplay display, LumaColor clear);
    /* 1.0. When it draws. LUMA_OK; none of LumaDisplayUpdate: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_update)(const LumaMod* mod, LumaDisplay display, LumaDisplayUpdate update);
    /* 1.0. ON_DEMAND: its picture is out of date and is drawn again with a coming frame, at most once each 100 ms. Several
       calls ask for one picture. LUMA_OK. */
    int32_t (*invalidate)(const LumaMod* mod, LumaDisplay display);
    /* 1.0. Its picture is drawn again with this frame, whatever set_update says. LUMA_OK. */
    int32_t (*present_now)(const LumaMod* mod, LumaDisplay display);

    /* 1.0. The scene through the game's own camera, in the display's shape. LUMA_OK. */
    int32_t (*game_camera)(const LumaMod* mod, LumaDisplay display);
    /* 1.0. The scene from an eye, until another camera call. LUMA_OK; as viewport.set_eye's arguments: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_eye)(const LumaMod* mod, LumaDisplay display, const LumaDrawViewEye* eye);
    /* 1.0. The scene from a rig, worked out each frame (luma_draw_view.h; the player's for a null actor). LUMA_OK; as
       viewport.set_rig's arguments: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_rig)(const LumaMod* mod, LumaDisplay display, const LumaDrawViewCamera* rig);
    /* 1.0. The scene through a camera given whole: `view`, three rows of four, takes the world to the eye (x right, y up,
       looking along -z; turning and moving only), `fov_y` degrees high as LumaDrawViewEye's, `near_z` the near plane in
       game units (0: the game's). LUMA_OK; not finite, not a turn, fov out of range: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_camera)(const LumaMod* mod, LumaDisplay display, const float view[12], float fov_y, float near_z);
    /* 1.0. No 3-D scene: 2-D alone, as at open. LUMA_OK. */
    int32_t (*no_camera)(const LumaMod* mod, LumaDisplay display);
    /* 1.0. The scene's middle moved off the picture's, in halves of its width and height, as viewport.set_lens_shift
       (screens side by side showing one wide view). LUMA_OK; past LUMA_DISPLAY_SHIFT_MOST: LUMA_E_ARGUMENT, reported. */
    int32_t (*set_lens_shift)(const LumaMod* mod, LumaDisplay display, float x, float y);
    /* 1.0. Where the game's HUD shows. The newest display given HERE has it. LUMA_OK. */
    int32_t (*set_game_hud)(const LumaMod* mod, LumaDisplay display, LumaDisplayHud hud);

    /* 1.0. `fn` is called each time the display draws, at `layer` (one function each; a null fn: none). The 2-D calls of
       draw hold in it as in a function set with draw.at at a 2-D point, draw.view's textures and draw's limits too, and
       draw.screen is this display's. LUMA_OK. */
    int32_t (*draw_at)(const LumaMod* mod, LumaDisplay display, LumaDisplayLayer layer, LumaDisplayDrawFn fn, void* user);
    /* 1.0. The display's picture from now on over the scene: `texture` (0: none) of draw, a draw.view's too, fitted as
       `fit` says. LUMA_OK; a texture that is none of the mod's: LUMA_E_HANDLE, reported. */
    int32_t (*set_texture)(const LumaMod* mod, LumaDisplay display, LumaDrawTexture texture, LumaDisplayFit fit);
    /* 1.0. A screen of the mod's (ui.open) shows on this display alone, laid out for its shape, until detach_ui, its own
       close or the display's end (then it is back on the main screen, hidden). Its pointer is this display's mouse or
       first finger. LUMA_OK; not a screen of the mod's: LUMA_E_HANDLE, reported. */
    int32_t (*attach_ui)(const LumaMod* mod, LumaDisplay display, LumaUiScreen screen);
    /* 1.0. The screen shows on the main screen again. LUMA_OK, also for one that does. */
    int32_t (*detach_ui)(const LumaMod* mod, LumaUiScreen screen);

    /* 1.0. The fingers down now, oldest first, up to `capacity` into out[], and how many are down into *count (at most
       LUMA_DISPLAY_TOUCHES_MOST). LUMA_OK; a null count, or a null out with a capacity: LUMA_E_ARGUMENT, reported. */
    int32_t (*touches)(const LumaMod* mod, LumaDisplay display, LumaDisplayTouch* out, uint32_t capacity, uint32_t* count);
    /* 1.0. The mouse. LUMA_OK and *out (inside 0: elsewhere); a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*mouse)(const LumaMod* mod, LumaDisplay display, LumaDisplayMouse* out);
    /* 1.0. The pen. As mouse. */
    int32_t (*pen)(const LumaMod* mod, LumaDisplay display, LumaDisplayPen* out);
} LumaDisplayService;

#ifdef __cplusplus
}
#endif

#endif
