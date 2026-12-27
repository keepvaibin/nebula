/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's system services (docs/modding/reference/services/system.md): facts and the display (`system`), the clipboard
   (`system.clipboard`, permission system.clipboard) and web pages (`system.links`, permission system.links). */
#ifndef LUMA_SYSTEM_H
#define LUMA_SYSTEM_H

#include <luma_services.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_SYSTEM_NAME "system"
#define LUMA_SYSTEM_MAJOR 1u
#define LUMA_SYSTEM_MINOR 3u
#define LUMA_SYSTEM_CLIPBOARD_NAME "system.clipboard"
#define LUMA_SYSTEM_CLIPBOARD_MAJOR 1u
#define LUMA_SYSTEM_CLIPBOARD_MINOR 0u
#define LUMA_SYSTEM_CLIPBOARD_PERMISSION "system.clipboard"
#define LUMA_SYSTEM_LINKS_NAME "system.links"
#define LUMA_SYSTEM_LINKS_MAJOR 1u
#define LUMA_SYSTEM_LINKS_MINOR 0u
#define LUMA_SYSTEM_LINKS_PERMISSION "system.links"

typedef enum LumaSystemPlatform {
    LUMA_SYSTEM_WINDOWS = 0,
    LUMA_SYSTEM_LINUX = 1,   /* SteamOS included */
    LUMA_SYSTEM_ANDROID = 2,
    LUMA_SYSTEM_MACOS = 3,
    LUMA_SYSTEM_IOS = 4
} LumaSystemPlatform;
typedef enum LumaSystemArch { LUMA_SYSTEM_X64 = 0, LUMA_SYSTEM_ARM64 = 1 } LumaSystemArch;
typedef enum LumaSystemRenderer { LUMA_SYSTEM_D3D12 = 0, LUMA_SYSTEM_VULKAN = 1, LUMA_SYSTEM_METAL = 2 } LumaSystemRenderer;
/* The disc's region: RMGE01, RMGP01, RMGJ01, RMGK01 (1.2). */
typedef enum LumaSystemRegion { LUMA_SYSTEM_US = 0, LUMA_SYSTEM_EU = 1, LUMA_SYSTEM_JP = 2, LUMA_SYSTEM_KR = 3 } LumaSystemRegion;

