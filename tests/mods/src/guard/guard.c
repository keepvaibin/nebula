/* The guard's fault in each boundary kind (contract guard.md 1 and 4; F's ask of 2026-11-11 22:10). Built once per
   case with -DWHERE=<1..13> -DFAULT=<1..5> (guard_facts.h): mod id guard-<where>-<fault>, as build_guard_mods.sh names
   it.

   WHERE 1 before, 2 after, 3 wrap, 4 replace on MarioActor::control (every frame of play); 5 start; 6 stop; 7 a time
   service timer's event (frames, 2 after start); 8 a made class's `made` (class GuardShell: a JetTurtle made in place
   of every Kuribo a stage places); 9 that class's override of LiveActor::calcAnim; 10 a before hook on MR::getRandom
   run on another thread (a call of MR::getRandom(0, 16580) on the game thread starts it with the harness's
   thread_start; that thread calls MR::getRandom(0, 1658), whose hook faults there, inside a boundary on that thread;
   "worker_side 1" says it was not the game thread, "thread_back 1" that the thread's call came back); 11 a draw
   handler at LUMA_DRAW_PRESENT (every frame shown, the boot's too); 12 an audio voice's ENDED event (a name no file has:
   the placeholder chime's 120 ms, played from start; "play 0" says play took it); 13 a time service frame handler that
   faults only while the game holds its scene (LUMA_TIME_MENU: the test opens the pause menu; "menu 1" first).

   Facts: "started 1" once start is past (not in case 5, whose start faults); "entered 1" then the fault; "survived 1"
   must never appear; "again 1" if a boundary of the mod runs after its fault (it must not: the mod is off). Expected:
   the log's "[mod guard-W-F] GUARD:" line, a GUARD entry in the mod log with the row Guard.Caught, the take-out at the
   next frame (takeout facts: the harness's), and the game going on. Case 5: start refused (Validator.Lib.StartFaulted).
   Case 6: the fault comes when the mod is taken out (the harness's take-out or the session's end). */
#include "guard_facts.h"
#include <luma_time.h>

#ifndef WHERE
#error "WHERE is 1 to 13"
#endif

static int32_t done;

/* Once: the first run faults; any later run of a boundary of the mod is a fault of the guard. */
static void once(void) {
    if (done) {
        fact("again", 1);
        return;
    }
    done = 1;
    fault_here();
}

#if WHERE >= 1 && WHERE <= 4
static int32_t hook(LumaCall* call, void* user) {
    (void)user;
    once();
#if WHERE == 3 || WHERE == 4
    /* Reached only when there was no fault: the guard proceeds for a wrap or replace that faulted before it did. */
    g_core->proceed(call);
#else
    (void)call;
#endif
    return 0;
}
#endif

#if WHERE == 7
static const LumaTimeService* time_service;
static LumaTimeTimer timer;
static void due(void* user, const LumaEvent* event) {
    (void)user;
    (void)event;
    once();
}
#endif

#if WHERE == 11
#include <luma_draw.h>
static void drawn(void* user, const LumaDrawScreen* screen) {
    (void)user;
    (void)screen;
    once();
}
#endif

#if WHERE == 12
#include <luma_audio.h>
static void ended(void* user, const LumaEvent* event) {
    (void)user;
    (void)event;
    once();
}
#endif

#if WHERE == 13
static const LumaTimeService* time_service;
static void each_frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (now->state != LUMA_TIME_MENU) {
        return;
    }
    fact("menu", 1);
    once();
}
#endif

#if WHERE == 10
#include <luma_harness.h>
static const LumaHarness* harness;
static void worker(void* user);
static int32_t hook(LumaCall* call, void* user) {
    (void)user;
    const int32_t which = LUMA_ARG(call, 2, int32_t);
    if (which == 16580) {
        /* The harness's step, on the game thread: the thread starts now, well after start. */
        fact("thread", harness->thread_start(worker, 0));
        return 0;
    }
    if (which != 1658) {
        return 0;
    }
    fact("worker_side", g_core->game_thread() == 0);
    once();
    return 0;
}
static void worker(void* user) {
    (void)user;
    const LumaFunction* const random = g_core->function("MR::getRandom", "s32(s32, s32)");
    int32_t low = 0, high = 1658, result = 0;
    void* args[3] = {0, &low, &high};
    if (random != 0) {
        random->invoke(args, &result);
    }
    fact("thread_back", 1);
}
#endif

