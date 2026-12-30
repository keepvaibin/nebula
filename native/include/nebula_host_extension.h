/* SPDX-License-Identifier: GPL-3.0-only
   A host extension: a library the host loads at start with --extension <file> (repeatable) and asks, at fixed points, for
   controls, the frame clock, which pictures to keep and what to do with the sound. A test driver, a replay or TAS tool,
   a recorder. C ABI. Fields are only ever added at the end; `size` says how many the other side has, and a field past it
   (or a null function) is absent.

   The library exports
       const NebulaHostExtension* nebula_extension_attach(const NebulaHostForExtension* host);
   called once, before the game's clock starts; null declines. The host and the extension keep their structures for the
   whole run. */
#ifndef NEBULA_HOST_EXTENSION_H
#define NEBULA_HOST_EXTENSION_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define NEBULA_HOST_EXTENSION_VERSION 1u

/* NebulaExtensionControls.buttons: the Wii Remote and Nunchuk buttons. */
enum {
    NEBULA_EXT_BUTTON_A = 1u << 0,
    NEBULA_EXT_BUTTON_B = 1u << 1,
    NEBULA_EXT_BUTTON_ONE = 1u << 2,
    NEBULA_EXT_BUTTON_TWO = 1u << 3,
    NEBULA_EXT_BUTTON_PLUS = 1u << 4,
    NEBULA_EXT_BUTTON_MINUS = 1u << 5,
    NEBULA_EXT_BUTTON_HOME = 1u << 6,
    NEBULA_EXT_BUTTON_UP = 1u << 7,
    NEBULA_EXT_BUTTON_DOWN = 1u << 8,
    NEBULA_EXT_BUTTON_LEFT = 1u << 9,
    NEBULA_EXT_BUTTON_RIGHT = 1u << 10,
    NEBULA_EXT_BUTTON_C = 1u << 11,
    NEBULA_EXT_BUTTON_Z = 1u << 12,
};

/* A sample of the controls from an extension. They add to the devices': a button either holds is held; a stick or
   pointer the extension gives replaces the devices'. A look turns a mod's first-person look by its degrees once a game
   frame, whether the window is in front or not, on top of the devices' turn. */
typedef struct NebulaExtensionControls {
    uint32_t buttons;        /* NEBULA_EXT_BUTTON_* */
    uint8_t has_stick;       /* stick_x/y are given */
    uint8_t has_pointer;     /* pointer_x/y are given */
    uint8_t shake;           /* a Wii Remote shake */
    uint8_t has_look;        /* look_x/y are given */
    float stick_x, stick_y;  /* the Nunchuk stick, -1 to 1 */
    float pointer_x, pointer_y; /* the pointer on the game's picture, -1 to 1 (y down) */
    float look_x, look_y;    /* a mod's look's turn this game frame, degrees (x right, y up) */
} NebulaExtensionControls;

/* A controller an extension plays (NebulaExtensionDevices). `buttons` and the axes are a controller's own, by place: the
   player's bindings make them the game's. */
enum {
    NEBULA_EXT_PAD_XBOX = 0,
    NEBULA_EXT_PAD_NINTENDO = 1,
    NEBULA_EXT_PAD_PLAYSTATION = 2,
};
enum {
    NEBULA_EXT_PAD_UP = 1u << 0,
    NEBULA_EXT_PAD_DOWN = 1u << 1,
    NEBULA_EXT_PAD_LEFT = 1u << 2,
    NEBULA_EXT_PAD_RIGHT = 1u << 3,
    NEBULA_EXT_PAD_START = 1u << 4,
    NEBULA_EXT_PAD_BACK = 1u << 5,
    NEBULA_EXT_PAD_LEFT_STICK = 1u << 6,
    NEBULA_EXT_PAD_RIGHT_STICK = 1u << 7,
    NEBULA_EXT_PAD_LEFT_SHOULDER = 1u << 8,
    NEBULA_EXT_PAD_RIGHT_SHOULDER = 1u << 9,
    NEBULA_EXT_PAD_HOME = 1u << 10,
    NEBULA_EXT_PAD_SOUTH = 1u << 12,
    NEBULA_EXT_PAD_EAST = 1u << 13,
    NEBULA_EXT_PAD_WEST = 1u << 14,
    NEBULA_EXT_PAD_NORTH = 1u << 15,
};
typedef struct NebulaExtensionPad {
    uint32_t number;  /* its own, from 1: the same one while it stays plugged in */
    uint32_t kind;    /* NEBULA_EXT_PAD_XBOX, _NINTENDO, _PLAYSTATION */
    uint32_t buttons; /* NEBULA_EXT_PAD_UP.. */
    float left_x, left_y, right_x, right_y; /* the sticks as the hardware reads, -1 to 1 (y up) */
    float left_trigger, right_trigger;      /* 0 to 1 */
} NebulaExtensionPad;