/* 1.3: the player's settings a mod may follow, read only (LumaSystemSettings). */
typedef enum LumaSystemColourFilter {
    LUMA_SYSTEM_FILTER_OFF = 0,
    LUMA_SYSTEM_FILTER_PROTANOPIA = 1,
    LUMA_SYSTEM_FILTER_DEUTERANOPIA = 2,
    LUMA_SYSTEM_FILTER_TRITANOPIA = 3
} LumaSystemColourFilter;
typedef enum LumaSystemHudShape { LUMA_SYSTEM_HUD_MATCH = 0, LUMA_SYSTEM_HUD_16X9 = 1, LUMA_SYSTEM_HUD_21X9 = 2 } LumaSystemHudShape;
typedef enum LumaSystemButtonIcons {
    LUMA_SYSTEM_ICONS_AUTO = 0, /* the setting only */
    LUMA_SYSTEM_ICONS_GAME = 1,
    LUMA_SYSTEM_ICONS_XBOX = 2,
    LUMA_SYSTEM_ICONS_NINTENDO = 3,
    LUMA_SYSTEM_ICONS_PLAYSTATION = 4,
    LUMA_SYSTEM_ICONS_KEYBOARD = 5,
    LUMA_SYSTEM_ICONS_TOUCH = 6 /* what is shown only: playing by touch, no button is named */
} LumaSystemButtonIcons;
typedef enum LumaSystemLook { LUMA_SYSTEM_LOOK_ORIGINAL = 0, LUMA_SYSTEM_LOOK_ENHANCED = 1, LUMA_SYSTEM_LOOK_RAY_TRACED = 2 } LumaSystemLook;
typedef struct LumaSystemSettings {
    uint32_t size;    /* sizeof(LumaSystemSettings) as the mod was built */
    uint32_t changes; /* 1 at the first read; grows by 1 each time any field below changes */
    /* Accessibility. Switches are 0 or 1. */
    uint32_t reduce_motion;
    uint32_t high_contrast;
    uint32_t screen_shake;     /* percent of the game's own, 0 to 100 */
    uint32_t subtitle_scale;   /* percent, 80 to 180 */
    uint32_t subtitle_backing; /* the dark plate behind subtitles, percent */
    uint32_t speaker_names;
    uint32_t colour_filter;    /* LumaSystemColourFilter */
    uint32_t colour_strength;  /* percent */
    uint32_t mono_audio;
    /* HUD. */
    uint32_t hud_scale;  /* percent, 70 to 160 */
    uint32_t hud_margin; /* percent of the picture's height, 0 to 15 */
    uint32_t hud_shape;  /* LumaSystemHudShape */
    /* Button icons: the setting, and the family the hints show now (never AUTO). LumaSystemButtonIcons. */
    uint32_t button_icons;
    uint32_t button_icons_shown;
    /* The picture. */
    uint32_t look;        /* LumaSystemLook: the Visual Look chosen */
    uint32_t hdr;         /* 1: the HDR setting is on */
    uint32_t paper_white; /* nits of the picture's white in HDR */
    uint32_t fps_cap;     /* frames presented a second at most; 0: no cap, or the display's own rate */
    uint32_t fps_unlimited; /* 1: Unlimited is chosen (fps_cap 0) */
} LumaSystemSettings;
/* What does not change in a session. Strings are UTF-8, NUL-terminated, cut at a character's end to fit. */
typedef struct LumaSystemFacts {
    uint32_t size;            /* sizeof(LumaSystemFacts) as the mod was built */
    LumaSystemPlatform platform; /* each enum 4 bytes, a C enum */
    LumaSystemArch arch;
    LumaSystemRenderer renderer;
    LumaSystemRegion region;
    uint32_t lumacore_major;  /* 1 */
    uint32_t lumacore_minor;  /* 0 */
    uint32_t clipboard_images; /* 1: this platform's clipboard carries images; 0: get_image/set_image answer ABSENT */
    char game_id[8];          /* "RMGE01" */
    char language[16];        /* the language the game plays in, by the game's folder name: "UsEnglish", "JpJapanese" */
    char game_version[32];    /* Nebula's version, e.g. "2.0.0" */
    char locale[40];          /* the player's system locale, BCP 47: "en-US", "pt-BR", "zh-Hant-TW" */
    char os[64];              /* the system's name and version for people, e.g. "Windows 11 (26200)"; "" when unknown */
    char gpu[128];            /* the renderer's device, e.g. "NVIDIA GeForce RTX 4070"; "" when unknown */
    /* 1.2 (a mod built for 1.0 or 1.1 passes size 320 and is given only the fields above). */
    uint32_t dev_mode;        /* 1: Nebula runs in Dev Mode, started by LumaLink's verified dev session; else 0 */
    uint32_t reserved2;       /* 0 */
} LumaSystemFacts;          /* 1.0: 320 bytes; 1.2: 328 */

/* The game window's display now. Pixels are the window's drawable pixels (what the game renders into). */
typedef struct LumaSystemDisplay {
    uint32_t size;            /* sizeof(LumaSystemDisplay) as the mod was built */
    uint32_t changes;         /* grows by 1 each time any field below changes (1 at the first snapshot) */
    uint32_t width, height;   /* the window's drawable size */
    uint32_t display_width, display_height; /* the display the window is on, in pixels, its current mode */
    uint32_t scale;           /* content scale, thousandths (1000: 96 dpi on Windows, 1x on Apple and Android) */
    uint32_t refresh_mhz;     /* the display's refresh rate, thousandths of a hertz; 0 unknown */
    uint32_t safe_left, safe_top, safe_right, safe_bottom; /* insets of the safe area (notches, rounded corners,
                                 system bars) from each edge of the window, in its pixels; 0 where there are none */
    uint32_t fullscreen;      /* 1: the window fills its display */
    uint32_t focused;         /* 1: the game window is in front */
} LumaSystemDisplay;        /* 1.0: 56 bytes */