#if WHERE == 8 || WHERE == 9
static int32_t shell_class = -1;
static void made(void* object, void* data, void* user) {
    (void)object;
    (void)data;
    (void)user;
#if WHERE == 8
    once();
#endif
}
static int32_t on_calc(LumaCall* call, void* user) {
    (void)user;
#if WHERE == 9
    once();
#endif
    g_core->proceed(call);
    return 0;
}
static const LumaOverride overrides[] = {
    {"LiveActor::calcAnim", "void()", on_calc, 0},
};
/* Designated: builds on luma.h with and without the later fields (F's `gone`), whatever their order. */
static const LumaClassDef shell_def = {
    .size = sizeof(LumaClassDef),
    .name = "GuardShell",
    .base = "JetTurtle",
    .replaces = "Kuribo",
    .made = made,
    .overrides = overrides,
    .override_count = sizeof(overrides) / sizeof(overrides[0]),
};
#endif

static int32_t start(const LumaCore* core, const LumaMod* mod) {
    g_core = core;
    g_mod = mod;
#if WHERE == 5
    once();
#endif
#if WHERE == 7
    time_service = (const LumaTimeService*)core->service(mod, LUMA_TIME_NAME, LUMA_TIME_MAJOR, LUMA_TIME_MINOR);
    if (!time_service || time_service->timer(mod, LUMA_TIME_FRAMES, 2, 0, due, 0, &timer) != LUMA_PENDING) {
        fact("timer", 0);
        return 1;
    }
#endif
#if WHERE == 11
    const LumaDrawService* const draw = (const LumaDrawService*)core->service(mod, LUMA_DRAW_NAME, LUMA_DRAW_MAJOR, LUMA_DRAW_MINOR);
    if (draw == 0 || draw->at(mod, LUMA_DRAW_PRESENT, drawn, 0) != LUMA_OK) {
        fact("draw", 0);
        return 1;
    }
#endif
#if WHERE == 12
    const LumaAudioService* const audio = (const LumaAudioService*)core->service(mod, LUMA_AUDIO_NAME, LUMA_AUDIO_MAJOR, LUMA_AUDIO_MINOR);
    LumaHandle voice = 0;
    if (audio == 0) {
        fact("audio", 0);
        return 1;
    }
    fact("play", audio->play(mod, "guard-no-such-sound", 0, ended, 0, &voice));
#endif
#if WHERE == 13
    time_service = (const LumaTimeService*)core->service(mod, LUMA_TIME_NAME, LUMA_TIME_MAJOR, LUMA_TIME_MINOR);
    if (!time_service || time_service->on_frame(mod, each_frame, 0) != LUMA_OK) {
        fact("frame", 0);
        return 1;
    }
#endif
#if WHERE == 10
    harness = (const LumaHarness*)core->service(mod, LUMA_HARNESS_NAME, LUMA_HARNESS_MAJOR, LUMA_HARNESS_MINOR);
    if (harness == 0 || harness->size < sizeof(LumaHarness)) {
        fact("harness", 0);
        return 1;
    }
#endif
#if WHERE == 8 || WHERE == 9
    shell_class = core->define_class(mod, &shell_def);
    fact("defined", shell_class >= 0);
    if (shell_class < 0) {
        return 1;
    }
#endif
    fact("started", 1);
    return 0;
}

static void stop(void) {
#if WHERE == 6
    once();
#else
    fact("stopped", 1);
#endif
}

#if WHERE == 1
static const LumaImport imports[] = {LUMA_HOOK_ON("MarioActor::control", "void()", LUMA_BEFORE, hook)};
#elif WHERE == 2
static const LumaImport imports[] = {LUMA_HOOK_ON("MarioActor::control", "void()", LUMA_AFTER, hook)};
#elif WHERE == 3
static const LumaImport imports[] = {LUMA_HOOK_ON("MarioActor::control", "void()", LUMA_WRAP, hook)};
#elif WHERE == 4
static const LumaImport imports[] = {LUMA_HOOK_ON("MarioActor::control", "void()", LUMA_REPLACE, hook)};
#elif WHERE == 10
static const LumaImport imports[] = {LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_BEFORE, hook)};
#endif

#if (WHERE >= 1 && WHERE <= 4) || WHERE == 10
LUMA_MOD(imports, start, stop);
#else
LUMA_MOD_NO_IMPORTS(start, stop);
#endif