/* The controllers and the mouse an extension plays, in place of the ones attached to the machine. */
typedef struct NebulaExtensionDevices {
    uint32_t pad_count; /* 0 to 4 */
    NebulaExtensionPad pads[4];
    uint32_t has_mouse;     /* a mouse is attached */
    float mouse_x, mouse_y; /* where it is on the game's picture, -1 to 1 (y down); outside: off the picture */
    uint32_t mouse_buttons; /* 1 left, 2 right, 4 middle */
} NebulaExtensionDevices;

/* Where the game is, as the host counts it. */
typedef struct NebulaExtensionFrame {
    uint64_t game_frames; /* frames the game has run since its start */
} NebulaExtensionFrame;

/* NebulaHostExtension.picture_path's kind. */
enum {
    NEBULA_EXT_PICTURE_GAME = 0,      /* a picture the game made, shown for the first time */
    NEBULA_EXT_PICTURE_REPEAT = 1,    /* a picture shown again */
    NEBULA_EXT_PICTURE_GENERATED = 2, /* a frame interpolated between two of the game's */
    NEBULA_EXT_PICTURE_DISPLAY = 16,  /* and the two after it: a picture of svc.display's output 0, 1, 2 */
};

/* NebulaHostExtension.render_paths' answer: which path the groups of a switched step draw by (FRAME-MODEL 2.7.3). */
enum {
    NEBULA_EXT_PATHS_DEFAULT = 0, /* every group as main's default has it */
    NEBULA_EXT_PATHS_OLD = 1,     /* every group on the old path */
    NEBULA_EXT_PATHS_NEW = 2,     /* the groups `new_groups` names on the new path too */
};

/* NebulaHostForExtension.menu_key: keys to the host's menus (Nebula Settings, the HOME menu), as a player presses them. */
enum {
    NEBULA_EXT_KEY_UP = 1,
    NEBULA_EXT_KEY_DOWN,
    NEBULA_EXT_KEY_LEFT,
    NEBULA_EXT_KEY_RIGHT,
    NEBULA_EXT_KEY_ENTER,
    NEBULA_EXT_KEY_ESCAPE,
    NEBULA_EXT_KEY_TAB,
    NEBULA_EXT_KEY_BACKSPACE,
    NEBULA_EXT_KEY_SPACE,
    NEBULA_EXT_KEY_MENU, /* opens and closes Nebula Settings (F1) */
    NEBULA_EXT_KEY_HOME, /* a controller's HOME button over a host menu (VK_HOME): closes the HOME menu it opened */
    NEBULA_EXT_KEY_F2,   /* the screenshot key, as the window's keyboard gives it */
};

/* NebulaHostForExtension.menu_open's answer. */
enum {
    NEBULA_EXT_MENU_NONE = 0,
    NEBULA_EXT_MENU_SETTINGS = 1,
    NEBULA_EXT_MENU_HOME = 2,
};

