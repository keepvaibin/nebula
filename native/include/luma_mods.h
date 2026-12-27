/* SPDX-License-Identifier: GPL-3.0-only */
/* LumaCore's mods services (docs/modding/reference/services/mods.md): the session's list of mods (`mods`), numbers in the game's
   numbered spaces by `<mod id>/<name>` (`mods.ids`), and a request to install a mod through the import screen
   (`mods.install`). None needs a permission. Calling another mod's functions is the loader's (import kind 6).
   1.2: each running mod's cost and reload counts (stats), the session's stack fingerprint (session_hash), and an event
   at each hot reload (watch_reload).
   1.3: a mod sets its own options (set_option), and `option` reads the color and mii kinds of luma.json format 1.2.
   1.4: messages between running mods (emit, watch_topic) and a mod's own list of an option's choices
   (set_option_choices). */
#ifndef LUMA_MODS_H
#define LUMA_MODS_H

#include <luma_services.h>

#ifdef __cplusplus
extern "C" {
#endif

#define LUMA_MODS_NAME "mods"
#define LUMA_MODS_MAJOR 1u
#define LUMA_MODS_MINOR 4u
#define LUMA_MODS_IDS_NAME "mods.ids"
#define LUMA_MODS_IDS_MAJOR 1u
#define LUMA_MODS_IDS_MINOR 0u
#define LUMA_MODS_INSTALL_NAME "mods.install"
#define LUMA_MODS_INSTALL_MAJOR 1u
#define LUMA_MODS_INSTALL_MINOR 1u

typedef enum LumaModsKind {
    LUMA_MODS_LUMA = 0,        /* a .luma */
    LUMA_MODS_RIIVOLUTION = 1, /* a Riivolution mod */
    LUMA_MODS_TEXTURES = 2,    /* a texture pack */
    LUMA_MODS_FILES = 3        /* loose files */
} LumaModsKind;

typedef enum LumaModsState {
    LUMA_MODS_RUNNING = 0,     /* its code runs, or it has none and its content is in */
    LUMA_MODS_OFF = 1,         /* the player turned it off */
    LUMA_MODS_REFUSED = 2,     /* the check refused it (its reason on its Mods page) */
    LUMA_MODS_NOT_STARTED = 3, /* on, its code did not start (consent waiting, a required mod not running) */
    LUMA_MODS_TAKEN_OUT = 4    /* taken out while the game runs (reload 2) */
} LumaModsState;

typedef struct LumaModsInfo {
    uint32_t size;       /* sizeof(LumaModsInfo) as the mod was built */
    uint32_t order;      /* its place in the list from the top, from 1 */
    LumaModsKind kind;   /* 4 bytes: a C enum on MSVC, GCC and Clang */
    LumaModsState state;
    uint32_t has_code;   /* 1: code for this platform, 0: none */
    uint32_t reserved;   /* 0 */
    char id[68];         /* NUL-terminated UTF-8, cut at a character's end (registry 3) */
    char name[132];      /* as the Mods page shows it: text.<the player's language>.name, else name, else the id */
    char version[36];    /* luma.json `version`, "" when it has none */
} LumaModsInfo;          /* 1.0: 260 bytes */

/* 1.2. One mod's numbers (stats). Times are measured by the loader around the mod's own code. */
typedef struct LumaModsStats {
    uint32_t size;           /* sizeof(LumaModsStats) as the mod was built */
    uint32_t order;          /* as LumaModsInfo.order */
    char id[68];             /* as LumaModsInfo.id */
    uint32_t frame_us;       /* its code's time a frame, microseconds, averaged over the last 120 frames (handlers,
                                hooks, events, draw points: every call into the mod, as the guard counts it) */
    uint32_t worst_us;       /* its code's most in one of those 120 frames, microseconds */
    uint32_t draw_prims;     /* primitives it drew in the last frame */
    uint32_t hooks;          /* hooks it has installed now */
    uint32_t reloads;        /* hot reloads this session */
    uint32_t guard_faults;   /* faults the guard caught in its code this session */
    uint32_t last_reload_ms; /* the last reload's time; 0: none yet */
    int32_t last_reload_ok;  /* 1 the last reload worked, 0 it failed, -1 none yet */
} LumaModsStats;             /* 1.2: 108 bytes */

/* 1.4. One entry of a choice option, as set_option_choices takes it. */
typedef struct LumaModsChoice {
    const char* id;   /* what `option` reads and set_option takes: 1 to 64 bytes of UTF-8, no control character */
    const char* name; /* what the Mods page shows: 1 to 96 bytes of UTF-8, no control character */
} LumaModsChoice;

typedef struct LumaModsService {
    LumaServiceTable base;
    /* 1.0. Game thread. The number of mods in the session's list (fixed for the session; only `state` follows
       take-out and reload). */
    uint32_t (*count)(const LumaMod* mod);
    /* 1.0. Game thread. The mod at `index` (0 the top) into *out. LUMA_OK; LUMA_E_NOT_FOUND past the end (an answer,
       not reported); a null out: LUMA_E_ARGUMENT (Service.Argument), a size below 1.0's: LUMA_E_ARGUMENT
       (Service.StructSize), both reported. */
    int32_t (*at)(const LumaMod* mod, uint32_t index, LumaModsInfo* out);
    /* 1.0. Game thread. The mod with id `id`, as `at`; LUMA_E_NOT_FOUND when none (not reported); a null id:
       LUMA_E_ARGUMENT, reported. */
    int32_t (*find)(const LumaMod* mod, const char* id, LumaModsInfo* out);
    /* 1.0. Game thread. The calling mod's own option `key` (luma.json `options[].key`) as the player has it now, as
       UTF-8 text with a NUL into buf (docs/modding/reference/services/mods.md):
         choice: the chosen value ("off" when the player turned an optional choice off);
         number: the number as the Mods page shows it, shortest decimal ("0.5", "12");
         toggle: "1" on, "0" off;
         text:   the player's text (the manifest's `default` until the player types one);
         key:    the game control the action follows, the manifest's `default` (one of the names luma.json
                 takes, input_bindings kTargetIds). The player binds keys and buttons to the action in Controls,
                 not another game control: input's `read` gives the action as bound, its `bound` 1 once bound.
         color:  1.3: "#RRGGBB", or "#RRGGBBAA" for an option with `alpha`, in capitals;
         mii:    1.3: the chosen Mii's ID, 16 lower-case hex digits, "" for none. A Mii the player removed from the
                 library keeps its ID here;
         button: no value: LUMA_E_NOT_FOUND (Mods.OptionNoValue).
       Returns the text's length in bytes without the NUL. A null buf with size 0 asks the length only (not reported).
       Mistakes, each reported and nothing written: a null key, or a key that is not one of this mod's options:
       LUMA_E_NOT_FOUND (Mods.OptionUnknown); a key naming another mod's option ("<mod id>/<key>"): LUMA_E_DENIED
       (Mods.OptionNotOwn: a mod reads only its own, item 4); a buf too short for the text and its NUL:
       LUMA_E_TOO_LARGE (Mods.OptionBufferShort, naming the length needed). */
    int64_t (*option)(const LumaMod* mod, const char* key, char* buf, uint64_t size);
    /* 1.0. Game thread. `fn` gets an OPTION event (at the start of a frame, never inside this call) each time the
       player changes one of this mod's options while it runs: one event an option changed, in luma.json order, after
       the Mods page applied it (Apply, or leaving the page). The value read by `option` in that call is the new one.
       A later call replaces fn and user; a null fn stops the events. LUMA_OK. */
    /* events: OPTION(value) */
    int32_t (*watch_options)(const LumaMod* mod, LumaEventFn fn, void* user);
    /* 1.0. Game thread. `fn` gets a STOPPED event (at the start of a frame) each time another mod stops while this
       one runs: switched off on the Mods page, removed, reloaded, or stopped by the guard; after its stop, before its
       code is unloaded. A library mod removes what it made for that mod (LumaKit rule 4). A later call replaces fn
       and user; a null fn stops the events. LUMA_OK.
       1.1: and a FORGOTTEN event each time the player forgets a removed mod's data (FORGET on the Mods page's REMOVED
       MODS line) while this one runs, as the game drops that data: its numbers (mods.ids), its values in the user
       files and every value a mod keeps for it there ("<id>/" keys, services-save 5), its global file and its data
       folder. A library drops anything else it holds for that id. */
    /* events: STOPPED(data), FORGOTTEN(data) */
    int32_t (*watch_mods)(const LumaMod* mod, LumaEventFn fn, void* user);
    /* Kit data (services/mods.md): the files `kit/<module>/<name>.json` a .luma ships, which a library
       mod reads for each mod that needs it. `of` is a mod as LumaScript's caller() gives it (its LumaMod pointer as a
       number); `mod` may read the kit data of `of` when `of` is running and is `mod` itself or names `mod` in its
       luma.json `needs`; any other `of` (not running, not a mod, not needing it): LUMA_E_DENIED, reported
       (Mods.KitNotNeeded). `module` and `name`: 1 to 64 of a-z 0-9 _ - ., not starting with a dot, no ".." (no path
       part can be in them); another: LUMA_E_ARGUMENT, reported. A null length, or a null buf with size above 0:
       LUMA_E_ARGUMENT, reported. A null buf with size 0 asks the length only.
       kit_names: 1.0. Game thread. The names (file stems) of the `kit/<module>/<name>.json` files in `of`, sorted byte for byte, each
       followed by a 0 byte, into buf; *length the bytes they take (0: none). A folder mod reads like a .luma. LUMA_OK;
       LUMA_E_TOO_LARGE when size is below *length (an answer, not reported; nothing written). */
    int32_t (*kit_names)(const LumaMod* mod, uint64_t of, const char* module, char* buf, uint64_t size, uint64_t* length);
    /* 1.0. Game thread. The bytes of `kit/<module>/<name>.json` in `of` into buf, as the installed .luma (or folder mod) has them (read
       once, kept until `of` stops); *length their count. LUMA_OK; LUMA_E_NOT_FOUND when there is no such file (an
       answer, not reported); LUMA_E_TOO_LARGE when size is below *length (an answer; nothing written); a file past
       LUMA_MODS_KIT_FILE_MOST: LUMA_E_FORMAT, reported (Mods.KitTooLarge); LUMA_E_IO when it could not be read. */
    int32_t (*kit_read)(const LumaMod* mod, uint64_t of, const char* module, const char* name, void* buf, uint64_t size,
                        uint64_t* length);
    /* 1.0. Game thread. The running mods (with code) whose luma.json `needs` names `mod`, in the Mods list's order, as
       caller() numbers into out[] (up to capacity), and how many there are into *count (may exceed capacity).
       LUMA_OK; a null count, or a null out with capacity above 0: LUMA_E_ARGUMENT, reported. */
    int32_t (*needing)(const LumaMod* mod, uint64_t* out, uint32_t capacity, uint32_t* count);
    /* 1.0. Game thread. The mod `which` names (a caller() number: its LumaMod pointer as a number) into *out, as `at`
       gives it (its place in the list in `order`), so a library can put what it holds for each mod in the Mods
       list's order. LUMA_OK; LUMA_E_NOT_FOUND when `which` is no mod the game runs now (0, any other number, a mod
       stopped): an answer, not reported. A null out: LUMA_E_ARGUMENT, a size below 1.0's: LUMA_E_ARGUMENT
       (Service.StructSize), both reported. */
    int32_t (*of_mod)(const LumaMod* mod, uint64_t which, LumaModsInfo* out);
    /* 1.2. Game thread. The running mods' numbers in the Mods list's order into out[] (up to capacity; each
       out[i].size set by the caller, all the same), and how many running mods there are into *count (may exceed
       capacity). LUMA_OK; a null count, a null out with capacity above 0: LUMA_E_ARGUMENT; a size below 1.2's:
       LUMA_E_ARGUMENT (Service.StructSize); both reported. */
    int32_t (*stats)(const LumaMod* mod, LumaModsStats* out, uint32_t capacity, uint32_t* count);
    /* 1.2. Game thread. The session's stack fingerprint into buf as "LUMA-XXXX-XXXX" and a NUL (15 bytes): the top
       32 bits, upper-case hex, of FNV-1a 64 over Nebula's version and each mod of the list as "<id>@<version>:<1|0>"
       (on or off), joined by "\n" in list order. The same mods, versions, states and order on any machine give the
       same text. LUMA_OK; a null buf or a size below 15: LUMA_E_ARGUMENT, reported. */
    int32_t (*session_hash)(const LumaMod* mod, char* buf, uint32_t size);
    /* 1.2. Game thread. `fn` gets a RELOAD event (at the start of a frame) after each hot reload of any mod in Dev
       Mode. A later call replaces fn and user; a null fn stops the events. LUMA_OK. */
    /* events: RELOAD(data) */
    int32_t (*watch_reload)(const LumaMod* mod, LumaEventFn fn, void* user);
    /* 1.3. Game thread. Sets the calling mod's own option `key` to `value`, a UTF-8 text in the form `option` reads it
       (toggle "1" or "0"; a choice's value id; a number's decimal; a text; a color's "#RRGGBB" or "#RRGGBBAA", capitals
       or not; a Mii's ID or ""). The value is the option's at once, is kept as the player's choice and shows on the Mods
       page; a mod watching gets one OPTION event at the next frame's start. A value the option has already: LUMA_OK and
       no event. It works whatever the option's enabled_when and visible_when say. A layer chosen by the option follows
       at the next start, as when the player changes it. LUMA_OK. Mistakes, each reported and nothing changed: a null
       key or value: LUMA_E_ARGUMENT (Service.Argument); a key that is not one of this mod's options: LUMA_E_NOT_FOUND
       (Mods.OptionUnknown); another mod's ("<mod id>/<key>"): LUMA_E_DENIED (Mods.OptionNotOwn); a button, which has no
       value, or a key option, which is the player's binding: LUMA_E_DENIED (Mods.OptionNotSettable); a value the option
       does not take: LUMA_E_ARGUMENT (Mods.OptionValueRefused). An empty text sets a text option to its default. */
    int32_t (*set_option)(const LumaMod* mod, const char* key, const char* value);
    /* 1.4. Game thread. Sends `size` bytes (0 to LUMA_MODS_EMIT_MOST; data may be null when 0) on `topic` to every
       running mod watching it, this one too. Each gets one TOPIC event a message, in the order sent, at the next
       frame's start, never inside this call. A mod that starts watching later does not get it. No permission: nothing
       leaves the game. LUMA_OK, also when nobody watches. LUMA_E_BUSY, and nothing sent to anyone, when a watcher has
       LUMA_MODS_TOPIC_WAITING_MOST messages or LUMA_MODS_TOPIC_WAITING_BYTES bytes waiting (an answer, not
       reported: try again at a later frame). Mistakes, reported, nothing sent: a topic that is not 1 to 64 bytes of
       UTF-8 without control characters, a null data with a size above 0, a size past LUMA_MODS_EMIT_MOST:
       LUMA_E_ARGUMENT. */
    int32_t (*emit)(const LumaMod* mod, const char* topic, const void* data, uint64_t size);
    /* 1.4. Game thread. `fn` gets a TOPIC event for each message sent on `topic` from now on: data the bytes (valid
       during the call), data_size their count, value the sender as caller() numbers a mod (of_mod gives its id). A
       later call for the same topic replaces fn and user; a null fn stops it and drops what waits. LUMA_OK;
       LUMA_E_LIMIT past LUMA_MODS_TOPICS_MOST topics watched at once (reported); a bad topic: LUMA_E_ARGUMENT,
       reported. */
    /* events: TOPIC(data, value) */
    int32_t (*watch_topic)(const LumaMod* mod, const char* topic, LumaEventFn fn, void* user);
    /* 1.4. Game thread. Gives one of this mod's own `choice` options a new list, in place of its luma.json choices,
       from the next time the Mods page is drawn. `count` is 1 to LUMA_MODS_CHOICES_MOST, the ids all different and
       none "off"; an option whose luma.json choices have "off" keeps Off beside the list. The value the option has
       does not change and no event follows: a value the new list does not hold is kept, `option` still reads it, and
       the page says the mod no longer offers it. The list is kept for later starts, until the next call or until the
       player forgets the removed mod's data. set_option takes the new ids at once. LUMA_OK. Mistakes, each reported
       and nothing changed: a null key or choices, a bad count, id or name, an id twice: LUMA_E_ARGUMENT
       (Service.Argument); a key that is not one of this mod's options: LUMA_E_NOT_FOUND (Mods.OptionUnknown); an
       option of another kind, or another mod's: LUMA_E_DENIED (Mods.OptionNotSettable, Mods.OptionNotOwn).
       LUMA_E_IO: the list could not be written; it holds until the game ends. */
    int32_t (*set_option_choices)(const LumaMod* mod, const char* key, const LumaModsChoice* choices, uint32_t count);
} LumaModsService;

/* 1.4's limits. */
#define LUMA_MODS_EMIT_MOST 65536u
#define LUMA_MODS_TOPICS_MOST 64u
#define LUMA_MODS_TOPIC_WAITING_MOST 256u
#define LUMA_MODS_TOPIC_WAITING_BYTES 1048576u
#define LUMA_MODS_CHOICES_MOST 256u

/* The most bytes of propose_stack's list. */
#define LUMA_MODS_STACK_BYTES_MOST 18432u

/* The largest kit file kit_read gives: 4 MiB. */
#define LUMA_MODS_KIT_FILE_MOST (4u * 1024u * 1024u)

/* Events of mods (LumaEvent.kind) to watch_options' fn; `handle` is 0. */
typedef enum LumaModsEvent {
    LUMA_MODS_EVENT_OPTION = 1, /* data: none; value: the option's place in luma.json `options` (0 the first); status: LUMA_OK */
    LUMA_MODS_EVENT_STOPPED = 2,  /* to watch_mods' fn: data: the stopped mod's id, UTF-8 text with a NUL (valid
                                     during the call); data_size: its length without the NUL; value: 0; status:
                                     LUMA_OK */
    LUMA_MODS_EVENT_FORGOTTEN = 3, /* 1.1, to watch_mods' fn: data: the forgotten mod's id, as STOPPED's; value: 0;
                                     status: LUMA_OK */
    LUMA_MODS_EVENT_RELOAD = 4,   /* 1.2, to watch_reload's fn: data: the reload's result, JSON in UTF-8 with a NUL
                                     (valid during the call; its fields are the .reload result file's); data_size: its
                                     length without the NUL; value: the reload's milliseconds; status: LUMA_OK, or
                                     LUMA_E_FORMAT when it failed (the mod runs as it was) */
    LUMA_MODS_EVENT_TOPIC = 5     /* 1.4, to watch_topic's fn: data: the message's bytes (valid during the call);
                                     data_size: their count; value: the sender's caller() number; status: LUMA_OK */
} LumaModsEvent;

/* The spaces of 1.0 (services/mods.md): numbers 0x01000000 to 0x01FFFFFF in each. */
#define LUMA_MODS_SPACE_MESSAGE "message" /* a message one mod's actors send and another's receive (receiveOtherMsg) */
#define LUMA_MODS_SPACE_SENSOR "sensor"   /* a sensor type of a mod's actors (the character group) */

typedef struct LumaModsIdsService {
    LumaServiceTable base;
    /* 1.0. Game thread. The number for `<the mod's id>/<name>` in `space` into *out: the same in every session and on
       every machine with the same mods (derived from the key; a number two keys would share goes to the one that
       asked first, Mods.IdMoved). LUMA_OK; an unknown space, a name outside 1 to 64 of a-z 0-9 _ - ., a null out:
       LUMA_E_ARGUMENT, reported; a full space: LUMA_E_LIMIT, reported (Service.Limit). */
    int32_t (*get)(const LumaMod* mod, const char* space, const char* name, uint32_t* out);
    /* 1.0. Game thread. Another mod's number, read only: LUMA_OK when `<mod_id>/<name>` is in the record (that mod
       asked for it in this or an earlier session); LUMA_E_NOT_FOUND when not (not reported); a bad space, mod id or
       name, a null out: LUMA_E_ARGUMENT, reported. */
    int32_t (*of)(const LumaMod* mod, const char* space, const char* mod_id, const char* name, uint32_t* out);
} LumaModsIdsService;

/* Events of mods.install (LumaEvent.kind); `handle` is the request's. */
typedef enum LumaModsInstallEvent {
    LUMA_MODS_INSTALL_EVENT_DONE = 1 /* data: none; value: 0; status: LUMA_OK, LUMA_E_DENIED, LUMA_E_FORMAT, LUMA_E_EXISTS */
} LumaModsInstallEvent;

typedef struct LumaModsInstallService {
    LumaServiceTable base;
    /* 1.0. Game thread. Asks the player, on the import screen, to install the .luma at `path` in the mod's data
       folder (an installed mod starts the next time Nebula starts). LUMA_PENDING and *out:
       a DONE event follows (to fn), closed after its event, never inside this call; LUMA_E_BUSY, LUMA_E_NOT_FOUND, LUMA_E_DENIED (don't ask again):
       answers, not reported; LUMA_E_ABSENT: a host without the install screen; a path outside the mod's data folder or not ending ".luma",
       a null fn or out: LUMA_E_ARGUMENT, reported. */
    int32_t (*request)(const LumaMod* mod, const char* path, LumaEventFn fn, void* user, LumaHandle* out);
    /* 1.0. Game thread. Ends a request: the screen closes as Not now when still open; no event after this returns.
       LUMA_OK; a handle that is not this mod's open request: LUMA_E_HANDLE, reported. */
    int32_t (*cancel)(const LumaMod* mod, LumaHandle handle);
    /* 1.1. Game thread. Asks the player to change which mods are on and their order, to match `list`: UTF-8 text, one
       mod a line from the top of the Mods list, "+<id>" on, "-<id>" off, at most 256 lines. A mod the list does not
       name is turned off and stays below the named ones. Nothing is installed, and no answer about a mod's code or
       permissions changes: a mod turned on asks as it always does at its first start. The screen shows every change and
       every mod the player does not have; the list as it was is kept as the player's own, and the player may have it
       back the next time they launch Nebula. LUMA_PENDING and *out: a DONE event follows (to fn), never inside this call,
       unless the player applies and Nebula starts again first. LUMA_E_EXISTS: the list is as proposed already, no
       screen. LUMA_E_BUSY, LUMA_E_DENIED (don't ask again, as for request), LUMA_E_ABSENT (no menu, or a platform
       where Nebula cannot start itself again, such as iOS): answers, not reported. A null or longer text, a line of
       another form, an id twice, no line, a null fn or out: LUMA_E_ARGUMENT, reported. `cancel` closes it. */
    /* events: DONE */
    int32_t (*propose_stack)(const LumaMod* mod, const char* list, LumaEventFn fn, void* user, LumaHandle* out);
} LumaModsInstallService;

#ifdef __cplusplus
}
#endif

#endif /* LUMA_MODS_H */