typedef struct LumaSystemService {
    LumaServiceTable base;
    /* 1.0. Any thread. Fills `out` (out->size bytes, whole fields: 320 gives 1.0's, 328 1.2's). LUMA_OK. A null out,
       or a size below 1.0's (320):
       LUMA_E_ARGUMENT, reported (Service.Argument "out", Service.StructSize). */
    int32_t (*facts)(const LumaMod* mod, LumaSystemFacts* out);
    /* 1.0. Game thread. The display now. LUMA_OK. `changes` 0: the host gave no snapshot yet (and every other field 0;
       an iOS build gives none), the game counted as in front. A null out, or a size below 1.0's (56): LUMA_E_ARGUMENT,
       reported (Service.Argument "out", Service.StructSize). */
    int32_t (*display)(const LumaMod* mod, LumaSystemDisplay* out);
    /* 1.1. Game thread. The live pause: `on` 1 asks that the settings menu not hold the game while it is open, 0 lets
       go. While any mod holds it the scene, its sound and the mods' input go on under the menu, and the player's own
       controls give the game nothing while the menu is open (the menu takes them). Off at start; a mod's hold ends with
       the mod (its stop, a crash, its take-out), and every hold ends at the title or the file select. The HOME Menu
       still holds the game. LUMA_OK. LUMA_E_BUSY while a benchmark runs (an answer, not reported); a benchmark does not
       start while any mod holds it. `on` other than 0 or 1: LUMA_E_ARGUMENT, reported (Service.Argument "on"). */
    int32_t (*set_live_pause)(const LumaMod* mod, uint32_t on);
    /* 1.3. Any thread. The player's settings now (out->size bytes, whole fields). LUMA_OK. A null out, or a size below
       1.3's whole struct: LUMA_E_ARGUMENT, reported (Service.Argument "out", Service.StructSize). Nothing here can
       change a setting. */
    int32_t (*settings)(const LumaMod* mod, LumaSystemSettings* out);
    /* 1.3. Game thread. A SETTINGS event to fn each time a field of settings() changes (looked at 10 times a second;
       changes within one look give one event). The watch goes on until cancel, or the mod's end. LUMA_OK with the
       watch in *out. A null fn or out: LUMA_E_ARGUMENT; a 5th watch of the mod's: LUMA_E_LIMIT; both reported. */
    /* events: SETTINGS(value) */
    int32_t (*watch_settings)(const LumaMod* mod, LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.3. Any thread. Fills buf with the `bytes` asked for, random ones from the system's own generator (safe for keys and ids). In
       a test run (fixed steps) they are a fixed sequence for the mod instead, the same every run: never make a secret
       there. LUMA_OK. bytes: 1 to 65536, else LUMA_E_ARGUMENT "bytes"; a null or unwritable buf: LUMA_E_ARGUMENT
       "buf"; both reported. LUMA_E_IO: the system gave none (buf untouched). */
    int32_t (*random_bytes)(const LumaMod* mod, uint8_t* buf, uint32_t bytes);
    /* 1.3. Any thread. *out 64 random bits, as random_bytes gives them. LUMA_OK. LUMA_E_IO: the system gave none. A null
       out: LUMA_E_ARGUMENT, reported. */
    int32_t (*random)(const LumaMod* mod, uint64_t* out);
    /* 1.3. Any thread. *out 1: the system says it has a network connection (not that any site can be reached); 0: it
       has none. Asked of the system at most once a second; in a test run always 1. LUMA_OK. A null out:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*online)(const LumaMod* mod, uint32_t* out);
    /* 1.3. Game thread. Adds to one of this mod's own counters, kept across save files and sessions. A name: 1 to 20 of
       a-z, 0-9 and '_', else LUMA_E_ARGUMENT "name", reported. The game's own counters ("jumps", "spins", "coins",
       "star_bits", "lives_lost", "game_overs", "one_ups", "play_seconds") are read only: LUMA_E_DENIED, reported (the
       achievements count from them). A 33rd counter of the mod's: LUMA_E_LIMIT, reported. A benchmark counts nothing.
       LUMA_OK. A program that keeps no counters (the headless host): LUMA_E_ABSENT. */
    int32_t (*stats_add)(const LumaMod* mod, const char* name, uint32_t delta);
    /* 1.3. Game thread. *out the all-time count of `name`: one of the game's own counters (stats_add), else one of this
       mod's, 0 before its first add. LUMA_OK. A bad name or a null out: LUMA_E_ARGUMENT, reported. A program that
       keeps no counters: LUMA_E_ABSENT. */
    int32_t (*stats_get)(const LumaMod* mod, const char* name, uint64_t* out);
    /* 1.3. Game thread. Takes the game's next picture, at the F2 key's size, with no window frame or system overlay,
       and gives it to fn: LUMA_PENDING with the request in *out; a PICTURE event follows, closed after its event.
       `flags`: LUMA_SYSTEM_SCREENSHOT_SAVE also writes it to the player's screenshots folder, as F2 does, with the
       game's notice. LUMA_E_ABSENT, not reported, where the game takes no screenshots (Android, iOS); LUMA_E_BUSY, not
       reported: this mod's last one is still open, it saved one less than a second ago, or the game has four
       unfinished. Unknown flags, or a null fn or out: LUMA_E_ARGUMENT, reported. */
    int32_t (*screenshot)(const LumaMod* mod, uint32_t flags, LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.3. Game thread, inside the PICTURE event's call, once: copies the pixels (RGBA, top row first, alpha 255) into
       rgba (size >= width * height * 4, else LUMA_E_ARGUMENT "size", reported). LUMA_OK. Outside the call or a second
       time: LUMA_E_HANDLE, reported. */
    int32_t (*take_screenshot)(const LumaMod* mod, LumaHandle request, uint8_t* rgba, uint64_t size);
    /* 1.3. Game thread. Ends a watch or an open screenshot request: no event for it is given after this returns. LUMA_OK;
       another handle: LUMA_E_HANDLE, reported. */
    int32_t (*cancel)(const LumaMod* mod, LumaHandle handle);
    /* 1.3. Game thread. The oldest invitation or link that started (or called) Nebula and no mod has taken yet: what
       followed --invite, a nebula:// link as it was, or a Discord join's secret. Into out (size bytes, NUL included),
       and returns its length in bytes (4096 at most). It is taken, and so given once, when out holds it whole; a
       smaller size (with a null out, 0) only asks the length. None waiting: LUMA_E_NOT_FOUND, not reported. A null out
       with a size: LUMA_E_ARGUMENT, reported. The text comes from another program: check it before you use it. */
    int64_t (*take_launch_payload)(const LumaMod* mod, char* out, uint64_t size);
} LumaSystemService;
#define LUMA_SYSTEM_SCREENSHOT_SAVE 1u
/* Events of system (LumaEvent.kind), 1.3. */
typedef enum LumaSystemEvent {
    LUMA_SYSTEM_EVENT_SETTINGS = 1, /* value: settings().changes; read settings() */
    LUMA_SYSTEM_EVENT_PICTURE = 2   /* status OK: value = width << 32 | height, take_screenshot in the call;
                                       LUMA_E_IO: no picture could be taken */
} LumaSystemEvent;

/* Events of system.clipboard (LumaEvent.kind); `handle` is the request's (services-registry 3's form). */
typedef enum LumaSystemClipboardEvent {
    LUMA_SYSTEM_CLIPBOARD_EVENT_TEXT = 1,  /* data: none; status OK: value = the text's bytes (no NUL); take_text in the call */
    LUMA_SYSTEM_CLIPBOARD_EVENT_IMAGE = 2, /* data: none; status OK: value = width << 32 | height; take_image in the call */
    LUMA_SYSTEM_CLIPBOARD_EVENT_SET = 3    /* data: none; value: 0; status OK: the clipboard holds it */
} LumaSystemClipboardEvent;
/* Statuses an event may carry: LUMA_OK; LUMA_E_NOT_FOUND (no text / no image on the clipboard); LUMA_E_TOO_LARGE
   (over 16 MiB of text, over 8192 a side or 64 MiB of pixels); LUMA_E_BUSY (the game was not in front); LUMA_E_IO
   (the system refused, e.g. another program held the clipboard for 250 ms); LUMA_E_FORMAT (an image the game
   cannot decode); LUMA_E_CANCELLED (never given: a cancelled request has no event). */

typedef struct LumaSystemClipboardService {
    LumaServiceTable base;
    /* 1.0. Game thread. Asks for the clipboard's text. LUMA_PENDING with the request in *out; a TEXT event follows
       (to fn), closed after its event. A null fn or out: LUMA_E_ARGUMENT; a 5th open request: LUMA_E_LIMIT; both
       reported. */
    int32_t (*get_text)(const LumaMod* mod, LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.0. Game thread, inside the TEXT event's call for that handle only, once. Copies min(value, size - 1) bytes
       and a NUL into buf (size >= 1) and returns value (the whole text's bytes). Outside the call, another handle or
       a second time: LUMA_E_HANDLE, reported; a null buf or size 0: LUMA_E_ARGUMENT, reported. The request is closed
       after the call whether or not this was called. */
    int64_t (*take_text)(const LumaMod* mod, LumaHandle request, char* buf, uint64_t size);
    /* 1.0. Game thread. Asks for the clipboard's image. LUMA_PENDING with the request in *out; an IMAGE event
       follows (to fn), closed after its event. Where clipboard_images is 0: LUMA_E_ABSENT (an answer, not reported). A
       null fn or out: LUMA_E_ARGUMENT; a 5th open request: LUMA_E_LIMIT; both reported. */
    int32_t (*get_image)(const LumaMod* mod, LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.0. Game thread, inside the IMAGE event's call, once: copies the pixels into rgba (size >= width * height * 4,
       else LUMA_E_ARGUMENT "size", reported). LUMA_OK. Outside the call or a second time: LUMA_E_HANDLE, reported. */
    int32_t (*take_image)(const LumaMod* mod, LumaHandle request, uint8_t* rgba, uint64_t size);
    /* 1.0. Game thread. Puts `bytes` bytes of UTF-8 text on the clipboard (copied before this returns; no NUL
       needed). LUMA_PENDING; a SET event follows, closed after its event. Not UTF-8 or a NUL inside: LUMA_E_ARGUMENT "text"; over 16 MiB:
       LUMA_E_TOO_LARGE; null fn/out/text: LUMA_E_ARGUMENT; a 5th open request: LUMA_E_LIMIT; all reported. */
    int32_t (*set_text)(const LumaMod* mod, const char* text, uint64_t bytes, LumaEventFn fn, void* user,
                        LumaHandle* out);
    /* 1.0. Game thread. Puts width x height RGBA pixels on the clipboard (`size` bytes at rgba, copied before this
       returns). LUMA_PENDING; a SET event follows, closed after its event. width: 1 to 8192, height: 1 to 8192, at
       most 64 MiB: else LUMA_E_ARGUMENT "width"/"height"; a size other than width x height x 4: LUMA_E_ARGUMENT
       "size"; null fn/out/rgba: LUMA_E_ARGUMENT; a 5th open request: LUMA_E_LIMIT; all reported. Where
       clipboard_images is 0: LUMA_E_ABSENT, not reported. */
    int32_t (*set_image)(const LumaMod* mod, const uint8_t* rgba, uint64_t size, uint32_t width, uint32_t height,
                         LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.0. Game thread. Ends a request: no event for it is given after this returns (registry 4.8). LUMA_OK; a
       handle that is not this mod's open request: LUMA_E_HANDLE, reported. A set already handed to the system may
       still land on the clipboard. */
    int32_t (*cancel)(const LumaMod* mod, LumaHandle request);
} LumaSystemClipboardService;

typedef enum LumaSystemLinksEvent {
    LUMA_SYSTEM_LINKS_EVENT_LINK = 1 /* data: none; value: 0; status OK: the system took the link; LUMA_E_IO: it refused it */
} LumaSystemLinksEvent;

typedef struct LumaSystemLinksService {
    LumaServiceTable base;
    /* 1.0. Game thread. Opens `url` in the system browser; once the system took it, the Note System.LinkOpened
       names its site in the mod log. LUMA_PENDING; a LINK event follows, closed after its event. Not http(s), over 2048 bytes, a space or a
       control byte, a userinfo part, a host not ASCII, or null: LUMA_E_ARGUMENT "url", reported; null fn/out:
       LUMA_E_ARGUMENT, reported. Another of this mod's links in the last 10 seconds, one still open, or the game not
       in front: LUMA_E_BUSY (an answer, not reported). */
    int32_t (*open)(const LumaMod* mod, const char* url, LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.0. Game thread. Ends a request: no event for it is given after this returns (registry 4.8). LUMA_OK; a
       handle that is not this mod's open request: LUMA_E_HANDLE, reported. A link already handed to the system may
       still open. */
    int32_t (*cancel)(const LumaMod* mod, LumaHandle request);
} LumaSystemLinksService;

#ifdef __cplusplus
}
#endif

#endif