/* NebulaHostExtension.flags */
enum {
    /* The game's time is its frame count: the host's frame and sound clocks do not run, the game takes each frame as soon
       as it has nothing to run, disc reads finish inside their call. Two runs of one build match frame for frame. */
    NEBULA_EXT_FIXED_STEPS = 1u << 0,
    /* No sound device is opened: the mix goes only to `sound`. */
    NEBULA_EXT_NO_SOUND_DEVICE = 1u << 1,
    /* A hidden start still shows the mods' preparing screen (and starts again after it) as a player's start does. */
    NEBULA_EXT_MODS_SCREEN = 1u << 2,
    /* The extension's controls are a controller's: player 1 plays with a controller (input's LUMA_INPUT_DEVICE_PAD)
       whose motor is the extension's (`motor`), whatever devices are attached. */
    NEBULA_EXT_CONTROLS_PAD = 1u << 3,
    /* Every texture target pass makes its target again at the same size, as a size change does: a test of a target
       made again while frames are in flight (Direct3D 12, P-028). The pictures are the same as without it. */
    NEBULA_EXT_REMAKE_TARGETS = 1u << 4,
    /* it keeps pictures between two steps of the game: a hidden run draws them too, as a window in sight does */
    NEBULA_EXT_IN_BETWEEN = 1u << 5,
};

struct NebulaOutputEvent; /* nebula_game_api.h */

/* What the host offers. Any thread unless said. */
typedef struct NebulaHostForExtension {
    uint32_t version; /* NEBULA_HOST_EXTENSION_VERSION */
    uint32_t size;    /* sizeof(NebulaHostForExtension) */
    void* host;
    void (*log)(void* host, const char* line);  /* a line of the run's log */
    void (*quit)(void* host);                   /* ends the game as closing its window does */
    void (*menu_key)(void* host, uint32_t key); /* a NEBULA_EXT_KEY_* to the open menu, or the menu key */
    uint32_t (*menu_open)(void* host);          /* NEBULA_EXT_MENU_* */
    void (*open_settings)(void* host, uint32_t page); /* opens Nebula Settings on that page, its first row chosen */
    void (*resize_window)(void* host, uint32_t width, uint32_t height); /* the window's inside to that size, in pixels */
    /* The graphics device lost at the renderer's next frame, as a driver reset loses it; the renderer recovers as from
       any loss. */
    void (*lose_gpu_device)(void* host);
    /* A running mod taken out at the next frame's start, with the mods that use it (reload.md 2; the game writes the
       harness fact takeout.<id> once each one's library is closed). Null in a host without mods. */
    void (*take_out_mod)(void* host, const char* mod_id);
    /* UTF-8 typed into LumaCore's open text request (input.text_request) by the path the window's keyboard and input
       method type through; nothing while none is open. While one is open, menu_key's enter, esc, backspace, left and
       right edit it instead of reaching a menu. Null in a host without text entry. */
    void (*type_text)(void* host, const char* utf8);
    /* FORGET on the Mods page's REMOVED MODS line for `mod_id`, as the player chooses it: what the removed mod kept is
       dropped and every running mod watching (mods.watch_mods) gets FORGOTTEN. An id the line does not list: nothing,
       and one log line. Null in a host without mods. */
    void (*forget_mod)(void* host, const char* mod_id);
    /* The starts this run made again before this one (NebulaHostExtension.ending's `again`); 0 at its first start. */
    uint32_t started_again;
    /* A running mod's code reloaded from its installed folder at the next frames (reload.md 4, as a dev mode request
       does): taken out with the mods that use it, loaded again, then they are; the harness fact reload.<id> once it
       ends. Null in a host without mods. */
    void (*reload_mod)(void* host, const char* mod_id);
    /* The open Nebula Settings page's first row named `label` (as the page shows it, UTF-8) chosen, as the arrow keys
       choose a row: a page's rows differ by device (a GPU picker only where there are two), so a run names the row, not
       its place. Nonzero when chosen; 0, and nothing changes, when the open page has no such row or none is open. Null
       in a host without Nebula Settings. */
    uint32_t (*choose_settings_row)(void* host, const char* label);
    /* One step of a test in the settings menu (runtime/include/galaxy/ui/menu_steps.h: its words split by tabs), which
       names a mod, a row or a button by its text id. 1: done. 0: the menu does not show what it needs; nothing changed.
       2: no such step. What the menu shows (or why, for 2) is written to `shown`, NUL-terminated and cut to `size`. Null
       in a host without Nebula Settings. */
    uint32_t (*menu_step)(void* host, const char* step, char* shown, uint32_t size);
    /* One pointer event of svc.display's output `event->output` (0 to 2), taken as the system's own pointer on that
       window or screen: a kind, place, finger, button and pressure as the game takes them (NebulaOutputEvent). Nothing
       while no such output shows. Null in a host without displays. */
    void (*display_event)(void* host, const struct NebulaOutputEvent* event);
} NebulaHostForExtension;

/* What the extension offers. Each function may be null. */
typedef struct NebulaHostExtension {
    uint32_t version; /* NEBULA_HOST_EXTENSION_VERSION */
    uint32_t size;    /* sizeof(NebulaHostExtension) */
    void* user;
    uint32_t flags; /* NEBULA_EXT_* */
    /* Game thread, at each sample of the controls: what the extension holds. */
    void (*controls)(void* user, const NebulaExtensionFrame* frame, NebulaExtensionControls* controls);
    /* Game thread, once a game frame, before its controls. */
    void (*frame)(void* user, const NebulaExtensionFrame* frame);
    /* Render thread, at each present of the game's picture: a file to write the present to (a PPM), or null.
       `game_frame` is the game frame of the newest frame the renderer has drawn (NebulaExtensionFrame.game_frames then).
       The text stays valid until the next call. */
    const char* (*picture_path)(void* user, uint64_t game_frame, uint32_t kind);
    /* Sound thread: the mix as it goes to the device (or instead of it, NEBULA_EXT_NO_SOUND_DEVICE), interleaved. */
    void (*sound)(void* user, const float* samples, uint32_t frames, uint32_t channels, uint32_t rate);
    /* Game thread: nonzero when the game should take its mods as changed (cooked again), as Nebula Settings' Mods page
       makes them. */
    uint32_t (*mods_changed)(void* user);
    /* Nonzero: the graphics memory the renderer takes as its budget, in MB, whatever the card reports (the smallest of
       the extensions'). */
    uint32_t vram_budget_mb;
    /* Nonzero: each read of the game's files waits this long first, a slow drive (the longest of the extensions'). */
    uint32_t disc_read_delay_us;
    /* Any thread: each line the host writes to its log, as its tag ("game:") and its text, whole (any length), without
       the time or a line end; the line is "<tag> <text>". The extension must not log from here. */
    void (*log_line)(void* user, const char* tag, const char* text);
    /* Game thread: a service the extension offers to mods (LumaCore.service), or null. The first extension that gives
       one is used. */
    const void* (*service)(void* user, const char* name, uint32_t major, uint32_t minor);
    /* Services the extension provides through LumaCore's registry (luma_service_provider.h; services-registry 14), each
       named "test." something, registered by the host before the first mod loads: a test's own services, with versions
       and permissions it controls. Any other name refuses the extension at attach. They stay valid for the run. */
    const struct LumaServiceProvider* const* luma_providers;
    uint32_t luma_provider_count;
    /* Game thread, with NEBULA_EXT_CONTROLS_PAD: player 1's motor strength as the host drives it (0 still, 255 full; the
       game's or a mod's, the stronger), at each change. */
    void (*motor)(void* user, uint8_t strength);
    /* Any thread, once, as the process ends (no frame or sound follows): what the extension writes is to be complete.
       `again` nonzero: the game starts again after it, with the same arguments and environment (an exec in the same
       process on Linux and macOS), its host's started_again one more. */
    void (*ending)(void* user, uint32_t again);
    /* Game thread, at each frame of a 3D scene while a menu waits: nonzero while the extension prepares the game unseen
       (a test's setup, before the test's first frame). A menu the boot's close hid with its question standing opens
       again at the first 3D scene that no extension holds, so what the extension prepares runs with the scene going. */
    uint32_t (*holds_menus)(void* user);
    /* Nonzero: each write of a save file waits this long first, slow storage (the longest of the extensions'). */
    uint32_t save_write_delay_us;
    /* Nonzero: each new graphics device after a loss takes this much longer to make, in milliseconds, a slow driver
       (the longest of the extensions'). */
    uint32_t device_rebuild_delay_ms;
    /* Nonzero: each read ahead (asset_read_async) is done this many game steps after it was asked, not before: a drive's
       latency on the game's own clock, the same however fast the machine runs the steps (the longest of the extensions'). */
    uint32_t read_ahead_delay_steps;
    /* Game thread, as the game writes the lists of game frame `game_frame` (NebulaExtensionFrame.game_frames then):
       NEBULA_EXT_PATHS_*, and in `new_groups` the groups put on the new path, as bits of their numbers in the game's
       switch (Game/Render/RenderPath.hpp's Group). A test run's plan line `paths`. Null: main's defaults. */
    uint32_t (*render_paths)(void* user, uint64_t game_frame, uint32_t* new_groups);
    /* Nonzero: the process's worker threads (the game step's passes) are this count less one, whatever the processor
       (1: none, every pass on its caller); the fewest of the extensions'. A test run's GALAXY_TEST_WORKERS. */
    uint32_t worker_threads;
    /* Nonzero: every actor runs and the game's rules ask whether a thing is seen of one reference view volume, the same
       on every screen (G5's switch, FRAME-MODEL 2.18); any extension's. A test run's GALAXY_TEST_RUN_ALL. */
    uint32_t run_all;
    /* The achievements' events (docs/achievements-hook.md), each one line of JSON without its line end, valid during
       the call; on the achievement hook's own thread, in order, never on the game's (the game never waits for them).
       An extension that gives either takes the events, and the run is not counted as a test's for them: no event
       during a benchmark (dropped) or while the HDR calibration is up (held until it closes). Null: none. */
    /* An achievement unlocked, the game's or a mod's: the "unlocked" event. */
    void (*on_achievement_unlocked)(void* user, const char* event_json);
    /* Every achievement and what is unlocked: the "catalog" event, at the start (once the store is read). */
    void (*on_achievements_catalog)(void* user, const char* catalog_json);
    /* Nonnull: the game's files whose reads fail as a failing drive's do (each read of them, waiting or ahead, returns -1;
       the host logs the first of each): names separated by ';', each matched at the end of a file's name, letters in any
       case (".ast": every stream of music). Any extension's. A test run's GALAXY_TEST_UNREADABLE: what the game does
       with content it cannot read (it goes on without it, never waits for it, never crashes). */
    const char* unreadable_files;
    /* Game thread, at each sample of the controls: the controllers and the mouse attached now, nonzero when the extension
       gives them. The host then takes these in place of the machine's own (and no keyboard), whatever window is in front:
       the bindings, the menus, co-star mode's player 2 and the motors work on them as on a player's. The first extension
       that gives them is used. A test run's `controller` and `mouse` steps. */
    uint32_t (*devices)(void* user, const NebulaExtensionFrame* frame, NebulaExtensionDevices* devices);
    /* Game thread: the motor of player 2's controller, one of `devices` by its number (0 still, 255 full), at each
       change. Player 1's is `motor`. */
    void (*pad_motor)(void* user, uint32_t number, uint8_t strength);
    /* Nonzero: the renderer makes the wide (float) scene targets of HDR output on a display without it, any extension's.
       A test run's GALAXY_TEST_WIDE_SCENE. */
    uint32_t wide_scene;
    /* Nonnull: the OpenXR runtime svc.xr loads instead of the computer's: a manifest's path, or "harness" for the
       stand-in runtime in the test extension beside the program (the first extension that gives one). A test run's
       GALAXY_TEST_XR_RUNTIME. */
    const char* xr_runtime;
    /* Nonzero: the memory all save states together may take (svc.state), in MB, instead of the device's share. */
    uint32_t state_budget_mb;
} NebulaHostExtension;

typedef const NebulaHostExtension* (*NebulaExtensionAttach)(const NebulaHostForExtension* host);

#ifdef __cplusplus
}
#endif

#endif /* NEBULA_HOST_EXTENSION_H */
