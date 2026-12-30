/* Written by tools/lumacore/every_call.py from the SDK's headers: do not edit. */
#include "../../../../src/loader/lt.h"
#include <luma_achievements.h>
#include <luma_anim.h>
#include <luma_assets.h>
#include <luma_audio.h>
#include <luma_capture.h>
#include <luma_content_fx.h>
#include <luma_content_model.h>
#include <luma_display.h>
#include <luma_draw.h>
#include <luma_draw_inst.h>
#include <luma_draw_light.h>
#include <luma_draw_native.h>
#include <luma_draw_post.h>
#include <luma_draw_view.h>
#include <luma_events.h>
#include <luma_fs.h>
#include <luma_game.h>
#include <luma_input.h>
#include <luma_inspect.h>
#include <luma_mii.h>
#include <luma_mods.h>
#include <luma_movie.h>
#include <luma_net.h>
#include <luma_player.h>
#include <luma_presence.h>
#include <luma_save.h>
#include <luma_services.h>
#include <luma_state.h>
#include <luma_system.h>
#include <luma_time.h>
#include <luma_ui.h>
#include <luma_viewport.h>
#include <luma_xr.h>

#define ROOM 65536u
static void frame(void* user, const LumaTimeNow* now);
static uint64_t state = 0x9E3779B97F4A7C15ull;
static uint64_t next(void) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}
static unsigned rnd(unsigned n) {
    return (unsigned)((next() >> 20) % n);
}
/* A call's pointers: rooms of 64 KB from a ring, so that what a service reads past the call is never the mod's stack. */
static _Alignas(64) unsigned char rooms[256][ROOM];
static unsigned roomed;
static void* room(int in) {
    if (rnd(24) == 0) return 0;
    unsigned char* p = rooms[roomed++ % 256u];
    const unsigned kind = in ? rnd(4) : 0u;
    for (unsigned i = 0; i < ROOM / 8u; i++) ((uint64_t*)p)[i] = kind == 0 ? 0 : kind == 1 ? next() : kind == 2 ? ~0ull : 0x3F8000003F800000ull;
    return p;
}
static uint64_t any_int(void) {
    static const uint64_t odd[] = {0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 15, 16, 31, 32, 33, 63, 64, 65, 100, 127, 128, 255, 256, 257, 500,
        999, 1000, 1024, 4096, 16000, 48000, 65535, 65536, 1000000, 0x7FFFFFFFull, 0x80000000ull, 0xFFFFFFFFull, 0x100000000ull,
        0x7FFFFFFFFFFFFFFFull, 0x8000000000000000ull, ~0ull};
    return rnd(3) != 0 ? rnd(12) : rnd(8) == 0 ? next() : odd[rnd(sizeof(odd) / sizeof(odd[0]))];
}
static uint32_t any_small(void) {
    return rnd(8) != 0 ? rnd(8) : (uint32_t)any_int();
}
/* How many a list has: the truth is at most the room; one too long is said of the lists a service reads (in). */
static uint64_t any_count(int in) {
    const unsigned pick = rnd(in ? 20 : 16);
    return pick < 12 ? pick % 5u : pick < 15 ? 16u : pick == 15 ? 64u : pick == 16 ? 0xFFFFFFFFull : pick == 17 ? ~0ull : pick == 18 ? 0x80000000ull : 100000000ull;
}
/* A struct in three holds calm numbers, or a service that wants several good ones at once would only ever refuse. */
static int calm;
static float any_float(void) {
    static const uint32_t odd[] = {0u, 0x80000000u, 0x3F800000u, 0xBF800000u, 0x7F800000u, 0xFF800000u, 0x7FC00000u, 0xFFC00000u, 0x00000001u,
        0x7F7FFFFFu, 0xFF7FFFFFu, 0x34000000u, 0x4B800000u, 0x501502F9u, 0x43340000u, 0x43B40000u};
    union { uint32_t u; float f; } v;
    if (calm) return (float)(1 + rnd(127)) / 256.0f;
    if (rnd(3) != 0) return (float)((int)rnd(20001) - 10000) / (float)(1u << rnd(14));
    v.u = odd[rnd(sizeof(odd) / sizeof(odd[0]))];
    return v.f;
}
static void* floats(void) {
    float* p = (float*)room(0);
    for (unsigned i = 0; p != 0 && i < 256; i++) p[i] = any_float();
    return p;
}
static char longest[8192];
static const char* const text[] = {"", "a", "EggStarGalaxy", "AstroGalaxy", "FileSelect", "PeachCastleGardenGalaxy", "NoSuchGalaxy", "Mario", "MarioActor",
    "Kuribo", "Coin", "Wait", "Run", "every-call", "every-call/a", "content/a.png", "content/box.model", "content/../../x", "/", "\\", "C:\\x", "a.bin", "sound/a.wav",
    "SE_SY_PAUSE_ON", "BGM_EGG_STAR", "ViewCompleteEnding", "HitPoint", "Luma", "http://127.0.0.1:9/", "127.0.0.1", "::1", "%s%n%d", "a\nb\tc", "\xFF\xFE\x80", "\xED\xA0\x80",
    "\xE3\x83\x9E\xE3\x83\xAA\xE3\x82\xAA", " ", ".", "..", "con", "nul", "a:b", "0", "-1", "1e999", "{}", "{\"a\":1}", "AstroDome", "Marking", "Dossun", "CounterLife", "PauseMenu", "TxtTitle"};
static const char* any_text(void) {
    const unsigned pick = rnd(64);
    return pick == 0 ? 0 : pick < 3 ? longest : text[rnd(sizeof(text) / sizeof(text[0]))];
}
static void copy_text(char* to, unsigned room) {
    const char* from = any_text();
    unsigned i = 0;
    for (; from != 0 && from[i] != 0 && i + 1u < room; i++) to[i] = from[i];
    if (rnd(16) != 0) to[i] = 0;
}
static uint64_t any_handle(const uint64_t* pool, unsigned count) {
    const unsigned pick = rnd(20);
    if (pick == 0) return 0;
    if (pick == 1) return next();
    if (pick == 2) return any_int();
    return count == 0 ? 0 : pool[rnd(count < 16u ? count : 16u)];
}
static void* actors[64];
static unsigned actorCount;
static void* any_actor(void) {
    const unsigned pick = rnd(16);
    if (pick == 0 || actorCount == 0) return 0;
    if (pick == 1) return rooms[rnd(256)];
    return actors[rnd(actorCount)];
}
static uint64_t heard;
static void called(void* user, const void* what) {
    (void)user;
    (void)what;
    heard++;
}
static void draw_some(void);
static void drawn(void* user, const LumaDrawScreen* screen) {
    (void)user;
    (void)screen;
    draw_some();
}
static void note(unsigned which, long long status);
/* What a service writes stays within what the call said it may: the room behind it is compared with how it was. */
static _Alignas(64) unsigned char was[4][ROOM];
static uint64_t past;
static const char* label_of(unsigned which);
static void before_call(unsigned n, const void* p) {
    for (unsigned i = 0; p != 0 && i < ROOM / 8u; i++) ((uint64_t*)was[n])[i] = ((const uint64_t*)p)[i];
}
static uint64_t stride(unsigned n, uint64_t least) {
    const uint32_t size = *(const uint32_t*)was[n];
    return size > least ? size : least;
}
static void after_call(unsigned n, const void* p, uint64_t may, unsigned which) {
    if (p == 0) return;
    for (uint64_t i = may; i < ROOM; i++) {
        if ((i & 7u) == 0) {
            while (i + 8u <= ROOM && ((const uint64_t*)p)[i / 8u] == ((const uint64_t*)was[n])[i / 8u]) i += 8u;
            if (i >= ROOM) return;
        }
        if (((const unsigned char*)p)[i] == was[n][i]) continue;
        if (past++ < 20) {
            char line[200];
            char* at = lt_put(line, "wrote past: ");
            at = lt_put(at, label_of(which));
            at = lt_put(at, " may ");
            at = lt_num(at, (long long)may);
            at = lt_put(at, " wrote at ");
            at = lt_num(at, (long long)i);
            *at = 0;
            lt_core->log(lt_mod, line);
        }
        return;
    }
}

static uint64_t pool_LumaAnimPlay[16]; static unsigned pooled_LumaAnimPlay;
static uint64_t any_LumaAnimPlay(void) { return any_handle(pool_LumaAnimPlay, pooled_LumaAnimPlay); }
static void keep_LumaAnimPlay(uint64_t h) { if (h != 0) pool_LumaAnimPlay[pooled_LumaAnimPlay++ % 16u] = h; }
static uint64_t pool_LumaContentFxEffect[16]; static unsigned pooled_LumaContentFxEffect;
static uint64_t any_LumaContentFxEffect(void) { return any_handle(pool_LumaContentFxEffect, pooled_LumaContentFxEffect); }
static void keep_LumaContentFxEffect(uint64_t h) { if (h != 0) pool_LumaContentFxEffect[pooled_LumaContentFxEffect++ % 16u] = h; }
static uint64_t pool_LumaContentModel[16]; static unsigned pooled_LumaContentModel;
static uint64_t any_LumaContentModel(void) { return any_handle(pool_LumaContentModel, pooled_LumaContentModel); }
static void keep_LumaContentModel(uint64_t h) { if (h != 0) pool_LumaContentModel[pooled_LumaContentModel++ % 16u] = h; }
static uint64_t pool_LumaDisplay[16]; static unsigned pooled_LumaDisplay;
static uint64_t any_LumaDisplay(void) { return any_handle(pool_LumaDisplay, pooled_LumaDisplay); }
static void keep_LumaDisplay(uint64_t h) { if (h != 0) pool_LumaDisplay[pooled_LumaDisplay++ % 16u] = h; }
static uint64_t pool_LumaDrawFont[16]; static unsigned pooled_LumaDrawFont;
static uint64_t any_LumaDrawFont(void) { return any_handle(pool_LumaDrawFont, pooled_LumaDrawFont); }
static void keep_LumaDrawFont(uint64_t h) { if (h != 0) pool_LumaDrawFont[pooled_LumaDrawFont++ % 16u] = h; }
static uint64_t pool_LumaDrawInst[16]; static unsigned pooled_LumaDrawInst;
static uint64_t any_LumaDrawInst(void) { return any_handle(pool_LumaDrawInst, pooled_LumaDrawInst); }
static void keep_LumaDrawInst(uint64_t h) { if (h != 0) pool_LumaDrawInst[pooled_LumaDrawInst++ % 16u] = h; }
static uint64_t pool_LumaDrawLight[16]; static unsigned pooled_LumaDrawLight;
static uint64_t any_LumaDrawLight(void) { return any_handle(pool_LumaDrawLight, pooled_LumaDrawLight); }
static void keep_LumaDrawLight(uint64_t h) { if (h != 0) pool_LumaDrawLight[pooled_LumaDrawLight++ % 16u] = h; }
static uint64_t pool_LumaDrawNativeTraced[16]; static unsigned pooled_LumaDrawNativeTraced;
static uint64_t any_LumaDrawNativeTraced(void) { return any_handle(pool_LumaDrawNativeTraced, pooled_LumaDrawNativeTraced); }
static void keep_LumaDrawNativeTraced(uint64_t h) { if (h != 0) pool_LumaDrawNativeTraced[pooled_LumaDrawNativeTraced++ % 16u] = h; }
static uint64_t pool_LumaDrawPostProgram[16]; static unsigned pooled_LumaDrawPostProgram;
static uint64_t any_LumaDrawPostProgram(void) { return any_handle(pool_LumaDrawPostProgram, pooled_LumaDrawPostProgram); }
static void keep_LumaDrawPostProgram(uint64_t h) { if (h != 0) pool_LumaDrawPostProgram[pooled_LumaDrawPostProgram++ % 16u] = h; }
static uint64_t pool_LumaDrawTexture[16]; static unsigned pooled_LumaDrawTexture;
static uint64_t any_LumaDrawTexture(void) { return any_handle(pool_LumaDrawTexture, pooled_LumaDrawTexture); }
static void keep_LumaDrawTexture(uint64_t h) { if (h != 0) pool_LumaDrawTexture[pooled_LumaDrawTexture++ % 16u] = h; }
static uint64_t pool_LumaDrawViewRegion[16]; static unsigned pooled_LumaDrawViewRegion;
static uint64_t any_LumaDrawViewRegion(void) { return any_handle(pool_LumaDrawViewRegion, pooled_LumaDrawViewRegion); }
static void keep_LumaDrawViewRegion(uint64_t h) { if (h != 0) pool_LumaDrawViewRegion[pooled_LumaDrawViewRegion++ % 16u] = h; }
static uint64_t pool_LumaGameCollider[16]; static unsigned pooled_LumaGameCollider;
static uint64_t any_LumaGameCollider(void) { return any_handle(pool_LumaGameCollider, pooled_LumaGameCollider); }
static void keep_LumaGameCollider(uint64_t h) { if (h != 0) pool_LumaGameCollider[pooled_LumaGameCollider++ % 16u] = h; }
static uint64_t pool_LumaGameTextReplacement[16]; static unsigned pooled_LumaGameTextReplacement;
static uint64_t any_LumaGameTextReplacement(void) { return any_handle(pool_LumaGameTextReplacement, pooled_LumaGameTextReplacement); }
static void keep_LumaGameTextReplacement(uint64_t h) { if (h != 0) pool_LumaGameTextReplacement[pooled_LumaGameTextReplacement++ % 16u] = h; }
static uint64_t pool_LumaHandle[16]; static unsigned pooled_LumaHandle;
static uint64_t any_LumaHandle(void) { return any_handle(pool_LumaHandle, pooled_LumaHandle); }
static void keep_LumaHandle(uint64_t h) { if (h != 0) pool_LumaHandle[pooled_LumaHandle++ % 16u] = h; }
static uint64_t pool_LumaInputAction[16]; static unsigned pooled_LumaInputAction;
static uint64_t any_LumaInputAction(void) { return any_handle(pool_LumaInputAction, pooled_LumaInputAction); }
static void keep_LumaInputAction(uint64_t h) { if (h != 0) pool_LumaInputAction[pooled_LumaInputAction++ % 16u] = h; }
static uint64_t pool_LumaInputInject[16]; static unsigned pooled_LumaInputInject;
static uint64_t any_LumaInputInject(void) { return any_handle(pool_LumaInputInject, pooled_LumaInputInject); }
static void keep_LumaInputInject(uint64_t h) { if (h != 0) pool_LumaInputInject[pooled_LumaInputInject++ % 16u] = h; }
static uint64_t pool_LumaMiiHead[16]; static unsigned pooled_LumaMiiHead;
static uint64_t any_LumaMiiHead(void) { return any_handle(pool_LumaMiiHead, pooled_LumaMiiHead); }
static void keep_LumaMiiHead(uint64_t h) { if (h != 0) pool_LumaMiiHead[pooled_LumaMiiHead++ % 16u] = h; }
static uint64_t pool_LumaMovie[16]; static unsigned pooled_LumaMovie;
static uint64_t any_LumaMovie(void) { return any_handle(pool_LumaMovie, pooled_LumaMovie); }
static void keep_LumaMovie(uint64_t h) { if (h != 0) pool_LumaMovie[pooled_LumaMovie++ % 16u] = h; }
static uint64_t pool_LumaState[16]; static unsigned pooled_LumaState;
static uint64_t any_LumaState(void) { return any_handle(pool_LumaState, pooled_LumaState); }
static void keep_LumaState(uint64_t h) { if (h != 0) pool_LumaState[pooled_LumaState++ % 16u] = h; }
static uint64_t pool_LumaTimeTimer[16]; static unsigned pooled_LumaTimeTimer;
static uint64_t any_LumaTimeTimer(void) { return any_handle(pool_LumaTimeTimer, pooled_LumaTimeTimer); }
static void keep_LumaTimeTimer(uint64_t h) { if (h != 0) pool_LumaTimeTimer[pooled_LumaTimeTimer++ % 16u] = h; }
static uint64_t pool_LumaUiPane[16]; static unsigned pooled_LumaUiPane;
static uint64_t any_LumaUiPane(void) { return any_handle(pool_LumaUiPane, pooled_LumaUiPane); }
static void keep_LumaUiPane(uint64_t h) { if (h != 0) pool_LumaUiPane[pooled_LumaUiPane++ % 16u] = h; }
static uint64_t pool_LumaUiPanel[16]; static unsigned pooled_LumaUiPanel;
static uint64_t any_LumaUiPanel(void) { return any_handle(pool_LumaUiPanel, pooled_LumaUiPanel); }
static void keep_LumaUiPanel(uint64_t h) { if (h != 0) pool_LumaUiPanel[pooled_LumaUiPanel++ % 16u] = h; }
static uint64_t pool_LumaUiScreen[16]; static unsigned pooled_LumaUiScreen;
static uint64_t any_LumaUiScreen(void) { return any_handle(pool_LumaUiScreen, pooled_LumaUiScreen); }
static void keep_LumaUiScreen(uint64_t h) { if (h != 0) pool_LumaUiScreen[pooled_LumaUiScreen++ % 16u] = h; }
static uint64_t pool_LumaViewportRegion[16]; static unsigned pooled_LumaViewportRegion;
static uint64_t any_LumaViewportRegion(void) { return any_handle(pool_LumaViewportRegion, pooled_LumaViewportRegion); }
static void keep_LumaViewportRegion(uint64_t h) { if (h != 0) pool_LumaViewportRegion[pooled_LumaViewportRegion++ % 16u] = h; }
static void fill_LumaAchievement(LumaAchievement* p, int deep);
static void fill_LumaAnimHow(LumaAnimHow* p, int deep);
static void fill_LumaAssetInfo(LumaAssetInfo* p, int deep);
static void fill_LumaAssetFile(LumaAssetFile* p, int deep);
static void fill_LumaAudioPlace(LumaAudioPlace* p, int deep);
static void fill_LumaAudioPlay(LumaAudioPlay* p, int deep);
static void fill_LumaAudioStreamDesc(LumaAudioStreamDesc* p, int deep);
static void fill_LumaAudioMicrophoneDevice(LumaAudioMicrophoneDevice* p, int deep);
static void fill_LumaAudioMicrophoneDesc(LumaAudioMicrophoneDesc* p, int deep);
static void fill_LumaCaptureCameraDesc(LumaCaptureCameraDesc* p, int deep);
static void fill_LumaCaptureCameraFrame(LumaCaptureCameraFrame* p, int deep);
static void fill_LumaPlayerPart(LumaPlayerPart* p, int deep);
static void fill_LumaContentModelPose(LumaContentModelPose* p, int deep);
static void fill_LumaDisplayInfo(LumaDisplayInfo* p, int deep);
static void fill_LumaDisplayDesc(LumaDisplayDesc* p, int deep);
static void fill_LumaDisplayState(LumaDisplayState* p, int deep);
static void fill_LumaDisplayTouch(LumaDisplayTouch* p, int deep);
static void fill_LumaDisplayMouse(LumaDisplayMouse* p, int deep);
static void fill_LumaDisplayPen(LumaDisplayPen* p, int deep);
static void fill_LumaDrawVec2(LumaDrawVec2* p, int deep);
static void fill_LumaDrawVec3(LumaDrawVec3* p, int deep);
static void fill_LumaDrawRect(LumaDrawRect* p, int deep);
static void fill_LumaDrawScreen(LumaDrawScreen* p, int deep);
static void fill_LumaDrawRay(LumaDrawRay* p, int deep);
static void fill_LumaDrawLightDesc(LumaDrawLightDesc* p, int deep);
static void fill_LumaDrawSun(LumaDrawSun* p, int deep);
static void fill_LumaDrawFog(LumaDrawFog* p, int deep);
static void fill_LumaDrawNativeD3D12(LumaDrawNativeD3D12* p, int deep);
static void fill_LumaDrawNativeVulkan(LumaDrawNativeVulkan* p, int deep);
static void fill_LumaDrawNativeD3D11(LumaDrawNativeD3D11* p, int deep);
static void fill_LumaDrawNativeMetal(LumaDrawNativeMetal* p, int deep);
static void fill_LumaDrawNativeFrame(LumaDrawNativeFrame* p, int deep);
static void fill_LumaDrawNativeVertex(LumaDrawNativeVertex* p, int deep);
static void fill_LumaDrawNativeMesh(LumaDrawNativeMesh* p, int deep);
static void fill_LumaDrawViewEye(LumaDrawViewEye* p, int deep);
static void fill_LumaDrawViewCamera(LumaDrawViewCamera* p, int deep);
static void fill_LumaDrawViewLook(LumaDrawViewLook* p, int deep);
static void fill_LumaDrawViewStage(LumaDrawViewStage* p, int deep);
static void fill_LumaEventsGame(LumaEventsGame* p, int deep);
static void fill_LumaGameTextOptions(LumaGameTextOptions* p, int deep);
static void fill_LumaGameGalaxy(LumaGameGalaxy* p, int deep);
static void fill_LumaGameFlag(LumaGameFlag* p, int deep);
static void fill_LumaGameComet(LumaGameComet* p, int deep);
static void fill_LumaGameColliderDesc(LumaGameColliderDesc* p, int deep);
static void fill_LumaGameProgress(LumaGameProgress* p, int deep);
static void fill_LumaInputState(LumaInputState* p, int deep);
static void fill_LumaInputGame(LumaInputGame* p, int deep);
static void fill_LumaInputLook(LumaInputLook* p, int deep);
static void fill_LumaInputMouse(LumaInputMouse* p, int deep);
static void fill_LumaInputTextRequest(LumaInputTextRequest* p, int deep);
static void fill_LumaInputRumble(LumaInputRumble* p, int deep);
static void fill_LumaInputMotion(LumaInputMotion* p, int deep);
static void fill_LumaInputTouch(LumaInputTouch* p, int deep);
static void fill_LumaInputController(LumaInputController* p, int deep);
static void fill_LumaInputKey(LumaInputKey* p, int deep);
static void fill_LumaInputDeviceInfo(LumaInputDeviceInfo* p, int deep);
static void fill_LumaInspectStage(LumaInspectStage* p, int deep);
static void fill_LumaInspectNow(LumaInspectNow* p, int deep);
static void fill_LumaInspectActor(LumaInspectActor* p, int deep);
static void fill_LumaInspectTri(LumaInspectTri* p, int deep);
static void fill_LumaInspectGravity(LumaInspectGravity* p, int deep);
static void fill_LumaInspectArea(LumaInspectArea* p, int deep);
static void fill_LumaInspectSensor(LumaInspectSensor* p, int deep);
static void fill_LumaInspectRail(LumaInspectRail* p, int deep);
static void fill_LumaInspectPoint(LumaInspectPoint* p, int deep);
static void fill_LumaInspectSwitch(LumaInspectSwitch* p, int deep);
static void fill_LumaMiiFaceOverride(LumaMiiFaceOverride* p, int deep);
static void fill_LumaMiiPartLook(LumaMiiPartLook* p, int deep);
static void fill_LumaMiiInfo(LumaMiiInfo* p, int deep);
static void fill_LumaModsInfo(LumaModsInfo* p, int deep);
static void fill_LumaModsStats(LumaModsStats* p, int deep);
static void fill_LumaModsChoice(LumaModsChoice* p, int deep);
static void fill_LumaNetPeer(LumaNetPeer* p, int deep);
static void fill_LumaNetHeader(LumaNetHeader* p, int deep);
static void fill_LumaNetHttpRequest(LumaNetHttpRequest* p, int deep);
static void fill_LumaNetWsRequest(LumaNetWsRequest* p, int deep);
static void fill_LumaPlayerInit(LumaPlayerInit* p, int deep);
static void fill_LumaPlayerInputState(LumaPlayerInputState* p, int deep);
static void fill_LumaPlayerRespawn(LumaPlayerRespawn* p, int deep);
static void fill_LumaPlayerConstant(LumaPlayerConstant* p, int deep);
static void fill_LumaPlayerTuning(LumaPlayerTuning* p, int deep);
static void fill_LumaPresenceActivity(LumaPresenceActivity* p, int deep);
static void fill_LumaPresenceJoin(LumaPresenceJoin* p, int deep);
static void fill_LumaServiceTable(LumaServiceTable* p, int deep);
static void fill_LumaEvent(LumaEvent* p, int deep);
static void fill_LumaStateInfo(LumaStateInfo* p, int deep);
static void fill_LumaSystemSettings(LumaSystemSettings* p, int deep);
static void fill_LumaSystemFacts(LumaSystemFacts* p, int deep);
static void fill_LumaSystemDisplay(LumaSystemDisplay* p, int deep);
static void fill_LumaTimeNow(LumaTimeNow* p, int deep);
static void fill_LumaTimeWall(LumaTimeWall* p, int deep);
static void fill_LumaUiMenuRow(LumaUiMenuRow* p, int deep);
static void fill_LumaUiPanelRow(LumaUiPanelRow* p, int deep);
static void fill_LumaViewportRect(LumaViewportRect* p, int deep);
static void fill_LumaViewportArea(LumaViewportArea* p, int deep);
static void fill_LumaViewportStyle(LumaViewportStyle* p, int deep);
static void fill_LumaXrPose(LumaXrPose* p, int deep);
static void fill_LumaXrHand(LumaXrHand* p, int deep);
static void fill_LumaXrEye(LumaXrEye* p, int deep);
static LumaAchievement* some_LumaAchievement(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAchievement* p = (LumaAchievement*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAchievement(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAnimHow* some_LumaAnimHow(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAnimHow* p = (LumaAnimHow*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAnimHow(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAssetInfo* some_LumaAssetInfo(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAssetInfo* p = (LumaAssetInfo*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAssetInfo(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAssetFile* some_LumaAssetFile(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAssetFile* p = (LumaAssetFile*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAssetFile(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaAudioPlace* some_LumaAudioPlace(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAudioPlace* p = (LumaAudioPlace*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAudioPlace(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAudioPlay* some_LumaAudioPlay(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAudioPlay* p = (LumaAudioPlay*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAudioPlay(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAudioStreamDesc* some_LumaAudioStreamDesc(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAudioStreamDesc* p = (LumaAudioStreamDesc*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAudioStreamDesc(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAudioMicrophoneDevice* some_LumaAudioMicrophoneDevice(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAudioMicrophoneDevice* p = (LumaAudioMicrophoneDevice*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAudioMicrophoneDevice(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaAudioMicrophoneDesc* some_LumaAudioMicrophoneDesc(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaAudioMicrophoneDesc* p = (LumaAudioMicrophoneDesc*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaAudioMicrophoneDesc(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaCaptureCameraDesc* some_LumaCaptureCameraDesc(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaCaptureCameraDesc* p = (LumaCaptureCameraDesc*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaCaptureCameraDesc(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaCaptureCameraFrame* some_LumaCaptureCameraFrame(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaCaptureCameraFrame* p = (LumaCaptureCameraFrame*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaCaptureCameraFrame(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPlayerPart* some_LumaPlayerPart(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPlayerPart* p = (LumaPlayerPart*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPlayerPart(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaContentModelPose* some_LumaContentModelPose(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaContentModelPose* p = (LumaContentModelPose*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaContentModelPose(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDisplayInfo* some_LumaDisplayInfo(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDisplayInfo* p = (LumaDisplayInfo*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDisplayInfo(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDisplayDesc* some_LumaDisplayDesc(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDisplayDesc* p = (LumaDisplayDesc*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDisplayDesc(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDisplayState* some_LumaDisplayState(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDisplayState* p = (LumaDisplayState*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDisplayState(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDisplayTouch* some_LumaDisplayTouch(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDisplayTouch* p = (LumaDisplayTouch*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDisplayTouch(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDisplayMouse* some_LumaDisplayMouse(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDisplayMouse* p = (LumaDisplayMouse*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDisplayMouse(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDisplayPen* some_LumaDisplayPen(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDisplayPen* p = (LumaDisplayPen*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDisplayPen(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawVec2* some_LumaDrawVec2(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawVec2* p = (LumaDrawVec2*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawVec2(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawVec3* some_LumaDrawVec3(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawVec3* p = (LumaDrawVec3*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawVec3(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawRect* some_LumaDrawRect(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawRect* p = (LumaDrawRect*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawRect(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawScreen* some_LumaDrawScreen(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawScreen* p = (LumaDrawScreen*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawScreen(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDrawRay* some_LumaDrawRay(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawRay* p = (LumaDrawRay*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawRay(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawLightDesc* some_LumaDrawLightDesc(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawLightDesc* p = (LumaDrawLightDesc*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawLightDesc(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDrawSun* some_LumaDrawSun(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawSun* p = (LumaDrawSun*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawSun(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDrawFog* some_LumaDrawFog(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawFog* p = (LumaDrawFog*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawFog(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDrawNativeD3D12* some_LumaDrawNativeD3D12(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeD3D12* p = (LumaDrawNativeD3D12*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeD3D12(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawNativeVulkan* some_LumaDrawNativeVulkan(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeVulkan* p = (LumaDrawNativeVulkan*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeVulkan(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawNativeD3D11* some_LumaDrawNativeD3D11(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeD3D11* p = (LumaDrawNativeD3D11*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeD3D11(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawNativeMetal* some_LumaDrawNativeMetal(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeMetal* p = (LumaDrawNativeMetal*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeMetal(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawNativeFrame* some_LumaDrawNativeFrame(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeFrame* p = (LumaDrawNativeFrame*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeFrame(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDrawNativeVertex* some_LumaDrawNativeVertex(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeVertex* p = (LumaDrawNativeVertex*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeVertex(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawNativeMesh* some_LumaDrawNativeMesh(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawNativeMesh* p = (LumaDrawNativeMesh*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawNativeMesh(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaDrawViewEye* some_LumaDrawViewEye(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawViewEye* p = (LumaDrawViewEye*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawViewEye(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawViewCamera* some_LumaDrawViewCamera(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawViewCamera* p = (LumaDrawViewCamera*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawViewCamera(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawViewLook* some_LumaDrawViewLook(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawViewLook* p = (LumaDrawViewLook*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawViewLook(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaDrawViewStage* some_LumaDrawViewStage(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaDrawViewStage* p = (LumaDrawViewStage*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaDrawViewStage(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaEventsGame* some_LumaEventsGame(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaEventsGame* p = (LumaEventsGame*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaEventsGame(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaGameTextOptions* some_LumaGameTextOptions(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaGameTextOptions* p = (LumaGameTextOptions*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaGameTextOptions(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaGameGalaxy* some_LumaGameGalaxy(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaGameGalaxy* p = (LumaGameGalaxy*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaGameGalaxy(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaGameFlag* some_LumaGameFlag(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaGameFlag* p = (LumaGameFlag*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaGameFlag(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaGameComet* some_LumaGameComet(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaGameComet* p = (LumaGameComet*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaGameComet(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaGameColliderDesc* some_LumaGameColliderDesc(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaGameColliderDesc* p = (LumaGameColliderDesc*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaGameColliderDesc(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaGameProgress* some_LumaGameProgress(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaGameProgress* p = (LumaGameProgress*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaGameProgress(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputState* some_LumaInputState(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputState* p = (LumaInputState*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputState(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputGame* some_LumaInputGame(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputGame* p = (LumaInputGame*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputGame(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputLook* some_LumaInputLook(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputLook* p = (LumaInputLook*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputLook(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputMouse* some_LumaInputMouse(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputMouse* p = (LumaInputMouse*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputMouse(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputTextRequest* some_LumaInputTextRequest(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputTextRequest* p = (LumaInputTextRequest*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputTextRequest(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputRumble* some_LumaInputRumble(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputRumble* p = (LumaInputRumble*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputRumble(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputMotion* some_LumaInputMotion(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputMotion* p = (LumaInputMotion*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputMotion(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputTouch* some_LumaInputTouch(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputTouch* p = (LumaInputTouch*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputTouch(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputController* some_LumaInputController(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputController* p = (LumaInputController*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputController(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputKey* some_LumaInputKey(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputKey* p = (LumaInputKey*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputKey(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInputDeviceInfo* some_LumaInputDeviceInfo(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInputDeviceInfo* p = (LumaInputDeviceInfo*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInputDeviceInfo(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectStage* some_LumaInspectStage(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectStage* p = (LumaInspectStage*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectStage(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectNow* some_LumaInspectNow(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectNow* p = (LumaInspectNow*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectNow(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectActor* some_LumaInspectActor(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectActor* p = (LumaInspectActor*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectActor(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectTri* some_LumaInspectTri(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectTri* p = (LumaInspectTri*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectTri(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectGravity* some_LumaInspectGravity(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectGravity* p = (LumaInspectGravity*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectGravity(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectArea* some_LumaInspectArea(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectArea* p = (LumaInspectArea*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectArea(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectSensor* some_LumaInspectSensor(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectSensor* p = (LumaInspectSensor*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectSensor(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectRail* some_LumaInspectRail(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectRail* p = (LumaInspectRail*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectRail(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectPoint* some_LumaInspectPoint(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectPoint* p = (LumaInspectPoint*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectPoint(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaInspectSwitch* some_LumaInspectSwitch(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaInspectSwitch* p = (LumaInspectSwitch*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaInspectSwitch(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaMiiFaceOverride* some_LumaMiiFaceOverride(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaMiiFaceOverride* p = (LumaMiiFaceOverride*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaMiiFaceOverride(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaMiiPartLook* some_LumaMiiPartLook(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaMiiPartLook* p = (LumaMiiPartLook*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaMiiPartLook(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaMiiInfo* some_LumaMiiInfo(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaMiiInfo* p = (LumaMiiInfo*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaMiiInfo(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaModsInfo* some_LumaModsInfo(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaModsInfo* p = (LumaModsInfo*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaModsInfo(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaModsStats* some_LumaModsStats(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaModsStats* p = (LumaModsStats*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaModsStats(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaModsChoice* some_LumaModsChoice(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaModsChoice* p = (LumaModsChoice*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaModsChoice(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaNetPeer* some_LumaNetPeer(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaNetPeer* p = (LumaNetPeer*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaNetPeer(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaNetHeader* some_LumaNetHeader(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaNetHeader* p = (LumaNetHeader*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaNetHeader(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaNetHttpRequest* some_LumaNetHttpRequest(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaNetHttpRequest* p = (LumaNetHttpRequest*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaNetHttpRequest(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaNetWsRequest* some_LumaNetWsRequest(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaNetWsRequest* p = (LumaNetWsRequest*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaNetWsRequest(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPlayerInit* some_LumaPlayerInit(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPlayerInit* p = (LumaPlayerInit*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPlayerInit(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPlayerInputState* some_LumaPlayerInputState(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPlayerInputState* p = (LumaPlayerInputState*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPlayerInputState(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPlayerRespawn* some_LumaPlayerRespawn(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPlayerRespawn* p = (LumaPlayerRespawn*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPlayerRespawn(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPlayerConstant* some_LumaPlayerConstant(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPlayerConstant* p = (LumaPlayerConstant*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPlayerConstant(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaPlayerTuning* some_LumaPlayerTuning(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPlayerTuning* p = (LumaPlayerTuning*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPlayerTuning(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPresenceActivity* some_LumaPresenceActivity(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPresenceActivity* p = (LumaPresenceActivity*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPresenceActivity(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaPresenceJoin* some_LumaPresenceJoin(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaPresenceJoin* p = (LumaPresenceJoin*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaPresenceJoin(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaServiceTable* some_LumaServiceTable(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaServiceTable* p = (LumaServiceTable*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaServiceTable(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaEvent* some_LumaEvent(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaEvent* p = (LumaEvent*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaEvent(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaStateInfo* some_LumaStateInfo(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaStateInfo* p = (LumaStateInfo*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaStateInfo(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaSystemSettings* some_LumaSystemSettings(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaSystemSettings* p = (LumaSystemSettings*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaSystemSettings(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaSystemFacts* some_LumaSystemFacts(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaSystemFacts* p = (LumaSystemFacts*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaSystemFacts(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaSystemDisplay* some_LumaSystemDisplay(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaSystemDisplay* p = (LumaSystemDisplay*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaSystemDisplay(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaTimeNow* some_LumaTimeNow(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaTimeNow* p = (LumaTimeNow*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaTimeNow(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaTimeWall* some_LumaTimeWall(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaTimeWall* p = (LumaTimeWall*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaTimeWall(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaUiMenuRow* some_LumaUiMenuRow(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaUiMenuRow* p = (LumaUiMenuRow*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaUiMenuRow(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaUiPanelRow* some_LumaUiPanelRow(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaUiPanelRow* p = (LumaUiPanelRow*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaUiPanelRow(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaViewportRect* some_LumaViewportRect(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaViewportRect* p = (LumaViewportRect*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaViewportRect(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaViewportArea* some_LumaViewportArea(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaViewportArea* p = (LumaViewportArea*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaViewportArea(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaViewportStyle* some_LumaViewportStyle(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaViewportStyle* p = (LumaViewportStyle*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaViewportStyle(p + i, deep + 1);
    else for (unsigned i = 0; i < ROOM / sizeof(*p); i++) p[i].size = sizeof(*p);
    if (rnd(16) == 0) p->size = in == 2 ? (uint32_t)rnd(ROOM / 64u + 1u) : (uint32_t)any_int();
    calm = before;
    return p;
}
static LumaXrPose* some_LumaXrPose(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaXrPose* p = (LumaXrPose*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaXrPose(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaXrHand* some_LumaXrHand(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaXrHand* p = (LumaXrHand*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaXrHand(p + i, deep + 1);
    calm = before;
    return p;
}
static LumaXrEye* some_LumaXrEye(int in, int deep) {
    if (rnd(24) == 0) return 0;
    LumaXrEye* p = (LumaXrEye*)room(0);
    if (p == 0) return 0;
    const int before = calm;
    if (deep == 0) calm = rnd(3) == 0;
    if (in == 1) for (unsigned i = 0; i < 4; i++) fill_LumaXrEye(p + i, deep + 1);
    calm = before;
    return p;
}
static void fill_LumaAchievement(LumaAchievement* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->id, sizeof(p->id));
    copy_text(p->name, sizeof(p->name));
    copy_text(p->description, sizeof(p->description));
    p->date = (int32_t)any_int();
    p->vanilla = (uint32_t)any_int();
    p->hidden = (uint32_t)any_int();
}
static void fill_LumaAnimHow(LumaAnimHow* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->rate = any_float();
    p->blend = (int32_t)any_int();
    p->loop = (uint32_t)any_int();
    p->start = any_float();
    p->mark_count = (uint32_t)any_int();
    *(const void**)&p->marks = (const float*)floats();
    *(const void**)&p->mask_joint = any_text();
}
static void fill_LumaAssetInfo(LumaAssetInfo* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->folder = (uint32_t)any_int();
    p->archive = (uint32_t)any_int();
    p->kind = (uint32_t)any_int();
    p->from_mod = (uint32_t)any_int();
    p->entries = (uint32_t)any_int();
    p->bytes = (uint64_t)any_int();
}
static void fill_LumaAssetFile(LumaAssetFile* p, int deep) {
    (void)deep;
    *(const void**)&p->path = any_text();
    *(const void**)&p->data = (void*)room(1);
    p->bytes = (uint64_t)any_count(1);
}
static void fill_LumaAudioPlace(LumaAudioPlace* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->follow = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaAudioPlay(LumaAudioPlay* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->volume = any_float();
    p->pitch = any_float();
    p->bus = (uint32_t)any_int();
    p->loop = (int32_t)any_int();
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaAudioStreamDesc(LumaAudioStreamDesc* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->rate = (uint32_t)any_int();
    p->channels = (uint32_t)any_int();
    p->bus = (uint32_t)any_int();
    p->volume = any_float();
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaAudioMicrophoneDevice(LumaAudioMicrophoneDevice* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->is_default = (uint32_t)any_int();
    p->kind = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
    copy_text(p->id, sizeof(p->id));
    copy_text(p->name, sizeof(p->name));
}
static void fill_LumaAudioMicrophoneDesc(LumaAudioMicrophoneDesc* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->rate = (uint32_t)any_int();
    p->channels = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaCaptureCameraDesc(LumaCaptureCameraDesc* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->width = (uint32_t)any_int();
    p->height = (uint32_t)any_int();
    p->fps = (uint32_t)any_int();
}
static void fill_LumaCaptureCameraFrame(LumaCaptureCameraFrame* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->width = (uint32_t)any_int();
    p->height = (uint32_t)any_int();
    p->stride = (uint32_t)any_int();
    p->time_ns = (uint64_t)any_int();
    *(const void**)&p->pixels = (void*)room(1);
}
static void fill_LumaPlayerPart(LumaPlayerPart* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    *(const void**)&p->name = any_text();
    *(const void**)&p->joint = any_text();
}
static void fill_LumaContentModelPose(LumaContentModelPose* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->rot) / sizeof(float); i++) ((float*)p->rot)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->scale) / sizeof(float); i++) ((float*)p->scale)[i] = any_float();
}
static void fill_LumaDisplayInfo(LumaDisplayInfo* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->w = (uint32_t)any_int();
    p->h = (uint32_t)any_int();
    p->hz = any_float();
    p->dpi_scale = any_float();
    p->orientation = (LumaDisplayOrientation)any_small();
    p->safe_left = any_float();
    p->safe_top = any_float();
    p->safe_right = any_float();
    p->safe_bottom = any_float();
    p->is_primary = (uint32_t)any_int();
    p->is_touch = (uint32_t)any_int();
    p->id = (uint64_t)any_int();
    copy_text(p->name, sizeof(p->name));
}
static void fill_LumaDisplayDesc(LumaDisplayDesc* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (LumaDisplayKind)any_small();
    p->screen = (uint64_t)any_int();
    p->w = (uint32_t)any_int();
    p->h = (uint32_t)any_int();
    p->flags = (uint32_t)any_int();
    p->update = (LumaDisplayUpdate)any_small();
    p->resolution_scale = any_float();
    p->clear = (uint32_t)next();
    *(const void**)&p->title = any_text();
}
static void fill_LumaDisplayState(LumaDisplayState* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (LumaDisplayKind)any_small();
    p->w = (uint32_t)any_int();
    p->h = (uint32_t)any_int();
    p->units_w = any_float();
    p->units_h = any_float();
    p->hz = any_float();
    p->dpi_scale = any_float();
    p->orientation = (LumaDisplayOrientation)any_small();
    p->safe_left = any_float();
    p->safe_top = any_float();
    p->safe_right = any_float();
    p->safe_bottom = any_float();
    p->resolution_scale = any_float();
    p->update = (LumaDisplayUpdate)any_small();
    p->showing = (uint32_t)any_int();
    p->focused = (uint32_t)any_int();
    p->screen = (uint64_t)any_int();
    p->pictures = (uint64_t)any_int();
}
static void fill_LumaDisplayTouch(LumaDisplayTouch* p, int deep) {
    (void)deep;
    p->finger = (uint32_t)any_int();
    p->x = any_float();
    p->y = any_float();
    p->px = any_float();
    p->py = any_float();
    p->pressure = any_float();
    p->cancelled = (uint32_t)any_int();
}
static void fill_LumaDisplayMouse(LumaDisplayMouse* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
    p->px = any_float();
    p->py = any_float();
    p->inside = (uint32_t)any_int();
    p->buttons = (uint32_t)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME);
    p->wheel_x = any_float();
    p->wheel_y = any_float();
}
static void fill_LumaDisplayPen(LumaDisplayPen* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
    p->px = any_float();
    p->py = any_float();
    p->pressure = any_float();
    p->inside = (uint32_t)any_int();
    p->down = (uint32_t)any_int();
    p->eraser = (uint32_t)any_int();
    p->buttons = (uint32_t)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME);
}
static void fill_LumaDrawVec2(LumaDrawVec2* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
}
static void fill_LumaDrawVec3(LumaDrawVec3* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
    p->z = any_float();
}
static void fill_LumaDrawRect(LumaDrawRect* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
    p->w = any_float();
    p->h = any_float();
}
static void fill_LumaDrawScreen(LumaDrawScreen* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->point = (uint32_t)any_int();
    p->frame = (uint64_t)any_int();
    p->w = any_float();
    p->h = any_float();
    p->safe_x = any_float();
    p->safe_y = any_float();
    p->safe_w = any_float();
    p->safe_h = any_float();
    for (unsigned i = 0; i < sizeof(p->reserved) / sizeof(uint32_t); i++) ((uint32_t*)p->reserved)[i] = (uint32_t)any_int();
}
static void fill_LumaDrawRay(LumaDrawRay* p, int deep) {
    (void)deep;
    fill_LumaDrawVec3(&p->origin, deep + 1);
    fill_LumaDrawVec3(&p->dir, deep + 1);
}
static void fill_LumaDrawLightDesc(LumaDrawLightDesc* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    for (unsigned i = 0; i < sizeof(p->position) / sizeof(float); i++) ((float*)p->position)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->colour) / sizeof(float); i++) ((float*)p->colour)[i] = any_float();
    p->candela = any_float();
    p->radius = any_float();
    p->flags = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->direction) / sizeof(float); i++) ((float*)p->direction)[i] = any_float();
    p->cone = any_float();
}
static void fill_LumaDrawSun(LumaDrawSun* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    for (unsigned i = 0; i < sizeof(p->direction) / sizeof(float); i++) ((float*)p->direction)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->colour) / sizeof(float); i++) ((float*)p->colour)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->ambient) / sizeof(float); i++) ((float*)p->ambient)[i] = any_float();
}
static void fill_LumaDrawFog(LumaDrawFog* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->begin = any_float();
    p->full = any_float();
    for (unsigned i = 0; i < sizeof(p->colour) / sizeof(float); i++) ((float*)p->colour)[i] = any_float();
}
static void fill_LumaDrawNativeD3D12(LumaDrawNativeD3D12* p, int deep) {
    (void)deep;
    *(const void**)&p->device = (void*)room(0);
    *(const void**)&p->queue = (void*)room(0);
    *(const void**)&p->command_list = (void*)room(0);
    *(const void**)&p->target = (void*)room(0);
    p->target_rtv = (uint64_t)any_int();
    p->target_format = (uint32_t)any_int();
    p->depth_format = (uint32_t)any_int();
    *(const void**)&p->depth = (void*)room(0);
    p->depth_dsv = (uint64_t)any_int();
}
static void fill_LumaDrawNativeVulkan(LumaDrawNativeVulkan* p, int deep) {
    (void)deep;
    *(const void**)&p->instance = (void*)room(0);
    *(const void**)&p->physical_device = (void*)room(0);
    *(const void**)&p->device = (void*)room(0);
    *(const void**)&p->queue = (void*)room(0);
    *(const void**)&p->get_instance_proc_addr = (void*)room(0);
    *(const void**)&p->command_buffer = (void*)room(0);
    p->queue_family = (uint32_t)any_int();
    p->target_format = (uint32_t)any_int();
    p->target_image = (uint64_t)any_int();
    p->target_view = (uint64_t)any_int();
    p->target_layout = (uint32_t)any_int();
    p->depth_format = (uint32_t)any_int();
    p->depth_image = (uint64_t)any_int();
    p->depth_view = (uint64_t)any_int();
    p->depth_layout = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaDrawNativeD3D11(LumaDrawNativeD3D11* p, int deep) {
    (void)deep;
    *(const void**)&p->device = (void*)room(0);
    *(const void**)&p->context = (void*)room(0);
    *(const void**)&p->target = (void*)room(0);
    *(const void**)&p->target_rtv = (void*)room(0);
    p->target_format = (uint32_t)any_int();
    p->depth_format = (uint32_t)any_int();
    *(const void**)&p->depth = (void*)room(0);
    *(const void**)&p->depth_dsv = (void*)room(0);
}
static void fill_LumaDrawNativeMetal(LumaDrawNativeMetal* p, int deep) {
    (void)deep;
    *(const void**)&p->device = (void*)room(0);
    *(const void**)&p->queue = (void*)room(0);
    *(const void**)&p->command_buffer = (void*)room(0);
    *(const void**)&p->target = (void*)room(0);
    p->target_format = (uint32_t)any_int();
    p->depth_format = (uint32_t)any_int();
    *(const void**)&p->depth = (void*)room(0);
    *(const void**)&p->objc_msg_send = (void*)room(0);
    *(const void**)&p->sel_register_name = (void*)room(0);
    *(const void**)&p->objc_get_class = (void*)room(0);
}
static void fill_LumaDrawNativeFrame(LumaDrawNativeFrame* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->backend = (uint32_t)any_int();
    p->point = (uint32_t)any_int();
    p->game_frame = (uint32_t)any_int();
    p->picture = (uint32_t)any_int();
    p->width = (uint32_t)any_int();
    p->height = (uint32_t)any_int();
    p->samples = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->view) / sizeof(float); i++) ((float*)p->view)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->projection) / sizeof(float); i++) ((float*)p->projection)[i] = any_float();
    fill_LumaDrawNativeD3D12(&p->d3d12, deep + 1);
    fill_LumaDrawNativeVulkan(&p->vulkan, deep + 1);
    fill_LumaDrawNativeD3D11(&p->d3d11, deep + 1);
    fill_LumaDrawNativeMetal(&p->metal, deep + 1);
    p->time = any_float();
    p->contract = (uint32_t)any_int();
    p->traced = (uint32_t)any_int();
}
static void fill_LumaDrawNativeVertex(LumaDrawNativeVertex* p, int deep) {
    (void)deep;
    for (unsigned i = 0; i < sizeof(p->position) / sizeof(float); i++) ((float*)p->position)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->normal) / sizeof(float); i++) ((float*)p->normal)[i] = any_float();
    p->colour = (uint32_t)next();
}
static void fill_LumaDrawNativeMesh(LumaDrawNativeMesh* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->vertex_count = (uint32_t)any_int();
    p->index_count = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
    *(const void**)&p->vertices = deep < 3 ? (const void*)(LumaDrawNativeVertex*)some_LumaDrawNativeVertex(1, deep) : (const void*)0;
    *(const void**)&p->indices = (void*)room(1);
}
static void fill_LumaDrawViewEye(LumaDrawViewEye* p, int deep) {
    (void)deep;
    for (unsigned i = 0; i < sizeof(p->eye) / sizeof(float); i++) ((float*)p->eye)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->at) / sizeof(float); i++) ((float*)p->at)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
    p->fov_y = any_float();
}
static void fill_LumaDrawViewCamera(LumaDrawViewCamera* p, int deep) {
    (void)deep;
    p->rig = (LumaDrawViewRig)any_small();
    for (unsigned i = 0; i < sizeof(p->eye) / sizeof(float); i++) ((float*)p->eye)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->at) / sizeof(float); i++) ((float*)p->at)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
    p->fov_y = any_float();
    p->actor = any_actor();
    for (unsigned i = 0; i < sizeof(p->offset) / sizeof(float); i++) ((float*)p->offset)[i] = any_float();
    copy_text(p->joint, sizeof(p->joint));
    p->near_z = any_float();
}
static void fill_LumaDrawViewLook(LumaDrawViewLook* p, int deep) {
    (void)deep;
    for (unsigned i = 0; i < sizeof(p->look) / sizeof(float); i++) ((float*)p->look)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
    p->ahead = any_float();
}
static void fill_LumaDrawViewStage(LumaDrawViewStage* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->model, sizeof(p->model));
    for (unsigned i = 0; i < sizeof(p->turn) / sizeof(float); i++) ((float*)p->turn)[i] = any_float();
    p->zoom = any_float();
    p->fov_y = any_float();
    p->colour = (uint32_t)next();
}
static void fill_LumaEventsGame(LumaEventsGame* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->value = (int32_t)any_int();
    p->flags = (uint32_t)any_int();
    p->name_size = (uint32_t)any_int();
    p->actor = (uint64_t)any_int();
    copy_text(p->name, sizeof(p->name));
}
static void fill_LumaGameTextOptions(LumaGameTextOptions* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->flags = (uint32_t)any_int();
}
static void fill_LumaGameGalaxy(LumaGameGalaxy* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->name, sizeof(p->name));
    copy_text(p->map_pane, sizeof(p->map_pane));
    for (unsigned i = 0; i < sizeof(p->open_conditions) / sizeof(p->open_conditions[0]); i++) copy_text(p->open_conditions[i], sizeof(p->open_conditions[0]));
    p->stars_to_open = (uint32_t)any_int();
    p->dome = (uint32_t)any_int();
    p->has_map_position = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->map_position) / sizeof(float); i++) ((float*)p->map_position)[i] = any_float();
    p->hungry_slot = (int32_t)any_int();
    p->hungry_star_bits = (uint32_t)any_int();
}
static void fill_LumaGameFlag(LumaGameFlag* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->name, sizeof(p->name));
    p->kind = (uint32_t)any_int();
    p->a = (uint32_t)any_int();
    p->b = (uint32_t)any_int();
    copy_text(p->first, sizeof(p->first));
    copy_text(p->second, sizeof(p->second));
}
static void fill_LumaGameComet(LumaGameComet* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->galaxy, sizeof(p->galaxy));
    p->purple_coins = (uint32_t)any_int();
}
static void fill_LumaGameColliderDesc(LumaGameColliderDesc* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->shape = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->position) / sizeof(float); i++) ((float*)p->position)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->rotation) / sizeof(float); i++) ((float*)p->rotation)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->half_size) / sizeof(float); i++) ((float*)p->half_size)[i] = any_float();
    p->radius = any_float();
    p->coord_count = (uint32_t)any_int();
    *(const void**)&p->coords = (const float*)floats();
    p->corner_count = (uint32_t)any_count(1);
    *(const void**)&p->corners = (void*)room(1);
}
static void fill_LumaGameProgress(LumaGameProgress* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->power_stars = (uint32_t)any_int();
    p->grand_stars = (uint32_t)any_int();
    p->green_stars = (uint32_t)any_int();
    p->open_domes = (uint32_t)any_int();
    p->luigi_unlocked = (uint32_t)any_int();
    p->playing_luigi = (uint32_t)any_int();
    p->protected_save = (uint32_t)any_int();
}
static void fill_LumaInputState(LumaInputState* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->down = (uint8_t)any_int();
    p->pressed = (uint8_t)any_int();
    p->released = (uint8_t)any_int();
    p->bound = (uint8_t)any_int();
    p->value = any_float();
    p->frames = (uint64_t)any_int();
}
static void fill_LumaInputGame(LumaInputGame* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->buttons = (uint32_t)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME);
    p->stick_x = any_float();
    p->stick_y = any_float();
    p->pointer_x = any_float();
    p->pointer_y = any_float();
    p->pointer_on = (uint8_t)any_int();
    p->shake = (uint8_t)any_int();
    p->device = (uint8_t)any_int();
    p->injected = (uint8_t)any_int();
    p->motion = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->tilt) / sizeof(float); i++) ((float*)p->tilt)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->sub_tilt) / sizeof(float); i++) ((float*)p->sub_tilt)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->roll) / sizeof(float); i++) ((float*)p->roll)[i] = any_float();
    p->distance = any_float();
}
static void fill_LumaInputLook(LumaInputLook* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->yaw = any_float();
    p->pitch = any_float();
    p->on = (uint32_t)any_int();
    p->device = (uint32_t)any_int();
}
static void fill_LumaInputMouse(LumaInputMouse* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->x = any_float();
    p->y = any_float();
    p->dx = any_float();
    p->dy = any_float();
    p->buttons = (uint32_t)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME);
    p->over_window = (uint32_t)any_int();
}
static void fill_LumaInputTextRequest(LumaInputTextRequest* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (uint32_t)any_int();
    p->max_length = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
    *(const void**)&p->initial = any_text();
}
static void fill_LumaInputRumble(LumaInputRumble* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->low = any_float();
    p->high = any_float();
    p->low_hz = any_float();
    p->high_hz = any_float();
    p->seconds = any_float();
}
static void fill_LumaInputMotion(LumaInputMotion* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->has = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->gyro) / sizeof(float); i++) ((float*)p->gyro)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->accel) / sizeof(float); i++) ((float*)p->accel)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->tilt) / sizeof(float); i++) ((float*)p->tilt)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->sub_tilt) / sizeof(float); i++) ((float*)p->sub_tilt)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->roll) / sizeof(float); i++) ((float*)p->roll)[i] = any_float();
    p->distance = any_float();
}
static void fill_LumaInputTouch(LumaInputTouch* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->down = (uint32_t)any_int();
    p->x = any_float();
    p->y = any_float();
}
static void fill_LumaInputController(LumaInputController* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->icons = (uint32_t)any_int();
    p->capabilities = (uint32_t)any_int();
    p->battery = (int32_t)any_int();
    p->charging = (uint32_t)any_int();
    p->wireless = (uint32_t)any_int();
    copy_text(p->model, sizeof(p->model));
}
static void fill_LumaInputKey(LumaInputKey* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->down = (uint32_t)any_int();
    p->just_pressed = (uint32_t)any_int();
    p->released = (uint32_t)any_int();
    p->modifiers = (uint32_t)any_int();
}
static void fill_LumaInputDeviceInfo(LumaInputDeviceInfo* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->vendor = (uint16_t)any_int();
    p->product = (uint16_t)any_int();
    p->usage_page = (uint16_t)any_int();
    p->usage = (uint16_t)any_int();
    p->version = (uint16_t)any_int();
    p->input_bytes = (uint16_t)any_int();
    copy_text(p->name, sizeof(p->name));
    copy_text(p->path, sizeof(p->path));
}
static void fill_LumaInspectStage(LumaInspectStage* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->name, sizeof(p->name));
    copy_text(p->display, sizeof(p->display));
    p->scenarios = (uint32_t)any_int();
    p->modded = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->stars) / sizeof(p->stars[0]); i++) copy_text(p->stars[i], sizeof(p->stars[0]));
}
static void fill_LumaInspectNow(LumaInspectNow* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->stage, sizeof(p->stage));
    p->scenario = (uint32_t)any_int();
    p->zone_count = (uint32_t)any_int();
    p->grand_stars = (uint32_t)any_int();
}
static void fill_LumaInspectActor(LumaInspectActor* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->alive = (uint32_t)any_int();
    p->handle = (uint64_t)any_int();
    copy_text(p->name, sizeof(p->name));
    copy_text(p->klass, sizeof(p->klass));
    copy_text(p->nerve, sizeof(p->nerve));
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->rot) / sizeof(float); i++) ((float*)p->rot)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->scale) / sizeof(float); i++) ((float*)p->scale)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->velocity) / sizeof(float); i++) ((float*)p->velocity)[i] = any_float();
    p->clipped = (uint32_t)any_int();
    p->sensor_radius = any_float();
}
static void fill_LumaInspectTri(LumaInspectTri* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->surface = (LumaInspectSurface)any_small();
    for (unsigned i = 0; i < sizeof(p->v) / sizeof(float); i++) ((float*)p->v)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->normal) / sizeof(float); i++) ((float*)p->normal)[i] = any_float();
    p->attribute = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaInspectGravity(LumaInspectGravity* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    p->range = any_float();
    p->priority = (int32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->sample) / sizeof(float); i++) ((float*)p->sample)[i] = any_float();
    copy_text(p->klass, sizeof(p->klass));
    p->reserved = (uint32_t)any_int();
}
static void fill_LumaInspectArea(LumaInspectArea* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->shape = (uint32_t)any_int();
    p->valid = (uint32_t)any_int();
    p->switches = (uint32_t)any_int();
    copy_text(p->name, sizeof(p->name));
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->rot) / sizeof(float); i++) ((float*)p->rot)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->box_min) / sizeof(float); i++) ((float*)p->box_min)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->box_max) / sizeof(float); i++) ((float*)p->box_max)[i] = any_float();
    p->radius = any_float();
    p->height = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
    p->arg0 = (int32_t)any_int();
    p->arg1 = (int32_t)any_int();
    p->arg2 = (int32_t)any_int();
    p->arg3 = (int32_t)any_int();
    p->arg4 = (int32_t)any_int();
    p->arg5 = (int32_t)any_int();
    p->arg6 = (int32_t)any_int();
    p->arg7 = (int32_t)any_int();
}
static void fill_LumaInspectSensor(LumaInspectSensor* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->type = (uint32_t)any_int();
    p->valid = (uint32_t)any_int();
    p->radius = any_float();
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    copy_text(p->name, sizeof(p->name));
}
static void fill_LumaInspectRail(LumaInspectRail* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->points = (uint32_t)any_int();
    p->loop = (uint32_t)any_int();
    p->length = any_float();
    p->coord = any_float();
    p->speed = any_float();
}
static void fill_LumaInspectPoint(LumaInspectPoint* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
}
static void fill_LumaInspectSwitch(LumaInspectSwitch* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->zone = (int32_t)any_int();
    p->number = (uint32_t)any_int();
}
static void fill_LumaMiiFaceOverride(LumaMiiFaceOverride* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->eye_type = (int32_t)any_int();
    p->eye_rotate_delta = (int32_t)any_int();
    p->eyebrow_type = (int32_t)any_int();
    p->eyebrow_y_delta = (int32_t)any_int();
    p->eyebrow_rotate_delta = (int32_t)any_int();
    p->mouth_type = (int32_t)any_int();
    p->mouth_scale_delta = (int32_t)any_int();
}
static void fill_LumaMiiPartLook(LumaMiiPartLook* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->visible = (rnd(2) != 0);
    for (unsigned i = 0; i < sizeof(p->tint) / sizeof(float); i++) ((float*)p->tint)[i] = any_float();
    p->tint_mix = any_float();
    for (unsigned i = 0; i < sizeof(p->emissive) / sizeof(float); i++) ((float*)p->emissive)[i] = any_float();
}
static void fill_LumaMiiInfo(LumaMiiInfo* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    copy_text(p->id, sizeof(p->id));
    copy_text(p->name, sizeof(p->name));
    p->is_female = (rnd(2) != 0);
    p->favorite_color_rgba = (uint32_t)next();
    copy_text(p->favorite_color_hex, sizeof(p->favorite_color_hex));
    p->height = any_float();
    p->build = any_float();
}
static void fill_LumaModsInfo(LumaModsInfo* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->order = (uint32_t)any_int();
    p->kind = (LumaModsKind)any_small();
    p->state = (LumaModsState)any_small();
    p->has_code = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
    copy_text(p->id, sizeof(p->id));
    copy_text(p->name, sizeof(p->name));
    copy_text(p->version, sizeof(p->version));
}
static void fill_LumaModsStats(LumaModsStats* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->order = (uint32_t)any_int();
    copy_text(p->id, sizeof(p->id));
    p->frame_us = (uint32_t)any_int();
    p->worst_us = (uint32_t)any_int();
    p->draw_prims = (uint32_t)any_int();
    p->hooks = (uint32_t)any_int();
    p->reloads = (uint32_t)any_int();
    p->guard_faults = (uint32_t)any_int();
    p->last_reload_ms = (uint32_t)any_int();
    p->last_reload_ok = (int32_t)any_int();
}
static void fill_LumaModsChoice(LumaModsChoice* p, int deep) {
    (void)deep;
    *(const void**)&p->id = any_text();
    *(const void**)&p->name = any_text();
}
static void fill_LumaNetPeer(LumaNetPeer* p, int deep) {
    (void)deep;
    copy_text(p->host, sizeof(p->host));
    p->port = (uint16_t)any_int();
    p->reserved = (uint16_t)any_int();
}
static void fill_LumaNetHeader(LumaNetHeader* p, int deep) {
    (void)deep;
    *(const void**)&p->name = any_text();
    *(const void**)&p->value = any_text();
}
static void fill_LumaNetHttpRequest(LumaNetHttpRequest* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->timeout_ms = (uint32_t)any_int();
    *(const void**)&p->method = any_text();
    *(const void**)&p->url = any_text();
    *(const void**)&p->headers = deep < 3 ? (const void*)(LumaNetHeader*)some_LumaNetHeader(1, deep) : (const void*)0;
    p->header_count = (uint32_t)any_count(1);
    p->flags = (uint32_t)any_int();
    *(const void**)&p->body = (void*)room(1);
    p->body_bytes = (uint64_t)any_count(1);
}
static void fill_LumaNetWsRequest(LumaNetWsRequest* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->reserved = (uint32_t)any_int();
    *(const void**)&p->url = any_text();
    *(const void**)&p->protocol = any_text();
    *(const void**)&p->headers = deep < 3 ? (const void*)(LumaNetHeader*)some_LumaNetHeader(1, deep) : (const void*)0;
    p->header_count = (uint32_t)any_count(1);
}
static void fill_LumaPlayerInit(LumaPlayerInit* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->input = (LumaPlayerInput)any_small();
    p->pad = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->rot) / sizeof(float); i++) ((float*)p->rot)[i] = any_float();
}
static void fill_LumaPlayerInputState(LumaPlayerInputState* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->buttons = (uint32_t)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME);
    for (unsigned i = 0; i < sizeof(p->stick) / sizeof(float); i++) ((float*)p->stick)[i] = any_float();
    p->flags = (uint32_t)any_int();
    for (unsigned i = 0; i < sizeof(p->direction) / sizeof(float); i++) ((float*)p->direction)[i] = any_float();
}
static void fill_LumaPlayerRespawn(LumaPlayerRespawn* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    for (unsigned i = 0; i < sizeof(p->pos) / sizeof(float); i++) ((float*)p->pos)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->rot) / sizeof(float); i++) ((float*)p->rot)[i] = any_float();
}
static void fill_LumaPlayerConstant(LumaPlayerConstant* p, int deep) {
    (void)deep;
    *(const void**)&p->name = any_text();
    p->index = (uint32_t)any_int();
    p->value = any_float();
}
static void fill_LumaPlayerTuning(LumaPlayerTuning* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    *(const void**)&p->constants = deep < 3 ? (const void*)(LumaPlayerConstant*)some_LumaPlayerConstant(1, deep) : (const void*)0;
    p->count = (uint32_t)any_count(1);
}
static void fill_LumaPresenceActivity(LumaPresenceActivity* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->party_size = (uint32_t)any_int();
    p->party_max = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
    *(const void**)&p->details = any_text();
    *(const void**)&p->state = any_text();
    *(const void**)&p->party_id = any_text();
    *(const void**)&p->join_secret = any_text();
    *(const void**)&p->large_text = any_text();
    *(const void**)&p->small_image = any_text();
    *(const void**)&p->small_text = any_text();
    p->start_seconds = (int64_t)any_int();
    p->end_seconds = (int64_t)any_int();
}
static void fill_LumaPresenceJoin(LumaPresenceJoin* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->reserved = (uint32_t)any_int();
    copy_text(p->secret, sizeof(p->secret));
    copy_text(p->id, sizeof(p->id));
    copy_text(p->name, sizeof(p->name));
}
static void fill_LumaServiceTable(LumaServiceTable* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->major = (uint16_t)any_int();
    p->minor = (uint16_t)any_int();
}
static void fill_LumaEvent(LumaEvent* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (uint32_t)any_int();
    p->status = (int32_t)any_int();
    p->flags = (uint32_t)any_int();
    p->handle = any_LumaHandle();
    *(const void**)&p->data = (void*)room(1);
    p->data_size = (uint64_t)any_count(1);
    p->value = (uint64_t)any_int();
}
static void fill_LumaStateInfo(LumaStateInfo* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (uint32_t)any_int();
    p->why = (uint32_t)any_int();
    p->pending = (uint32_t)any_int();
    p->bytes = (uint64_t)any_int();
    p->scenario = (int32_t)any_int();
    p->reserved = (uint32_t)any_int();
    copy_text(p->stage, sizeof(p->stage));
}
static void fill_LumaSystemSettings(LumaSystemSettings* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->changes = (uint32_t)any_int();
    p->reduce_motion = (uint32_t)any_int();
    p->high_contrast = (uint32_t)any_int();
    p->screen_shake = (uint32_t)any_int();
    p->subtitle_scale = (uint32_t)any_int();
    p->subtitle_backing = (uint32_t)any_int();
    p->speaker_names = (uint32_t)any_int();
    p->colour_filter = (uint32_t)any_int();
    p->colour_strength = (uint32_t)any_int();
    p->mono_audio = (uint32_t)any_int();
    p->hud_scale = (uint32_t)any_int();
    p->hud_margin = (uint32_t)any_int();
    p->hud_shape = (uint32_t)any_int();
    p->button_icons = (uint32_t)any_int();
    p->button_icons_shown = (uint32_t)any_int();
    p->look = (uint32_t)any_int();
    p->hdr = (uint32_t)any_int();
    p->paper_white = (uint32_t)any_int();
    p->fps_cap = (uint32_t)any_int();
    p->fps_unlimited = (uint32_t)any_int();
}
static void fill_LumaSystemFacts(LumaSystemFacts* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->platform = (LumaSystemPlatform)any_small();
    p->arch = (LumaSystemArch)any_small();
    p->renderer = (LumaSystemRenderer)any_small();
    p->region = (LumaSystemRegion)any_small();
    p->lumacore_major = (uint32_t)any_int();
    p->lumacore_minor = (uint32_t)any_int();
    p->clipboard_images = (uint32_t)any_int();
    copy_text(p->game_id, sizeof(p->game_id));
    copy_text(p->language, sizeof(p->language));
    copy_text(p->game_version, sizeof(p->game_version));
    copy_text(p->locale, sizeof(p->locale));
    copy_text(p->os, sizeof(p->os));
    copy_text(p->gpu, sizeof(p->gpu));
    p->dev_mode = (uint32_t)any_int();
    p->reserved2 = (uint32_t)any_int();
}
static void fill_LumaSystemDisplay(LumaSystemDisplay* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->changes = (uint32_t)any_int();
    p->width = (uint32_t)any_int();
    p->height = (uint32_t)any_int();
    p->display_width = (uint32_t)any_int();
    p->display_height = (uint32_t)any_int();
    p->scale = (uint32_t)any_int();
    p->refresh_mhz = (uint32_t)any_int();
    p->safe_left = (uint32_t)any_int();
    p->safe_top = (uint32_t)any_int();
    p->safe_right = (uint32_t)any_int();
    p->safe_bottom = (uint32_t)any_int();
    p->fullscreen = (uint32_t)any_int();
    p->focused = (uint32_t)any_int();
}
static void fill_LumaTimeNow(LumaTimeNow* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->state = (LumaTimeState)any_small();
    p->frame = (uint64_t)any_int();
    p->step = (uint64_t)any_int();
    p->steps = (uint32_t)any_int();
    p->step_in_frame = (uint32_t)any_int();
    p->rate = (uint32_t)any_int();
    p->holders = (uint32_t)any_int();
    p->sound_rate = (uint32_t)any_int();
    p->reserved = (uint32_t)any_int();
    p->frame_start_ns = (int64_t)any_int();
    p->frame_ns = (int64_t)any_int();
}
static void fill_LumaTimeWall(LumaTimeWall* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->utc_offset_s = (int32_t)any_int();
    p->utc_ns = (int64_t)any_int();
    p->year = (int32_t)any_int();
    p->month = (uint8_t)any_int();
    p->day = (uint8_t)any_int();
    p->weekday = (uint8_t)any_int();
    p->hour = (uint8_t)any_int();
    p->minute = (uint8_t)any_int();
    p->second = (uint8_t)any_int();
    p->millisecond = (uint16_t)any_int();
}
static void fill_LumaUiMenuRow(LumaUiMenuRow* p, int deep) {
    (void)deep;
    p->pane = any_LumaUiPane();
    p->enabled = (rnd(2) != 0);
}
static void fill_LumaUiPanelRow(LumaUiPanelRow* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->kind = (LumaUiRowKind)any_small();
    *(const void**)&p->label = any_text();
    *(const void**)&p->value = any_text();
    p->fill = any_float();
    p->accent = (uint32_t)next();
    *(const void**)&p->keys = any_text();
}
static void fill_LumaViewportRect(LumaViewportRect* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
    p->w = any_float();
    p->h = any_float();
}
static void fill_LumaViewportArea(LumaViewportArea* p, int deep) {
    (void)deep;
    p->x = any_float();
    p->y = any_float();
    p->w = any_float();
    p->h = any_float();
}
static void fill_LumaViewportStyle(LumaViewportStyle* p, int deep) {
    (void)deep;
    p->size = sizeof(*p);
    p->z_order = (int32_t)any_int();
    p->opacity = any_float();
    p->border_px = any_float();
    p->border_color = (uint32_t)next();
}
static void fill_LumaXrPose(LumaXrPose* p, int deep) {
    (void)deep;
    for (unsigned i = 0; i < sizeof(p->position) / sizeof(float); i++) ((float*)p->position)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->forward) / sizeof(float); i++) ((float*)p->forward)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
}
static void fill_LumaXrHand(LumaXrHand* p, int deep) {
    (void)deep;
    for (unsigned i = 0; i < sizeof(p->position) / sizeof(float); i++) ((float*)p->position)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->forward) / sizeof(float); i++) ((float*)p->forward)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
    p->stick_x = any_float();
    p->stick_y = any_float();
    p->trigger = any_float();
    p->grip = any_float();
    p->buttons = (uint32_t)(any_int() & ~(long long)LUMA_INPUT_BUTTON_HOME);
}
static void fill_LumaXrEye(LumaXrEye* p, int deep) {
    (void)deep;
    for (unsigned i = 0; i < sizeof(p->position) / sizeof(float); i++) ((float*)p->position)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->forward) / sizeof(float); i++) ((float*)p->forward)[i] = any_float();
    for (unsigned i = 0; i < sizeof(p->up) / sizeof(float); i++) ((float*)p->up)[i] = any_float();
    p->fov_left = any_float();
    p->fov_right = any_float();
    p->fov_up = any_float();
    p->fov_down = any_float();
}
static const LumaAchievementsService* s_luma_achievements;
static const LumaAnimService* s_luma_anim;
static const LumaAssetsService* s_luma_assets;
static const LumaAudioService* s_luma_audio;
static const LumaAudioMicrophoneService* s_luma_audio_microphone;
static const LumaCaptureCameraService* s_luma_capture_camera;
static const LumaContentFxService* s_luma_content_fx;
static const LumaContentModelService* s_luma_content_model;
static const LumaDisplayService* s_luma_display;
static const LumaDrawService* s_luma_draw;
static const LumaDrawInstService* s_luma_draw_inst;
static const LumaDrawLightService* s_luma_draw_light;
static const LumaDrawNativeService* s_luma_draw_native;
static const LumaDrawPostService* s_luma_draw_post;
static const LumaDrawViewService* s_luma_draw_view;
static const LumaEventsService* s_luma_events;
static const LumaFsService* s_luma_fs;
static const LumaFsExchangeService* s_luma_fs_exchange;
static const LumaGameService* s_luma_game;
static const LumaInputService* s_luma_input;
static const LumaInputInjectService* s_luma_input_inject;
static const LumaInputDevService* s_luma_input_dev;
static const LumaInspectService* s_luma_inspect;
static const LumaMiiService* s_luma_mii;
static const LumaModsService* s_luma_mods;
static const LumaModsIdsService* s_luma_mods_ids;
static const LumaModsInstallService* s_luma_mods_install;
static const LumaMovieService* s_luma_movie;
static const LumaNetLocalService* s_luma_net_local;
static const LumaNetInternetService* s_luma_net_internet;
static const LumaPlayerService* s_luma_player;
static const LumaPresenceService* s_luma_presence;
static const LumaSaveService* s_luma_save;
static const LumaSaveGlobalService* s_luma_save_global;
static const LumaSaveGameService* s_luma_save_game;
static const LumaSaveSessionService* s_luma_save_session;
static const LumaStateService* s_luma_state;
static const LumaSystemService* s_luma_system;
static const LumaSystemClipboardService* s_luma_system_clipboard;
static const LumaSystemLinksService* s_luma_system_links;
static const LumaTimeService* s_luma_time;
static const LumaUiService* s_luma_ui;
static const LumaViewportService* s_luma_viewport;
static const LumaXrService* s_luma_xr;
static void one_call(unsigned which) {
    long long status = 0;
    switch (which) {
    case 0: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        if (s_luma_achievements == 0) { status = -1000; break; }
        status = (long long)s_luma_achievements->add(lt_mod, (const char*)a1, (const char*)a2, (const char*)a3, (uint32_t)any_int());
        break;
    }
    case 1: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        if (s_luma_achievements == 0) { status = -1000; break; }
        status = (long long)s_luma_achievements->unlock(lt_mod, (const char*)a1, (const char*)a2);
        break;
    }
    case 2: {
        void* a1 = (void*)any_text();
        if (s_luma_achievements == 0) { status = -1000; break; }
        status = (long long)s_luma_achievements->unlocked(lt_mod, (const char*)a1);
        break;
    }
    case 3: {
        void* a1 = (void*)any_text();
        if (s_luma_achievements == 0) { status = -1000; break; }
        status = (long long)s_luma_achievements->unlocked_date(lt_mod, (const char*)a1);
        break;
    }
    case 4: {
        if (s_luma_achievements == 0) { status = -1000; break; }
        status = (long long)s_luma_achievements->count(lt_mod);
        break;
    }
    case 5: {
        void* a2 = (void*)(LumaAchievement*)some_LumaAchievement(0, 0);
        if (s_luma_achievements == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_achievements->at(lt_mod, (uint32_t)any_int(), (LumaAchievement*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaAchievement)) * (uint64_t)(1u), which);
        break;
    }
    case 6: {
        if (s_luma_achievements == 0) { status = -1000; break; }
        status = (long long)s_luma_achievements->hold_vanilla(lt_mod, (uint32_t)any_int());
        break;
    }
    case 7: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(LumaAnimHow*)some_LumaAnimHow(1, 0);
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_anim == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_anim->play(lt_mod, any_actor(), (const char*)a2, (const LumaAnimHow*)a3, (LumaEventFn)(void*)called, (void*)a5, (LumaAnimPlay*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaAnimPlay) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaAnimPlay(*(uint64_t*)a6);
        break;
    }
    case 8: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(LumaAnimHow*)some_LumaAnimHow(1, 0);
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_anim == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_anim->play_on_model(lt_mod, any_LumaContentModel(), (const char*)a2, (const LumaAnimHow*)a3, (LumaEventFn)(void*)called, (void*)a5, (LumaAnimPlay*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaAnimPlay) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaAnimPlay(*(uint64_t*)a6);
        break;
    }
    case 9: {
        if (s_luma_anim == 0) { status = -1000; break; }
        status = (long long)s_luma_anim->stop(lt_mod, any_LumaAnimPlay());
        break;
    }
    case 10: {
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_anim == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a3);
        status = (long long)s_luma_anim->frame(lt_mod, any_LumaAnimPlay(), (float*)a2, (float*)a3);
        after_call(0, a2, (uint64_t)sizeof(float) * (uint64_t)(1u), which);
        after_call(1, a3, (uint64_t)sizeof(float) * (uint64_t)(1u), which);
        break;
    }
    case 11: {
        if (s_luma_anim == 0) { status = -1000; break; }
        status = (long long)s_luma_anim->set_rate(lt_mod, any_LumaAnimPlay(), any_float());
        break;
    }
    case 12: {
        if (s_luma_anim == 0) { status = -1000; break; }
        status = (long long)s_luma_anim->set_frame(lt_mod, any_LumaAnimPlay(), any_float());
        break;
    }
    case 13: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(LumaAssetInfo*)some_LumaAssetInfo(0, 0);
        if (s_luma_assets == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_assets->find(lt_mod, (const char*)a1, (uint32_t)any_int(), (LumaAssetInfo*)a3);
        after_call(0, a3, (uint64_t)stride(0, sizeof(LumaAssetInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 14: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_assets == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_assets->bytes(lt_mod, (const char*)a1, (uint32_t)any_int(), (const void**)a3, (uint64_t*)a4);
        after_call(0, a4, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 15: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(char*)room(0);
        const uint32_t n5 = (uint32_t)any_count(0);
        void* a6 = (void*)(void*)room(0);
        void* a7 = (void*)(LumaAssetInfo*)some_LumaAssetInfo(0, 0);
        if (s_luma_assets == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a6);
        before_call(2, a7);
        status = (long long)s_luma_assets->entry(lt_mod, (const char*)a1, (uint32_t)any_int(), (uint32_t)any_int(), (char*)a4, n5, (uint32_t*)a6, (LumaAssetInfo*)a7);
        after_call(0, a4, (uint64_t)1 * (uint64_t)(n5), which);
        after_call(1, a6, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        after_call(2, a7, (uint64_t)stride(2, sizeof(LumaAssetInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 16: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaAssetFile*)some_LumaAssetFile(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_assets == 0) { status = -1000; break; }
        status = (long long)s_luma_assets->provide(lt_mod, (const char*)a1, (const LumaAssetFile*)a2, n3);
        break;
    }
    case 17: {
        void* a1 = (void*)any_text();
        if (s_luma_assets == 0) { status = -1000; break; }
        status = (long long)s_luma_assets->withdraw(lt_mod, (const char*)a1);
        break;
    }
    case 18: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_assets == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_assets->cook(lt_mod, (const char*)a1, (const void*)a2, n3, (LumaEventFn)(void*)called, (void*)a5, (LumaHandle*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaHandle(*(uint64_t*)a6);
        break;
    }
    case 19: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaAudioPlay*)some_LumaAudioPlay(1, 0);
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_audio == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_audio->play(lt_mod, (const char*)a1, (const LumaAudioPlay*)a2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 20: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->voice_set(lt_mod, any_LumaHandle(), any_float(), any_float());
        break;
    }
    case 21: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->voice_stop(lt_mod, any_LumaHandle(), (uint32_t)any_int());
        break;
    }
    case 22: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->bus_volume(lt_mod, (uint32_t)any_int(), any_float());
        break;
    }
    case 23: {
        void* a1 = (void*)(LumaAudioStreamDesc*)some_LumaAudioStreamDesc(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_audio == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_audio->stream_open(lt_mod, (const LumaAudioStreamDesc*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 24: {
        void* a2 = (void*)(const float*)floats();
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->stream_push(lt_mod, any_LumaHandle(), (const float*)a2, n3);
        break;
    }
    case 25: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->stream_close(lt_mod, any_LumaHandle(), (uint32_t)any_int());
        break;
    }
    case 26: {
        void* a1 = (void*)any_text();
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->music(lt_mod, (const char*)a1, (uint32_t)any_int());
        break;
    }
    case 27: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->music_restore(lt_mod, (uint32_t)any_int());
        break;
    }
    case 28: {
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_audio == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_audio->tap_open(lt_mod, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 29: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->tap_close(lt_mod, any_LumaHandle());
        break;
    }
    case 30: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaAudioPlay*)some_LumaAudioPlay(1, 0);
        void* a3 = (void*)(LumaAudioPlace*)some_LumaAudioPlace(1, 0);
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_audio == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_audio->play_at(lt_mod, (const char*)a1, (const LumaAudioPlay*)a2, (const LumaAudioPlace*)a3, (LumaEventFn)(void*)called, (void*)a5, (LumaHandle*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaHandle(*(uint64_t*)a6);
        break;
    }
    case 31: {
        void* a2 = (void*)(LumaAudioPlace*)some_LumaAudioPlace(1, 0);
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->voice_place(lt_mod, any_LumaHandle(), (const LumaAudioPlace*)a2);
        break;
    }
    case 32: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaAudioPlace*)some_LumaAudioPlace(1, 0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_audio == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_audio->game_play(lt_mod, (const char*)a1, (const LumaAudioPlace*)a2, (LumaHandle*)a3);
        after_call(0, a3, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaHandle(*(uint64_t*)a3);
        break;
    }
    case 33: {
        void* a2 = (void*)(LumaAudioPlace*)some_LumaAudioPlace(1, 0);
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->game_place(lt_mod, any_LumaHandle(), (const LumaAudioPlace*)a2);
        break;
    }
    case 34: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->game_stop(lt_mod, any_LumaHandle(), (uint32_t)any_int());
        break;
    }
    case 35: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_audio == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_audio->stream_channels(lt_mod, any_LumaHandle(), (uint32_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 36: {
        void* a2 = (void*)(LumaAudioPlace*)some_LumaAudioPlace(1, 0);
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->stream_place(lt_mod, any_LumaHandle(), (const LumaAudioPlace*)a2);
        break;
    }
    case 37: {
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->stream_set(lt_mod, any_LumaHandle(), any_float(), any_float());
        break;
    }
    case 38: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->replace_sound(lt_mod, (const char*)a1, (const char*)a2);
        break;
    }
    case 39: {
        void* a2 = (void*)any_text();
        if (s_luma_audio == 0) { status = -1000; break; }
        status = (long long)s_luma_audio->music_layer(lt_mod, (uint32_t)any_int(), (const char*)a2, any_float(), (uint32_t)any_int());
        break;
    }
    case 40: {
        void* a1 = (void*)(LumaAudioMicrophoneDesc*)some_LumaAudioMicrophoneDesc(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_audio_microphone == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_audio_microphone->open(lt_mod, (const LumaAudioMicrophoneDesc*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 41: {
        if (s_luma_audio_microphone == 0) { status = -1000; break; }
        status = (long long)s_luma_audio_microphone->close(lt_mod, any_LumaHandle());
        break;
    }
    case 42: {
        void* a1 = (void*)(LumaAudioMicrophoneDevice*)some_LumaAudioMicrophoneDevice(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_audio_microphone == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_audio_microphone->devices(lt_mod, (LumaAudioMicrophoneDevice*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaAudioMicrophoneDevice)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 43: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaAudioMicrophoneDesc*)some_LumaAudioMicrophoneDesc(1, 0);
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_audio_microphone == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_audio_microphone->open_device(lt_mod, (const char*)a1, (const LumaAudioMicrophoneDesc*)a2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 44: {
        void* a1 = (void*)(LumaCaptureCameraDesc*)some_LumaCaptureCameraDesc(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_capture_camera == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_capture_camera->open(lt_mod, (const LumaCaptureCameraDesc*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 45: {
        if (s_luma_capture_camera == 0) { status = -1000; break; }
        status = (long long)s_luma_capture_camera->close(lt_mod, any_LumaHandle());
        break;
    }
    case 46: {
        void* a3 = (void*)any_text();
        void* a4 = (void*)(void*)room(1);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_content_fx == 0) { status = -1000; break; }
        before_call(0, a6);
        status = (long long)s_luma_content_fx->start(lt_mod, any_actor(), any_text(), (const char*)a3, (const LumaPlace*)a4, (rnd(2) != 0), (LumaContentFxEffect*)a6);
        after_call(0, a6, (uint64_t)sizeof(LumaContentFxEffect) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaContentFxEffect(*(uint64_t*)a6);
        break;
    }
    case 47: {
        void* a3 = (void*)any_text();
        void* a4 = (void*)(void*)room(1);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_content_fx == 0) { status = -1000; break; }
        before_call(0, a6);
        status = (long long)s_luma_content_fx->start_on_model(lt_mod, any_LumaContentModel(), any_text(), (const char*)a3, (const LumaPlace*)a4, (rnd(2) != 0), (LumaContentFxEffect*)a6);
        after_call(0, a6, (uint64_t)sizeof(LumaContentFxEffect) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaContentFxEffect(*(uint64_t*)a6);
        break;
    }
    case 48: {
        if (s_luma_content_fx == 0) { status = -1000; break; }
        status = (long long)s_luma_content_fx->stop(lt_mod, any_LumaContentFxEffect(), (rnd(2) != 0));
        break;
    }
    case 49: {
        if (s_luma_content_fx == 0) { status = -1000; break; }
        status = (long long)s_luma_content_fx->tint(lt_mod, any_LumaContentFxEffect(), any_float(), (uint32_t)next());
        break;
    }
    case 50: {
        void* a4 = (void*)any_text();
        void* a5 = (void*)(void*)room(1);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_content_model == 0) { status = -1000; break; }
        before_call(0, a6);
        status = (long long)s_luma_content_model->attach(lt_mod, any_actor(), any_text(), (LumaContentModelFollow)any_small(), (const char*)a4, (const LumaPlace*)a5, (LumaContentModel*)a6);
        after_call(0, a6, (uint64_t)sizeof(LumaContentModel) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaContentModel(*(uint64_t*)a6);
        break;
    }
    case 51: {
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->detach(lt_mod, any_LumaContentModel());
        break;
    }
    case 52: {
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->show(lt_mod, any_LumaContentModel(), (rnd(2) != 0));
        break;
    }
    case 53: {
        void* a1 = (void*)(LumaPlayerPart*)some_LumaPlayerPart(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_content_model == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_content_model->player_parts(lt_mod, (LumaPlayerPart*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaPlayerPart)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 54: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        void* a4 = (void*)(const float*)floats();
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->set_param(lt_mod, any_LumaContentModel(), (const char*)a2, (const char*)a3, (const float*)a4);
        break;
    }
    case 55: {
        void* a2 = (void*)(LumaContentModelPose*)some_LumaContentModelPose(1, 0);
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->set_place(lt_mod, any_LumaContentModel(), (const LumaContentModelPose*)a2);
        break;
    }
    case 56: {
        void* a2 = (void*)any_text();
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->set_material_visible(lt_mod, any_LumaContentModel(), (const char*)a2, (rnd(2) != 0));
        break;
    }
    case 57: {
        void* a2 = (void*)any_text();
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->set_texture(lt_mod, any_LumaContentModel(), (const char*)a2, (uint32_t)any_int(), any_LumaDrawTexture());
        break;
    }
    case 58: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(LumaContentModelPose*)some_LumaContentModelPose(0, 0);
        if (s_luma_content_model == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_content_model->joint_pose(lt_mod, any_actor(), (const char*)a2, (LumaContentModelPose*)a3);
        after_call(0, a3, (uint64_t)stride(0, sizeof(LumaContentModelPose)) * (uint64_t)(1u), which);
        break;
    }
    case 59: {
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->share(lt_mod, any_LumaContentModel());
        break;
    }
    case 60: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(LumaContentModelPose*)some_LumaContentModelPose(1, 0);
        if (s_luma_content_model == 0) { status = -1000; break; }
        status = (long long)s_luma_content_model->set_joint_pose(lt_mod, any_LumaContentModel(), (const char*)a2, (const LumaContentModelPose*)a3);
        break;
    }
    case 61: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->count(lt_mod);
        break;
    }
    case 62: {
        void* a2 = (void*)(LumaDisplayInfo*)some_LumaDisplayInfo(0, 0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_display->info(lt_mod, (uint32_t)any_int(), (LumaDisplayInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaDisplayInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 63: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_display->watch(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 64: {
        void* a1 = (void*)(LumaDisplayDesc*)some_LumaDisplayDesc(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_display->open(lt_mod, (const LumaDisplayDesc*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaDisplay*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaDisplay) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaDisplay(*(uint64_t*)a4);
        break;
    }
    case 65: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->close(lt_mod, any_LumaDisplay());
        break;
    }
    case 66: {
        void* a2 = (void*)(LumaDisplayState*)some_LumaDisplayState(0, 0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_display->state(lt_mod, any_LumaDisplay(), (LumaDisplayState*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaDisplayState)) * (uint64_t)(1u), which);
        break;
    }
    case 67: {
        void* a2 = (void*)any_text();
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_title(lt_mod, any_LumaDisplay(), (const char*)a2);
        break;
    }
    case 68: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_size(lt_mod, any_LumaDisplay(), (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 69: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_flags(lt_mod, any_LumaDisplay(), (uint32_t)any_int());
        break;
    }
    case 70: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_resolution_scale(lt_mod, any_LumaDisplay(), any_float());
        break;
    }
    case 71: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_clear(lt_mod, any_LumaDisplay(), (uint32_t)next());
        break;
    }
    case 72: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_update(lt_mod, any_LumaDisplay(), (LumaDisplayUpdate)any_small());
        break;
    }
    case 73: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->invalidate(lt_mod, any_LumaDisplay());
        break;
    }
    case 74: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->present_now(lt_mod, any_LumaDisplay());
        break;
    }
    case 75: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->game_camera(lt_mod, any_LumaDisplay());
        break;
    }
    case 76: {
        void* a2 = (void*)(LumaDrawViewEye*)some_LumaDrawViewEye(1, 0);
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_eye(lt_mod, any_LumaDisplay(), (const LumaDrawViewEye*)a2);
        break;
    }
    case 77: {
        void* a2 = (void*)(LumaDrawViewCamera*)some_LumaDrawViewCamera(1, 0);
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_rig(lt_mod, any_LumaDisplay(), (const LumaDrawViewCamera*)a2);
        break;
    }
    case 78: {
        void* a2 = (void*)(const float*)floats();
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_camera(lt_mod, any_LumaDisplay(), (const float*)a2, any_float(), any_float());
        break;
    }
    case 79: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->no_camera(lt_mod, any_LumaDisplay());
        break;
    }
    case 80: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_lens_shift(lt_mod, any_LumaDisplay(), any_float(), any_float());
        break;
    }
    case 81: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_game_hud(lt_mod, any_LumaDisplay(), (LumaDisplayHud)any_small());
        break;
    }
    case 82: {
        void* a4 = (void*)(void*)room(0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_display->draw_at(lt_mod, any_LumaDisplay(), (LumaDisplayLayer)any_small(), (LumaDisplayDrawFn)(void*)called, (void*)a4);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 83: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->set_texture(lt_mod, any_LumaDisplay(), any_LumaDrawTexture(), (LumaDisplayFit)any_small());
        break;
    }
    case 84: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->attach_ui(lt_mod, any_LumaDisplay(), any_LumaUiScreen());
        break;
    }
    case 85: {
        if (s_luma_display == 0) { status = -1000; break; }
        status = (long long)s_luma_display->detach_ui(lt_mod, any_LumaUiScreen());
        break;
    }
    case 86: {
        void* a2 = (void*)(LumaDisplayTouch*)some_LumaDisplayTouch(2, 0);
        const uint32_t n3 = (uint32_t)any_count(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_display->touches(lt_mod, any_LumaDisplay(), (LumaDisplayTouch*)a2, n3, (uint32_t*)a4);
        after_call(0, a2, (uint64_t)sizeof(LumaDisplayTouch) * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 87: {
        void* a2 = (void*)(LumaDisplayMouse*)some_LumaDisplayMouse(0, 0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_display->mouse(lt_mod, any_LumaDisplay(), (LumaDisplayMouse*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDisplayMouse) * (uint64_t)(1u), which);
        break;
    }
    case 88: {
        void* a2 = (void*)(LumaDisplayPen*)some_LumaDisplayPen(0, 0);
        if (s_luma_display == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_display->pen(lt_mod, any_LumaDisplay(), (LumaDisplayPen*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDisplayPen) * (uint64_t)(1u), which);
        break;
    }
    case 89: {
        void* a3 = (void*)(void*)room(0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_draw->at(lt_mod, (LumaDrawPoint)any_small(), (LumaDrawFn)(void*)drawn, (void*)a3);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 90: {
        void* a1 = (void*)(LumaDrawScreen*)some_LumaDrawScreen(0, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_draw->screen(lt_mod, (LumaDrawScreen*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaDrawScreen)) * (uint64_t)(1u), which);
        break;
    }
    case 91: {
        void* a1 = (void*)(LumaDrawRect*)some_LumaDrawRect(1, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->rect(lt_mod, (const LumaDrawRect*)a1, (uint32_t)next());
        break;
    }
    case 92: {
        void* a1 = (void*)(LumaDrawRect*)some_LumaDrawRect(1, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->rect_outline(lt_mod, (const LumaDrawRect*)a1, any_float(), (uint32_t)next());
        break;
    }
    case 93: {
        LumaDrawVec2 a1; fill_LumaDrawVec2(&a1, 0);
        LumaDrawVec2 a2; fill_LumaDrawVec2(&a2, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->line(lt_mod, a1, a2, any_float(), (uint32_t)next());
        break;
    }
    case 94: {
        void* a1 = (void*)(LumaDrawVec2*)some_LumaDrawVec2(1, 0);
        void* a2 = (void*)(void*)room(1);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->tri(lt_mod, (const LumaDrawVec2*)a1, (const LumaColor*)a2);
        break;
    }
    case 95: {
        void* a2 = (void*)(LumaDrawRect*)some_LumaDrawRect(1, 0);
        void* a3 = (void*)(LumaDrawRect*)some_LumaDrawRect(1, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->image(lt_mod, any_LumaDrawTexture(), (const LumaDrawRect*)a2, (const LumaDrawRect*)a3, (uint32_t)next());
        break;
    }
    case 96: {
        void* a2 = (void*)any_text();
        void* a9 = (void*)(void*)room(0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a9);
        status = (long long)s_luma_draw->text(lt_mod, any_LumaDrawFont(), (const char*)a2, any_float(), any_float(), any_float(), (uint32_t)next(), (LumaDrawAlign)any_small(), any_float(), (float*)a9);
        after_call(0, a9, (uint64_t)sizeof(float) * (uint64_t)(1u), which);
        break;
    }
    case 97: {
        void* a2 = (void*)any_text();
        const float n3 = (float)any_count(1);
        void* a5 = (void*)(LumaDrawVec2*)some_LumaDrawVec2(0, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a5);
        status = (long long)s_luma_draw->text_measure(lt_mod, any_LumaDrawFont(), (const char*)a2, n3, any_float(), (LumaDrawVec2*)a5);
        after_call(0, a5, (uint64_t)sizeof(LumaDrawVec2) * (uint64_t)(1u), which);
        break;
    }
    case 98: {
        void* a1 = (void*)(LumaDrawRect*)some_LumaDrawRect(1, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->clip_push(lt_mod, (const LumaDrawRect*)a1);
        break;
    }
    case 99: {
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->clip_pop(lt_mod);
        break;
    }
    case 100: {
        void* a1 = (void*)(const float*)floats();
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->transform_push(lt_mod, (const float*)a1);
        break;
    }
    case 101: {
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->transform_pop(lt_mod);
        break;
    }
    case 102: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw->font(lt_mod, (const char*)a1, (LumaDrawFont*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawFont) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawFont(*(uint64_t*)a2);
        break;
    }
    case 103: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw->texture(lt_mod, (const char*)a1, (LumaDrawTexture*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawTexture) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawTexture(*(uint64_t*)a2);
        break;
    }
    case 104: {
        void* a3 = (void*)(void*)room(1);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a5);
        status = (long long)s_luma_draw->texture_from_pixels(lt_mod, (uint32_t)any_int(), (uint32_t)any_int(), (const void*)a3, (uint32_t)any_int(), (LumaDrawTexture*)a5);
        after_call(0, a5, (uint64_t)sizeof(LumaDrawTexture) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaDrawTexture(*(uint64_t*)a5);
        break;
    }
    case 105: {
        void* a6 = (void*)(void*)room(1);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->texture_update(lt_mod, any_LumaDrawTexture(), (uint32_t)any_int(), (uint32_t)any_int(), (uint32_t)any_int(), (uint32_t)any_int(), (const void*)a6, (uint32_t)any_int());
        break;
    }
    case 106: {
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a3);
        status = (long long)s_luma_draw->texture_size(lt_mod, any_LumaDrawTexture(), (uint32_t*)a2, (uint32_t*)a3);
        after_call(0, a2, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 107: {
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->texture_free(lt_mod, any_LumaDrawTexture());
        break;
    }
    case 108: {
        void* a1 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        void* a2 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->line3(lt_mod, (const LumaDrawVec3*)a1, (const LumaDrawVec3*)a2, any_float(), (uint32_t)next());
        break;
    }
    case 109: {
        void* a1 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        void* a2 = (void*)(void*)room(1);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->tri3(lt_mod, (const LumaDrawVec3*)a1, (const LumaColor*)a2);
        break;
    }
    case 110: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(const float*)floats();
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->mesh(lt_mod, (const char*)a1, (const float*)a2, (uint32_t)next());
        break;
    }
    case 111: {
        void* a2 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->billboard(lt_mod, any_LumaDrawTexture(), (const LumaDrawVec3*)a2, any_float(), any_float(), (uint32_t)next());
        break;
    }
    case 112: {
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->set_life_icon(lt_mod, any_LumaDrawTexture());
        break;
    }
    case 113: {
        if (s_luma_draw == 0) { status = -1000; break; }
        status = (long long)s_luma_draw->clear_life_icon(lt_mod);
        break;
    }
    case 114: {
        void* a1 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        void* a2 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(0, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw->world_to_screen(lt_mod, (const LumaDrawVec3*)a1, (LumaDrawVec3*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawVec3) * (uint64_t)(1u), which);
        break;
    }
    case 115: {
        void* a3 = (void*)(LumaDrawRay*)some_LumaDrawRay(0, 0);
        if (s_luma_draw == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_draw->screen_to_ray(lt_mod, any_float(), any_float(), (LumaDrawRay*)a3);
        after_call(0, a3, (uint64_t)sizeof(LumaDrawRay) * (uint64_t)(1u), which);
        break;
    }
    case 116: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw_inst->of(lt_mod, any_actor(), (LumaDrawInst*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawInst) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawInst(*(uint64_t*)a2);
        break;
    }
    case 117: {
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_inst->set_colour(lt_mod, any_LumaDrawInst(), (uint32_t)next());
        break;
    }
    case 118: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        void* a4 = (void*)(const float*)floats();
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_inst->set_material_param(lt_mod, any_LumaDrawInst(), (const char*)a2, (const char*)a3, (const float*)a4);
        break;
    }
    case 119: {
        void* a2 = (void*)any_text();
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_inst->set_texture(lt_mod, any_LumaDrawInst(), (const char*)a2, (uint32_t)any_int(), any_LumaDrawTexture());
        break;
    }
    case 120: {
        void* a2 = (void*)any_text();
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_inst->set_visible(lt_mod, any_LumaDrawInst(), (const char*)a2, (int32_t)any_int());
        break;
    }
    case 121: {
        void* a2 = (void*)(const float*)floats();
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_inst->set_scale(lt_mod, any_LumaDrawInst(), (const float*)a2);
        break;
    }
    case 122: {
        if (s_luma_draw_inst == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_inst->release(lt_mod, any_LumaDrawInst());
        break;
    }
    case 123: {
        void* a1 = (void*)(LumaDrawLightDesc*)some_LumaDrawLightDesc(1, 0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw_light == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw_light->add(lt_mod, (const LumaDrawLightDesc*)a1, (LumaDrawLight*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawLight) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawLight(*(uint64_t*)a2);
        break;
    }
    case 124: {
        void* a2 = (void*)(const float*)floats();
        if (s_luma_draw_light == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_light->move(lt_mod, any_LumaDrawLight(), (const float*)a2);
        break;
    }
    case 125: {
        void* a2 = (void*)(LumaDrawLightDesc*)some_LumaDrawLightDesc(1, 0);
        if (s_luma_draw_light == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_light->set(lt_mod, any_LumaDrawLight(), (const LumaDrawLightDesc*)a2);
        break;
    }
    case 126: {
        if (s_luma_draw_light == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_light->remove(lt_mod, any_LumaDrawLight());
        break;
    }
    case 127: {
        void* a1 = (void*)(LumaDrawSun*)some_LumaDrawSun(1, 0);
        if (s_luma_draw_light == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_light->set_sun(lt_mod, (const LumaDrawSun*)a1);
        break;
    }
    case 128: {
        void* a1 = (void*)(LumaDrawFog*)some_LumaDrawFog(1, 0);
        if (s_luma_draw_light == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_light->set_fog(lt_mod, (const LumaDrawFog*)a1);
        break;
    }
    case 129: {
        void* a3 = (void*)(void*)room(0);
        if (s_luma_draw_native == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_draw_native->at(lt_mod, (LumaDrawPoint)any_small(), (LumaDrawNativeFn)(void*)called, (void*)a3);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 130: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_draw_native == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_draw_native->backend(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 131: {
        void* a1 = (void*)(LumaDrawNativeMesh*)some_LumaDrawNativeMesh(1, 0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw_native == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw_native->trace(lt_mod, (const LumaDrawNativeMesh*)a1, (LumaDrawNativeTraced*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawNativeTraced) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawNativeTraced(*(uint64_t*)a2);
        break;
    }
    case 132: {
        void* a2 = (void*)(const float*)floats();
        if (s_luma_draw_native == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_native->trace_place(lt_mod, any_LumaDrawNativeTraced(), (const float*)a2);
        break;
    }
    case 133: {
        if (s_luma_draw_native == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_native->trace_end(lt_mod, any_LumaDrawNativeTraced());
        break;
    }
    case 134: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw_post == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw_post->program(lt_mod, (const char*)a1, (LumaDrawPostProgram*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawPostProgram) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawPostProgram(*(uint64_t*)a2);
        break;
    }
    case 135: {
        if (s_luma_draw_post == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_post->set(lt_mod, (LumaDrawPostStage)any_small(), any_LumaDrawPostProgram());
        break;
    }
    case 136: {
        void* a2 = (void*)(const float*)floats();
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_draw_post == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_post->params(lt_mod, (LumaDrawPostStage)any_small(), (const float*)a2, n3);
        break;
    }
    case 137: {
        if (s_luma_draw_post == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_post->program_free(lt_mod, any_LumaDrawPostProgram());
        break;
    }
    case 138: {
        if (s_luma_draw_post == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_post->set_pass(lt_mod, (LumaDrawPostStage)any_small(), (uint32_t)any_int(), any_LumaDrawPostProgram());
        break;
    }
    case 139: {
        void* a3 = (void*)(const float*)floats();
        const uint32_t n4 = (uint32_t)any_count(1);
        if (s_luma_draw_post == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_post->params_pass(lt_mod, (LumaDrawPostStage)any_small(), (uint32_t)any_int(), (const float*)a3, n4);
        break;
    }
    case 140: {
        if (s_luma_draw_post == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_post->set_texture(lt_mod, (LumaDrawPostStage)any_small(), (uint32_t)any_int(), (uint32_t)any_int(), any_LumaDrawTexture());
        break;
    }
    case 141: {
        void* a4 = (void*)(void*)room(0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_draw_view->create(lt_mod, (uint32_t)any_int(), (uint32_t)any_int(), (uint32_t)next(), (LumaDrawViewRegion*)a4);
        after_call(0, a4, (uint64_t)sizeof(LumaDrawViewRegion) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaDrawViewRegion(*(uint64_t*)a4);
        break;
    }
    case 142: {
        void* a2 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        void* a3 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        void* a4 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->camera(lt_mod, any_LumaDrawViewRegion(), (const LumaDrawVec3*)a2, (const LumaDrawVec3*)a3, (const LumaDrawVec3*)a4, any_float());
        break;
    }
    case 143: {
        void* a3 = (void*)(LumaDrawVec3*)some_LumaDrawVec3(1, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->follow(lt_mod, any_LumaDrawViewRegion(), any_actor(), (const LumaDrawVec3*)a3, any_float());
        break;
    }
    case 144: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw_view->texture(lt_mod, any_LumaDrawViewRegion(), (LumaDrawTexture*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawTexture) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawTexture(*(uint64_t*)a2);
        break;
    }
    case 145: {
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->set_on(lt_mod, any_LumaDrawViewRegion(), (int32_t)any_int());
        break;
    }
    case 146: {
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->release(lt_mod, any_LumaDrawViewRegion());
        break;
    }
    case 147: {
        void* a2 = (void*)(LumaDrawViewCamera*)some_LumaDrawViewCamera(1, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->rig(lt_mod, any_LumaDrawViewRegion(), (const LumaDrawViewCamera*)a2);
        break;
    }
    case 148: {
        void* a1 = (void*)(LumaDrawViewCamera*)some_LumaDrawViewCamera(1, 0);
        void* a2 = (void*)(LumaDrawViewEye*)some_LumaDrawViewEye(0, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_draw_view->eye_of(lt_mod, (const LumaDrawViewCamera*)a1, (LumaDrawViewEye*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawViewEye) * (uint64_t)(1u), which);
        break;
    }
    case 149: {
        void* a1 = (void*)(LumaDrawViewEye*)some_LumaDrawViewEye(1, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->main_eye(lt_mod, (const LumaDrawViewEye*)a1);
        break;
    }
    case 150: {
        void* a1 = (void*)(LumaDrawViewCamera*)some_LumaDrawViewCamera(1, 0);
        void* a2 = (void*)(LumaDrawViewLook*)some_LumaDrawViewLook(1, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->main_rig(lt_mod, (const LumaDrawViewCamera*)a1, (const LumaDrawViewLook*)a2);
        break;
    }
    case 151: {
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->main_cut(lt_mod);
        break;
    }
    case 152: {
        void* a2 = (void*)(LumaDrawViewStage*)some_LumaDrawViewStage(1, 0);
        if (s_luma_draw_view == 0) { status = -1000; break; }
        status = (long long)s_luma_draw_view->stage(lt_mod, any_LumaDrawViewRegion(), (const LumaDrawViewStage*)a2);
        break;
    }
    case 153: {
        void* a3 = (void*)(void*)room(0);
        if (s_luma_events == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_events->watch(lt_mod, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a3);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 154: {
        void* a3 = (void*)(void*)room(0);
        if (s_luma_events == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_events->watch_kinds(lt_mod, (uint64_t)any_int(), (LumaEventFn)(void*)called, (void*)a3);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 155: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_fs->read(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 156: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_fs->read_package(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 157: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_fs->take_read(lt_mod, any_LumaHandle(), (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 158: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_fs->write(lt_mod, (const char*)a1, (const void*)a2, n3, (LumaEventFn)(void*)called, (void*)a5, (LumaHandle*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaHandle(*(uint64_t*)a6);
        break;
    }
    case 159: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_fs->remove(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 160: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_fs->move(lt_mod, (const char*)a1, (const char*)a2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 161: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_fs->list(lt_mod, (const char*)a1, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 162: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_fs->list_package(lt_mod, (const char*)a1, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 163: {
        void* a2 = (void*)(char*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_fs == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_fs->take_list(lt_mod, any_LumaHandle(), (char*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 164: {
        if (s_luma_fs == 0) { status = -1000; break; }
        status = (long long)s_luma_fs->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 165: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_fs_exchange->read(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 166: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_fs_exchange->take_read(lt_mod, any_LumaHandle(), (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 167: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_fs_exchange->write(lt_mod, (const char*)a1, (const void*)a2, n3, (LumaEventFn)(void*)called, (void*)a5, (LumaHandle*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaHandle(*(uint64_t*)a6);
        break;
    }
    case 168: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_fs_exchange->remove(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 169: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_fs_exchange->move(lt_mod, (const char*)a1, (const char*)a2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 170: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_fs_exchange->list(lt_mod, (const char*)a1, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 171: {
        void* a2 = (void*)(char*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_fs_exchange->take_list(lt_mod, any_LumaHandle(), (char*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 172: {
        if (s_luma_fs_exchange == 0) { status = -1000; break; }
        status = (long long)s_luma_fs_exchange->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 173: {
        void* a1 = (void*)(LumaGameGalaxy*)some_LumaGameGalaxy(1, 0);
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->add_galaxy(lt_mod, (const LumaGameGalaxy*)a1);
        break;
    }
    case 174: {
        void* a1 = (void*)(LumaGameFlag*)some_LumaGameFlag(1, 0);
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_event_flag(lt_mod, (const LumaGameFlag*)a1);
        break;
    }
    case 175: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_object_change(lt_mod, (uint32_t)any_int(), (const char*)a2, (const char*)a3);
        break;
    }
    case 176: {
        void* a2 = (void*)(LumaGameComet*)some_LumaGameComet(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_comet_schedule(lt_mod, (uint32_t)any_int(), (const LumaGameComet*)a2, n3);
        break;
    }
    case 177: {
        void* a1 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_comet_time_limit(lt_mod, (const char*)a1, (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 178: {
        void* a2 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_player_constant(lt_mod, (uint32_t)any_int(), (const char*)a2, (uint32_t)any_int(), any_float());
        break;
    }
    case 179: {
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_game->player_constant(lt_mod, (uint32_t)any_int(), (const char*)a2, (uint32_t)any_int(), (float*)a4);
        after_call(0, a4, (uint64_t)sizeof(float) * (uint64_t)(1u), which);
        break;
    }
    case 180: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a3 = (void*)(LumaGameTextOptions*)some_LumaGameTextOptions(1, 0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_game->add_text_replacement(lt_mod, (const char*)a1, (const char*)a2, (const LumaGameTextOptions*)a3, (LumaGameTextReplacement*)a4);
        after_call(0, a4, (uint64_t)sizeof(LumaGameTextReplacement) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaGameTextReplacement(*(uint64_t*)a4);
        break;
    }
    case 181: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->remove_text_replacement(lt_mod, any_LumaGameTextReplacement());
        break;
    }
    case 182: {
        void* a1 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_player_name_replacement(lt_mod, (const char*)a1);
        break;
    }
    case 183: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->change_object(lt_mod, (uint32_t)any_int(), (const char*)a2, (const char*)a3);
        break;
    }
    case 184: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(char*)room(0);
        const uint64_t n4 = (uint64_t)any_count(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_game->object_change(lt_mod, (uint32_t)any_int(), (const char*)a2, (char*)a3, n4);
        after_call(0, a3, (uint64_t)1 * (uint64_t)(n4), which);
        break;
    }
    case 185: {
        void* a1 = (void*)(LumaGameFlag*)some_LumaGameFlag(1, 0);
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->change_event_flag(lt_mod, (const LumaGameFlag*)a1);
        break;
    }
    case 186: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaGameFlag*)some_LumaGameFlag(0, 0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_game->event_flag(lt_mod, (const char*)a1, (LumaGameFlag*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaGameFlag)) * (uint64_t)(1u), which);
        break;
    }
    case 187: {
        void* a2 = (void*)(LumaGameComet*)some_LumaGameComet(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->change_comet_schedule(lt_mod, (uint32_t)any_int(), (const LumaGameComet*)a2, n3);
        break;
    }
    case 188: {
        void* a2 = (void*)(LumaGameComet*)some_LumaGameComet(2, 0);
        const uint32_t n3 = (uint32_t)any_count(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_game->comet_schedule(lt_mod, (uint32_t)any_int(), (LumaGameComet*)a2, n3, (uint32_t*)a4);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaGameComet)) * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 189: {
        void* a1 = (void*)(LumaGameProgress*)some_LumaGameProgress(0, 0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_game->progress(lt_mod, (LumaGameProgress*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaGameProgress)) * (uint64_t)(1u), which);
        break;
    }
    case 190: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_game->power_star(lt_mod, (const char*)a1, (uint32_t)any_int(), (uint32_t*)a3);
        after_call(0, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 191: {
        void* a1 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_power_star(lt_mod, (const char*)a1, (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 192: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_grand_star(lt_mod, (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 193: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_green_star(lt_mod, (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 194: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_open_domes(lt_mod, (uint32_t)any_int());
        break;
    }
    case 195: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_game->story_flag(lt_mod, (const char*)a1, (uint32_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 196: {
        void* a1 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_story_flag(lt_mod, (const char*)a1, (uint32_t)any_int());
        break;
    }
    case 197: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->set_luigi_unlocked(lt_mod, (uint32_t)any_int());
        break;
    }
    case 198: {
        void* a1 = (void*)any_text();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->warp(lt_mod, (const char*)a1, (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 199: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->seed_random(lt_mod, (uint32_t)any_int());
        break;
    }
    case 200: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_game->random_state(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 201: {
        void* a1 = (void*)(LumaGameColliderDesc*)some_LumaGameColliderDesc(1, 0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_game == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_game->add_collider(lt_mod, (const LumaGameColliderDesc*)a1, (LumaGameCollider*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaGameCollider) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaGameCollider(*(uint64_t*)a2);
        break;
    }
    case 202: {
        void* a2 = (void*)(const float*)floats();
        void* a3 = (void*)(const float*)floats();
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->move_collider(lt_mod, any_LumaGameCollider(), (const float*)a2, (const float*)a3);
        break;
    }
    case 203: {
        if (s_luma_game == 0) { status = -1000; break; }
        status = (long long)s_luma_game->remove_collider(lt_mod, any_LumaGameCollider());
        break;
    }
    case 204: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->action(lt_mod, (const char*)a1, (LumaInputAction*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaInputAction) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaInputAction(*(uint64_t*)a2);
        break;
    }
    case 205: {
        void* a2 = (void*)(LumaInputState*)some_LumaInputState(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->read(lt_mod, any_LumaInputAction(), (LumaInputState*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputState)) * (uint64_t)(1u), which);
        break;
    }
    case 206: {
        void* a2 = (void*)(LumaInputGame*)some_LumaInputGame(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->game(lt_mod, (uint32_t)any_int(), (LumaInputGame*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputGame)) * (uint64_t)(1u), which);
        break;
    }
    case 207: {
        void* a2 = (void*)(LumaInputGame*)some_LumaInputGame(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->game_raw(lt_mod, (uint32_t)any_int(), (LumaInputGame*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputGame)) * (uint64_t)(1u), which);
        break;
    }
    case 208: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->device(lt_mod, (uint32_t)any_int(), (uint32_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 209: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->watch_device(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 210: {
        void* a1 = (void*)(LumaInputTextRequest*)some_LumaInputTextRequest(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_input->text_request(lt_mod, (const LumaInputTextRequest*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 211: {
        void* a2 = (void*)(char*)room(0);
        const uint32_t n3 = (uint32_t)any_count(0);
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        before_call(2, a5);
        status = (long long)s_luma_input->text_peek(lt_mod, any_LumaHandle(), (char*)a2, n3, (uint32_t*)a4, (uint32_t*)a5);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        after_call(2, a5, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 212: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->text_cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 213: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->rumble(lt_mod, (uint32_t)any_int(), any_float(), any_float());
        break;
    }
    case 214: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->pointer_source(lt_mod, (LumaInputPad)any_small(), (LumaInputPointerSource)any_small(), any_float());
        break;
    }
    case 215: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_input->user_action(lt_mod, (uint64_t)any_int(), (const char*)a2, (LumaInputAction*)a3);
        after_call(0, a3, (uint64_t)sizeof(LumaInputAction) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaInputAction(*(uint64_t*)a3);
        break;
    }
    case 216: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->look_mode(lt_mod, (LumaInputPad)any_small(), (int32_t)any_int(), any_float());
        break;
    }
    case 217: {
        void* a2 = (void*)(LumaInputLook*)some_LumaInputLook(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->look(lt_mod, (LumaInputPad)any_small(), (LumaInputLook*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputLook)) * (uint64_t)(1u), which);
        break;
    }
    case 218: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_input->mouse_wheel(lt_mod, (float*)a1);
        after_call(0, a1, (uint64_t)sizeof(float) * (uint64_t)(1u), which);
        break;
    }
    case 219: {
        void* a1 = (void*)(LumaInputMouse*)some_LumaInputMouse(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_input->mouse_state(lt_mod, (LumaInputMouse*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInputMouse)) * (uint64_t)(1u), which);
        break;
    }
    case 220: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->capture_game_input(lt_mod, (int32_t)any_int());
        break;
    }
    case 221: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->seats(lt_mod, (uint32_t)any_int());
        break;
    }
    case 222: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->set_light(lt_mod, (uint32_t)any_int(), (uint32_t)any_int(), (uint32_t)any_int(), (uint32_t)any_int());
        break;
    }
    case 223: {
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->light_off(lt_mod, (uint32_t)any_int());
        break;
    }
    case 224: {
        void* a2 = (void*)(LumaInputRumble*)some_LumaInputRumble(1, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        status = (long long)s_luma_input->rumble_ex(lt_mod, (uint32_t)any_int(), (const LumaInputRumble*)a2);
        break;
    }
    case 225: {
        void* a2 = (void*)(LumaInputMotion*)some_LumaInputMotion(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->motion(lt_mod, (uint32_t)any_int(), (LumaInputMotion*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputMotion)) * (uint64_t)(1u), which);
        break;
    }
    case 226: {
        void* a2 = (void*)(LumaInputTouch*)some_LumaInputTouch(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->touch(lt_mod, (uint32_t)any_int(), (LumaInputTouch*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputTouch)) * (uint64_t)(1u), which);
        break;
    }
    case 227: {
        void* a2 = (void*)(LumaInputController*)some_LumaInputController(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->controller_info(lt_mod, (uint32_t)any_int(), (LumaInputController*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputController)) * (uint64_t)(1u), which);
        break;
    }
    case 228: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaInputKey*)some_LumaInputKey(0, 0);
        if (s_luma_input == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input->key_state(lt_mod, (const char*)a1, (LumaInputKey*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInputKey)) * (uint64_t)(1u), which);
        break;
    }
    case 229: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_input_inject == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_input_inject->begin(lt_mod, (uint32_t)any_int(), (LumaInputInject*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaInputInject) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaInputInject(*(uint64_t*)a2);
        break;
    }
    case 230: {
        void* a2 = (void*)(LumaInputGame*)some_LumaInputGame(1, 0);
        if (s_luma_input_inject == 0) { status = -1000; break; }
        status = (long long)s_luma_input_inject->set(lt_mod, any_LumaInputInject(), (const LumaInputGame*)a2);
        break;
    }
    case 231: {
        if (s_luma_input_inject == 0) { status = -1000; break; }
        status = (long long)s_luma_input_inject->end(lt_mod, any_LumaInputInject());
        break;
    }
    case 232: {
        void* a1 = (void*)(LumaInputDeviceInfo*)some_LumaInputDeviceInfo(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_input_dev == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_input_dev->list(lt_mod, (LumaInputDeviceInfo*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInputDeviceInfo)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 233: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_input_dev == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_input_dev->open(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 234: {
        void* a2 = (void*)(void*)room(1);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_input_dev == 0) { status = -1000; break; }
        status = (long long)s_luma_input_dev->write(lt_mod, any_LumaHandle(), (const void*)a2, n3);
        break;
    }
    case 235: {
        if (s_luma_input_dev == 0) { status = -1000; break; }
        status = (long long)s_luma_input_dev->close(lt_mod, any_LumaHandle());
        break;
    }
    case 236: {
        void* a1 = (void*)(LumaInspectStage*)some_LumaInspectStage(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_inspect->stage_list(lt_mod, (LumaInspectStage*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInspectStage)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 237: {
        void* a1 = (void*)(LumaInspectNow*)some_LumaInspectNow(0, 0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_inspect->stage_current(lt_mod, (LumaInspectNow*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInspectNow)) * (uint64_t)(1u), which);
        break;
    }
    case 238: {
        if (s_luma_inspect == 0) { status = -1000; break; }
        status = (long long)s_luma_inspect->stage_reload(lt_mod);
        break;
    }
    case 239: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_inspect->grand_stars(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 240: {
        if (s_luma_inspect == 0) { status = -1000; break; }
        status = (long long)s_luma_inspect->set_grand_stars(lt_mod, (uint32_t)any_int());
        break;
    }
    case 241: {
        void* a1 = (void*)(LumaInspectActor*)some_LumaInspectActor(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_inspect->scene_actors(lt_mod, (LumaInspectActor*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInspectActor)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 242: {
        void* a1 = (void*)(const float*)floats();
        void* a2 = (void*)(const float*)floats();
        void* a4 = (void*)(LumaInspectActor*)some_LumaInspectActor(0, 0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_inspect->pick_actor(lt_mod, (const float*)a1, (const float*)a2, any_float(), (LumaInspectActor*)a4);
        after_call(0, a4, (uint64_t)stride(0, sizeof(LumaInspectActor)) * (uint64_t)(1u), which);
        break;
    }
    case 243: {
        void* a1 = (void*)(const float*)floats();
        void* a3 = (void*)(LumaInspectTri*)some_LumaInspectTri(2, 0);
        const uint32_t n4 = (uint32_t)any_count(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a5);
        status = (long long)s_luma_inspect->collision_near(lt_mod, (const float*)a1, any_float(), (LumaInspectTri*)a3, n4, (uint32_t*)a5);
        after_call(0, a3, (uint64_t)stride(0, sizeof(LumaInspectTri)) * (uint64_t)(n4), which);
        after_call(1, a5, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 244: {
        void* a1 = (void*)(const float*)floats();
        void* a3 = (void*)(LumaInspectGravity*)some_LumaInspectGravity(2, 0);
        const uint32_t n4 = (uint32_t)any_count(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a5);
        status = (long long)s_luma_inspect->gravity_fields(lt_mod, (const float*)a1, any_float(), (LumaInspectGravity*)a3, n4, (uint32_t*)a5);
        after_call(0, a3, (uint64_t)stride(0, sizeof(LumaInspectGravity)) * (uint64_t)(n4), which);
        after_call(1, a5, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 245: {
        void* a1 = (void*)(LumaInspectArea*)some_LumaInspectArea(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_inspect->areas(lt_mod, (LumaInspectArea*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInspectArea)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 246: {
        void* a2 = (void*)(LumaInspectSensor*)some_LumaInspectSensor(2, 0);
        const uint32_t n3 = (uint32_t)any_count(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_inspect->hit_sensors(lt_mod, (uint64_t)any_int(), (LumaInspectSensor*)a2, n3, (uint32_t*)a4);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInspectSensor)) * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 247: {
        void* a2 = (void*)(LumaInspectRail*)some_LumaInspectRail(0, 0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_inspect->rail(lt_mod, (uint64_t)any_int(), (LumaInspectRail*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInspectRail)) * (uint64_t)(1u), which);
        break;
    }
    case 248: {
        void* a2 = (void*)(LumaInspectPoint*)some_LumaInspectPoint(2, 0);
        const uint32_t n3 = (uint32_t)any_count(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_inspect->rail_points(lt_mod, (uint64_t)any_int(), (LumaInspectPoint*)a2, n3, (uint32_t*)a4);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInspectPoint)) * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 249: {
        void* a3 = (void*)(LumaInspectPoint*)some_LumaInspectPoint(0, 0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_inspect->rail_position(lt_mod, (uint64_t)any_int(), any_float(), (LumaInspectPoint*)a3);
        after_call(0, a3, (uint64_t)stride(0, sizeof(LumaInspectPoint)) * (uint64_t)(1u), which);
        break;
    }
    case 250: {
        void* a3 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_inspect->switch_on(lt_mod, (int32_t)any_int(), (uint32_t)any_int(), (uint32_t*)a3);
        after_call(0, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 251: {
        void* a1 = (void*)(LumaInspectSwitch*)some_LumaInspectSwitch(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_inspect->switches(lt_mod, (LumaInspectSwitch*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaInspectSwitch)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 252: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_inspect->actor_from_handle(lt_mod, (uint64_t)any_int(), (LumaActor*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaActor) * (uint64_t)(1u), which);
        break;
    }
    case 253: {
        void* a2 = (void*)(LumaInspectActor*)some_LumaInspectActor(0, 0);
        if (s_luma_inspect == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_inspect->actor(lt_mod, (uint64_t)any_int(), (LumaInspectActor*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaInspectActor)) * (uint64_t)(1u), which);
        break;
    }
    case 254: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_mii->count(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 255: {
        void* a2 = (void*)(LumaMiiInfo*)some_LumaMiiInfo(0, 0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mii->at(lt_mod, (uint32_t)any_int(), (LumaMiiInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaMiiInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 256: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaMiiInfo*)some_LumaMiiInfo(0, 0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mii->find(lt_mod, (const char*)a1, (LumaMiiInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaMiiInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 257: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        void* a4 = (void*)(void*)room(1);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a5);
        status = (long long)s_luma_mii->attach_head(lt_mod, any_actor(), (const char*)a2, (const char*)a3, (const LumaPlace*)a4, (LumaMiiHead*)a5);
        after_call(0, a5, (uint64_t)sizeof(LumaMiiHead) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaMiiHead(*(uint64_t*)a5);
        break;
    }
    case 258: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_expression(lt_mod, any_LumaMiiHead(), (LumaMiiExpression)any_small());
        break;
    }
    case 259: {
        void* a2 = (void*)(LumaMiiFaceOverride*)some_LumaMiiFaceOverride(1, 0);
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_face_override(lt_mod, any_LumaMiiHead(), (const LumaMiiFaceOverride*)a2);
        break;
    }
    case 260: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_auto_blink(lt_mod, any_LumaMiiHead(), (rnd(2) != 0));
        break;
    }
    case 261: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->show(lt_mod, any_LumaMiiHead(), (rnd(2) != 0));
        break;
    }
    case 262: {
        void* a2 = (void*)(void*)room(1);
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_place(lt_mod, any_LumaMiiHead(), (const LumaPlace*)a2);
        break;
    }
    case 263: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_scale(lt_mod, any_LumaMiiHead(), any_float());
        break;
    }
    case 264: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->detach_head(lt_mod, any_LumaMiiHead());
        break;
    }
    case 265: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mii->icon(lt_mod, (const char*)a1, (LumaDrawTexture*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaDrawTexture) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaDrawTexture(*(uint64_t*)a2);
        break;
    }
    case 266: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_mii->icon_of(lt_mod, (const char*)a1, (LumaMiiExpression)any_small(), (LumaDrawTexture*)a3);
        after_call(0, a3, (uint64_t)sizeof(LumaDrawTexture) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaDrawTexture(*(uint64_t*)a3);
        break;
    }
    case 267: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mii->watch(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 268: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_mii->export_bytes(lt_mod, (const char*)a1, (const void**)a2, (uint64_t*)a3);
        after_call(0, a3, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 269: {
        void* a2 = (void*)(void*)room(1);
        const uint32_t n3 = (uint32_t)any_count(1);
        void* a4 = (void*)any_text();
        void* a5 = (void*)(void*)room(1);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a6);
        status = (long long)s_luma_mii->attach_head_bytes(lt_mod, any_actor(), (const void*)a2, n3, (const char*)a4, (const LumaPlace*)a5, (LumaMiiHead*)a6);
        after_call(0, a6, (uint64_t)sizeof(LumaMiiHead) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaMiiHead(*(uint64_t*)a6);
        break;
    }
    case 270: {
        void* a1 = (void*)(void*)room(1);
        const uint32_t n2 = (uint32_t)any_count(1);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_mii->icon_bytes(lt_mod, (const void*)a1, n2, (LumaMiiExpression)any_small(), (LumaDrawTexture*)a4);
        after_call(0, a4, (uint64_t)sizeof(LumaDrawTexture) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaDrawTexture(*(uint64_t*)a4);
        break;
    }
    case 271: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_part_visible(lt_mod, any_LumaMiiHead(), (int32_t)any_int(), (rnd(2) != 0));
        break;
    }
    case 272: {
        void* a3 = (void*)(LumaMiiPartLook*)some_LumaMiiPartLook(1, 0);
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_part_look(lt_mod, any_LumaMiiHead(), (int32_t)any_int(), (const LumaMiiPartLook*)a3);
        break;
    }
    case 273: {
        if (s_luma_mii == 0) { status = -1000; break; }
        status = (long long)s_luma_mii->set_opacity(lt_mod, any_LumaMiiHead(), any_float());
        break;
    }
    case 274: {
        void* a1 = (void*)(char*)room(0);
        const uint64_t n2 = (uint64_t)any_count(0);
        if (s_luma_mii == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_mii->active_save_mii(lt_mod, (char*)a1, n2);
        after_call(0, a1, (uint64_t)1 * (uint64_t)(n2), which);
        break;
    }
    case 275: {
        if (s_luma_mods == 0) { status = -1000; break; }
        status = (long long)s_luma_mods->count(lt_mod);
        break;
    }
    case 276: {
        void* a2 = (void*)(LumaModsInfo*)some_LumaModsInfo(0, 0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->at(lt_mod, (uint32_t)any_int(), (LumaModsInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaModsInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 277: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaModsInfo*)some_LumaModsInfo(0, 0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->find(lt_mod, (const char*)a1, (LumaModsInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaModsInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 278: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(char*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->option(lt_mod, (const char*)a1, (char*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 279: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->watch_options(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 280: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->watch_mods(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 281: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(char*)room(0);
        const uint64_t n4 = (uint64_t)any_count(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a5);
        status = (long long)s_luma_mods->kit_names(lt_mod, (uint64_t)any_int(), (const char*)a2, (char*)a3, n4, (uint64_t*)a5);
        after_call(0, a3, (uint64_t)1 * (uint64_t)(n4), which);
        after_call(1, a5, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 282: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        const uint64_t n5 = (uint64_t)any_count(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a6);
        status = (long long)s_luma_mods->kit_read(lt_mod, (uint64_t)any_int(), (const char*)a2, (const char*)a3, (void*)a4, n5, (uint64_t*)a6);
        after_call(0, a4, (uint64_t)1 * (uint64_t)(n5), which);
        after_call(1, a6, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 283: {
        void* a1 = (void*)(void*)room(0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_mods->needing(lt_mod, (uint64_t*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)sizeof(uint64_t) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 284: {
        void* a2 = (void*)(LumaModsInfo*)some_LumaModsInfo(0, 0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->of_mod(lt_mod, (uint64_t)any_int(), (LumaModsInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaModsInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 285: {
        void* a1 = (void*)(LumaModsStats*)some_LumaModsStats(2, 0);
        const uint32_t n2 = (uint32_t)any_count(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a3);
        status = (long long)s_luma_mods->stats(lt_mod, (LumaModsStats*)a1, n2, (uint32_t*)a3);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaModsStats)) * (uint64_t)(n2), which);
        after_call(1, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 286: {
        void* a1 = (void*)(char*)room(0);
        const uint32_t n2 = (uint32_t)any_count(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_mods->session_hash(lt_mod, (char*)a1, n2);
        after_call(0, a1, (uint64_t)1 * (uint64_t)(n2), which);
        break;
    }
    case 287: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_mods->watch_reload(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 288: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        if (s_luma_mods == 0) { status = -1000; break; }
        status = (long long)s_luma_mods->set_option(lt_mod, (const char*)a1, (const char*)a2);
        break;
    }
    case 289: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_mods == 0) { status = -1000; break; }
        status = (long long)s_luma_mods->emit(lt_mod, (const char*)a1, (const void*)a2, n3);
        break;
    }
    case 290: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_mods == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_mods->watch_topic(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 291: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(LumaModsChoice*)some_LumaModsChoice(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_mods == 0) { status = -1000; break; }
        status = (long long)s_luma_mods->set_option_choices(lt_mod, (const char*)a1, (const LumaModsChoice*)a2, n3);
        break;
    }
    case 292: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_mods_ids == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_mods_ids->get(lt_mod, (const char*)a1, (const char*)a2, (uint32_t*)a3);
        after_call(0, a3, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 293: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a3 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        if (s_luma_mods_ids == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_mods_ids->of(lt_mod, (const char*)a1, (const char*)a2, (const char*)a3, (uint32_t*)a4);
        after_call(0, a4, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 294: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_mods_install == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_mods_install->request(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        if (status >= 0 && a4 != 0) s_luma_mods_install->cancel(lt_mod, *(uint64_t*)a4);
        break;
    }
    case 295: {
        if (s_luma_mods_install == 0) { status = -1000; break; }
        status = (long long)s_luma_mods_install->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 296: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_mods_install == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_mods_install->propose_stack(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        if (status >= 0 && a4 != 0) s_luma_mods_install->cancel(lt_mod, *(uint64_t*)a4);
        break;
    }
    case 297: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_movie == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_movie->play(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaMovie*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaMovie) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaMovie(*(uint64_t*)a4);
        break;
    }
    case 298: {
        if (s_luma_movie == 0) { status = -1000; break; }
        status = (long long)s_luma_movie->stop(lt_mod, any_LumaMovie());
        break;
    }
    case 299: {
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_movie == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a3);
        status = (long long)s_luma_movie->position(lt_mod, any_LumaMovie(), (int32_t*)a2, (int32_t*)a3);
        after_call(0, a2, (uint64_t)sizeof(int32_t) * (uint64_t)(1u), which);
        after_call(1, a3, (uint64_t)sizeof(int32_t) * (uint64_t)(1u), which);
        break;
    }
    case 300: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_local->tcp_connect(lt_mod, (const char*)a1, (uint16_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 301: {
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_local->tcp_listen(lt_mod, (uint16_t)any_int(), (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 302: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_net_local->port(lt_mod, any_LumaHandle(), (uint16_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint16_t) * (uint64_t)(1u), which);
        break;
    }
    case 303: {
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_net_local == 0) { status = -1000; break; }
        status = (long long)s_luma_net_local->send(lt_mod, any_LumaHandle(), (const void*)a2, n3);
        break;
    }
    case 304: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_net_local->take(lt_mod, any_LumaHandle(), (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 305: {
        if (s_luma_net_local == 0) { status = -1000; break; }
        status = (long long)s_luma_net_local->close(lt_mod, any_LumaHandle());
        break;
    }
    case 306: {
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_local->udp_open(lt_mod, (uint16_t)any_int(), (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 307: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_local->udp_connect(lt_mod, (const char*)a1, (uint16_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 308: {
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(1);
        const uint64_t n5 = (uint64_t)any_count(1);
        if (s_luma_net_local == 0) { status = -1000; break; }
        status = (long long)s_luma_net_local->send_to(lt_mod, any_LumaHandle(), (const char*)a2, (uint16_t)any_int(), (const void*)a4, n5);
        break;
    }
    case 309: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        void* a4 = (void*)(LumaNetPeer*)some_LumaNetPeer(0, 0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_net_local->take_datagram(lt_mod, any_LumaHandle(), (void*)a2, n3, (LumaNetPeer*)a4);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(LumaNetPeer) * (uint64_t)(1u), which);
        break;
    }
    case 310: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_local->ipc_connect(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 311: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_local->ipc_listen(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 312: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_local->tls_connect(lt_mod, (const char*)a1, (uint16_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 313: {
        void* a3 = (void*)any_text();
        void* a4 = (void*)any_text();
        void* a6 = (void*)(void*)room(0);
        void* a7 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a6);
        before_call(1, a7);
        status = (long long)s_luma_net_local->tls_listen(lt_mod, (uint16_t)any_int(), (uint32_t)any_int(), (const char*)a3, (const char*)a4, (LumaEventFn)(void*)called, (void*)a6, (LumaHandle*)a7);
        after_call(0, a6, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a7, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a7 != 0) keep_LumaHandle(*(uint64_t*)a7);
        break;
    }
    case 314: {
        void* a1 = (void*)(LumaNetHttpRequest*)some_LumaNetHttpRequest(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_local->http(lt_mod, (const LumaNetHttpRequest*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 315: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_local->ws_connect(lt_mod, (const char*)a1, (const char*)a2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 316: {
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_net_local == 0) { status = -1000; break; }
        status = (long long)s_luma_net_local->ws_send(lt_mod, any_LumaHandle(), (const void*)a2, n3, (uint32_t)any_int());
        break;
    }
    case 317: {
        void* a1 = (void*)(char*)room(0);
        const uint64_t n2 = (uint64_t)any_count(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_net_local->address(lt_mod, (char*)a1, n2);
        after_call(0, a1, (uint64_t)1 * (uint64_t)(n2), which);
        break;
    }
    case 318: {
        void* a1 = (void*)(LumaNetWsRequest*)some_LumaNetWsRequest(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_local == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_local->ws_connect_with(lt_mod, (const LumaNetWsRequest*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 319: {
        void* a2 = (void*)any_text();
        if (s_luma_net_local == 0) { status = -1000; break; }
        status = (long long)s_luma_net_local->udp_join(lt_mod, any_LumaHandle(), (const char*)a2);
        break;
    }
    case 320: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_internet->tcp_connect(lt_mod, (const char*)a1, (uint16_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 321: {
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_internet->tcp_listen(lt_mod, (uint16_t)any_int(), (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 322: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_net_internet->port(lt_mod, any_LumaHandle(), (uint16_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint16_t) * (uint64_t)(1u), which);
        break;
    }
    case 323: {
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        status = (long long)s_luma_net_internet->send(lt_mod, any_LumaHandle(), (const void*)a2, n3);
        break;
    }
    case 324: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_net_internet->take(lt_mod, any_LumaHandle(), (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 325: {
        if (s_luma_net_internet == 0) { status = -1000; break; }
        status = (long long)s_luma_net_internet->close(lt_mod, any_LumaHandle());
        break;
    }
    case 326: {
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_internet->udp_open(lt_mod, (uint16_t)any_int(), (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 327: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_internet->udp_connect(lt_mod, (const char*)a1, (uint16_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 328: {
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(1);
        const uint64_t n5 = (uint64_t)any_count(1);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        status = (long long)s_luma_net_internet->send_to(lt_mod, any_LumaHandle(), (const char*)a2, (uint16_t)any_int(), (const void*)a4, n5);
        break;
    }
    case 329: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        void* a4 = (void*)(LumaNetPeer*)some_LumaNetPeer(0, 0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_net_internet->take_datagram(lt_mod, any_LumaHandle(), (void*)a2, n3, (LumaNetPeer*)a4);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(LumaNetPeer) * (uint64_t)(1u), which);
        break;
    }
    case 330: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_internet->ipc_connect(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 331: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_internet->ipc_listen(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 332: {
        void* a1 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_internet->tls_connect(lt_mod, (const char*)a1, (uint16_t)any_int(), (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 333: {
        void* a3 = (void*)any_text();
        void* a4 = (void*)any_text();
        void* a6 = (void*)(void*)room(0);
        void* a7 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a6);
        before_call(1, a7);
        status = (long long)s_luma_net_internet->tls_listen(lt_mod, (uint16_t)any_int(), (uint32_t)any_int(), (const char*)a3, (const char*)a4, (LumaEventFn)(void*)called, (void*)a6, (LumaHandle*)a7);
        after_call(0, a6, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a7, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a7 != 0) keep_LumaHandle(*(uint64_t*)a7);
        break;
    }
    case 334: {
        void* a1 = (void*)(LumaNetHttpRequest*)some_LumaNetHttpRequest(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_internet->http(lt_mod, (const LumaNetHttpRequest*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 335: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_net_internet->ws_connect(lt_mod, (const char*)a1, (const char*)a2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 336: {
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        status = (long long)s_luma_net_internet->ws_send(lt_mod, any_LumaHandle(), (const void*)a2, n3, (uint32_t)any_int());
        break;
    }
    case 337: {
        void* a1 = (void*)(LumaNetWsRequest*)some_LumaNetWsRequest(1, 0);
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_net_internet->ws_connect_with(lt_mod, (const LumaNetWsRequest*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 338: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        void* a4 = (void*)(void*)room(0);
        if (s_luma_net_internet == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_net_internet->request_host(lt_mod, (const char*)a1, (const char*)a2, (LumaEventFn)(void*)called, (void*)a4);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 339: {
        void* a1 = (void*)(LumaPlayerInit*)some_LumaPlayerInit(1, 0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_player == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_player->make(lt_mod, (const LumaPlayerInit*)a1, (LumaActor*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaActor) * (uint64_t)(1u), which);
        break;
    }
    case 340: {
        if (s_luma_player == 0) { status = -1000; break; }
        status = (long long)s_luma_player->remove(lt_mod, any_actor());
        break;
    }
    case 341: {
        if (s_luma_player == 0) { status = -1000; break; }
        status = (long long)s_luma_player->set_drawn(lt_mod, any_actor(), (uint32_t)any_int());
        break;
    }
    case 342: {
        void* a2 = (void*)(LumaPlayerInputState*)some_LumaPlayerInputState(1, 0);
        if (s_luma_player == 0) { status = -1000; break; }
        status = (long long)s_luma_player->set_input(lt_mod, any_actor(), (const LumaPlayerInputState*)a2);
        break;
    }
    case 343: {
        void* a2 = (void*)(LumaPlayerRespawn*)some_LumaPlayerRespawn(1, 0);
        if (s_luma_player == 0) { status = -1000; break; }
        status = (long long)s_luma_player->set_respawn(lt_mod, any_actor(), (const LumaPlayerRespawn*)a2);
        break;
    }
    case 344: {
        void* a2 = (void*)(LumaPlayerTuning*)some_LumaPlayerTuning(1, 0);
        if (s_luma_player == 0) { status = -1000; break; }
        status = (long long)s_luma_player->set_tuning(lt_mod, any_actor(), (const LumaPlayerTuning*)a2);
        break;
    }
    case 345: {
        if (s_luma_player == 0) { status = -1000; break; }
        status = (long long)s_luma_player->set_pvp(lt_mod, (uint32_t)any_int());
        break;
    }
    case 346: {
        void* a1 = (void*)(LumaPresenceActivity*)some_LumaPresenceActivity(1, 0);
        if (s_luma_presence == 0) { status = -1000; break; }
        status = (long long)s_luma_presence->set(lt_mod, (const LumaPresenceActivity*)a1);
        break;
    }
    case 347: {
        if (s_luma_presence == 0) { status = -1000; break; }
        status = (long long)s_luma_presence->clear(lt_mod);
        break;
    }
    case 348: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_presence == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_presence->watch(lt_mod, (LumaEventFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 349: {
        void* a1 = (void*)any_text();
        if (s_luma_presence == 0) { status = -1000; break; }
        status = (long long)s_luma_presence->reply(lt_mod, (const char*)a1, (uint32_t)any_int());
        break;
    }
    case 350: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_presence == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_presence->status(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 351: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_save == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_save->get(lt_mod, (const char*)a1, (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 352: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_save == 0) { status = -1000; break; }
        status = (long long)s_luma_save->set(lt_mod, (const char*)a1, (const void*)a2, n3);
        break;
    }
    case 353: {
        void* a1 = (void*)any_text();
        if (s_luma_save == 0) { status = -1000; break; }
        status = (long long)s_luma_save->remove(lt_mod, (const char*)a1);
        break;
    }
    case 354: {
        void* a1 = (void*)(void*)room(0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_save == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a2);
        status = (long long)s_luma_save->file(lt_mod, (uint32_t*)a1, (LumaSaveCharacter*)a2);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        after_call(1, a2, (uint64_t)sizeof(LumaSaveCharacter) * (uint64_t)(1u), which);
        break;
    }
    case 355: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_save_global == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_save_global->get(lt_mod, (const char*)a1, (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 356: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        if (s_luma_save_global == 0) { status = -1000; break; }
        status = (long long)s_luma_save_global->set(lt_mod, (const char*)a1, (const void*)a2, n3);
        break;
    }
    case 357: {
        void* a1 = (void*)any_text();
        if (s_luma_save_global == 0) { status = -1000; break; }
        status = (long long)s_luma_save_global->remove(lt_mod, (const char*)a1);
        break;
    }
    case 358: {
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_save_game == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_save_game->export_file(lt_mod, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 359: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_save_game == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_save_game->take(lt_mod, any_LumaHandle(), (void*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 360: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_save_game == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_save_game->offer(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 361: {
        if (s_luma_save_game == 0) { status = -1000; break; }
        status = (long long)s_luma_save_game->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 362: {
        if (s_luma_save_session == 0) { status = -1000; break; }
        status = (long long)s_luma_save_session->begin(lt_mod);
        break;
    }
    case 363: {
        void* a1 = (void*)(void*)room(1);
        const uint64_t n2 = (uint64_t)any_count(1);
        if (s_luma_save_session == 0) { status = -1000; break; }
        status = (long long)s_luma_save_session->seed(lt_mod, (const void*)a1, n2);
        break;
    }
    case 364: {
        void* a1 = (void*)(void*)room(0);
        const uint64_t n2 = (uint64_t)any_count(0);
        if (s_luma_save_session == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_save_session->export_save(lt_mod, (void*)a1, n2);
        after_call(0, a1, (uint64_t)1 * (uint64_t)(n2), which);
        break;
    }
    case 365: {
        if (s_luma_save_session == 0) { status = -1000; break; }
        status = (long long)s_luma_save_session->clear(lt_mod);
        break;
    }
    case 366: {
        if (s_luma_save_session == 0) { status = -1000; break; }
        status = (long long)s_luma_save_session->end(lt_mod);
        break;
    }
    case 367: {
        if (s_luma_save_session == 0) { status = -1000; break; }
        status = (long long)s_luma_save_session->state(lt_mod);
        break;
    }
    case 368: {
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_state->capture(lt_mod, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a3, (LumaState*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaState) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaState(*(uint64_t*)a4);
        break;
    }
    case 369: {
        void* a3 = (void*)(void*)room(0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_state->restore(lt_mod, any_LumaState(), (LumaEventFn)(void*)called, (void*)a3);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 370: {
        if (s_luma_state == 0) { status = -1000; break; }
        status = (long long)s_luma_state->release(lt_mod, any_LumaState());
        break;
    }
    case 371: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_state->check_capture(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 372: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_state->check_restore(lt_mod, any_LumaState(), (uint32_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 373: {
        void* a2 = (void*)(LumaStateInfo*)some_LumaStateInfo(0, 0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_state->info(lt_mod, any_LumaState(), (LumaStateInfo*)a2);
        after_call(0, a2, (uint64_t)stride(0, sizeof(LumaStateInfo)) * (uint64_t)(1u), which);
        break;
    }
    case 374: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a4);
        status = (long long)s_luma_state->export_bytes(lt_mod, any_LumaState(), (void*)a2, n3, (uint64_t*)a4);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        after_call(1, a4, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 375: {
        void* a2 = (void*)(void*)room(1);
        const uint64_t n3 = (uint64_t)any_count(1);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_state == 0) { status = -1000; break; }
        before_call(0, a4);
        status = (long long)s_luma_state->import_bytes(lt_mod, (uint32_t)any_int(), (const void*)a2, n3, (LumaState*)a4);
        after_call(0, a4, (uint64_t)sizeof(LumaState) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaState(*(uint64_t*)a4);
        break;
    }
    case 376: {
        void* a1 = (void*)(LumaSystemFacts*)some_LumaSystemFacts(0, 0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->facts(lt_mod, (LumaSystemFacts*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaSystemFacts)) * (uint64_t)(1u), which);
        break;
    }
    case 377: {
        void* a1 = (void*)(LumaSystemDisplay*)some_LumaSystemDisplay(0, 0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->display(lt_mod, (LumaSystemDisplay*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaSystemDisplay)) * (uint64_t)(1u), which);
        break;
    }
    case 378: {
        if (s_luma_system == 0) { status = -1000; break; }
        status = (long long)s_luma_system->set_live_pause(lt_mod, (uint32_t)any_int());
        break;
    }
    case 379: {
        void* a1 = (void*)(LumaSystemSettings*)some_LumaSystemSettings(0, 0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->settings(lt_mod, (LumaSystemSettings*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaSystemSettings)) * (uint64_t)(1u), which);
        break;
    }
    case 380: {
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a3);
        status = (long long)s_luma_system->watch_settings(lt_mod, (LumaEventFn)(void*)called, (void*)a2, (LumaHandle*)a3);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a3, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaHandle(*(uint64_t*)a3);
        break;
    }
    case 381: {
        void* a1 = (void*)(void*)room(0);
        const uint32_t n2 = (uint32_t)any_count(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->random_bytes(lt_mod, (uint8_t*)a1, n2);
        after_call(0, a1, (uint64_t)sizeof(uint8_t) * (uint64_t)(n2), which);
        break;
    }
    case 382: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->random(lt_mod, (uint64_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 383: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->online(lt_mod, (uint32_t*)a1);
        after_call(0, a1, (uint64_t)sizeof(uint32_t) * (uint64_t)(1u), which);
        break;
    }
    case 384: {
        void* a1 = (void*)any_text();
        if (s_luma_system == 0) { status = -1000; break; }
        status = (long long)s_luma_system->stats_add(lt_mod, (const char*)a1, (uint32_t)any_int());
        break;
    }
    case 385: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)(void*)room(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_system->stats_get(lt_mod, (const char*)a1, (uint64_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(uint64_t) * (uint64_t)(1u), which);
        break;
    }
    case 386: {
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_system->screenshot(lt_mod, (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 387: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_system->take_screenshot(lt_mod, any_LumaHandle(), (uint8_t*)a2, n3);
        after_call(0, a2, (uint64_t)sizeof(uint8_t) * (uint64_t)(n3), which);
        break;
    }
    case 388: {
        if (s_luma_system == 0) { status = -1000; break; }
        status = (long long)s_luma_system->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 389: {
        void* a1 = (void*)(char*)room(0);
        const uint64_t n2 = (uint64_t)any_count(0);
        if (s_luma_system == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_system->take_launch_payload(lt_mod, (char*)a1, n2);
        after_call(0, a1, (uint64_t)1 * (uint64_t)(n2), which);
        break;
    }
    case 390: {
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a3);
        status = (long long)s_luma_system_clipboard->get_text(lt_mod, (LumaEventFn)(void*)called, (void*)a2, (LumaHandle*)a3);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a3, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaHandle(*(uint64_t*)a3);
        break;
    }
    case 391: {
        void* a2 = (void*)(char*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_system_clipboard->take_text(lt_mod, any_LumaHandle(), (char*)a2, n3);
        after_call(0, a2, (uint64_t)1 * (uint64_t)(n3), which);
        break;
    }
    case 392: {
        void* a2 = (void*)(void*)room(0);
        void* a3 = (void*)(void*)room(0);
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        before_call(0, a2);
        before_call(1, a3);
        status = (long long)s_luma_system_clipboard->get_image(lt_mod, (LumaEventFn)(void*)called, (void*)a2, (LumaHandle*)a3);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a3, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaHandle(*(uint64_t*)a3);
        break;
    }
    case 393: {
        void* a2 = (void*)(void*)room(0);
        const uint64_t n3 = (uint64_t)any_count(0);
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_system_clipboard->take_image(lt_mod, any_LumaHandle(), (uint8_t*)a2, n3);
        after_call(0, a2, (uint64_t)sizeof(uint8_t) * (uint64_t)(n3), which);
        break;
    }
    case 394: {
        void* a1 = (void*)any_text();
        const uint64_t n2 = (uint64_t)any_count(1);
        void* a4 = (void*)(void*)room(0);
        void* a5 = (void*)(void*)room(0);
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        before_call(0, a4);
        before_call(1, a5);
        status = (long long)s_luma_system_clipboard->set_text(lt_mod, (const char*)a1, n2, (LumaEventFn)(void*)called, (void*)a4, (LumaHandle*)a5);
        after_call(0, a4, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a5, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a5 != 0) keep_LumaHandle(*(uint64_t*)a5);
        break;
    }
    case 395: {
        void* a1 = (void*)(void*)room(1);
        const uint64_t n2 = (uint64_t)any_count(1);
        void* a6 = (void*)(void*)room(0);
        void* a7 = (void*)(void*)room(0);
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        before_call(0, a6);
        before_call(1, a7);
        status = (long long)s_luma_system_clipboard->set_image(lt_mod, (const uint8_t*)a1, n2, (uint32_t)any_int(), (uint32_t)any_int(), (LumaEventFn)(void*)called, (void*)a6, (LumaHandle*)a7);
        after_call(0, a6, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a7, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a7 != 0) keep_LumaHandle(*(uint64_t*)a7);
        break;
    }
    case 396: {
        if (s_luma_system_clipboard == 0) { status = -1000; break; }
        status = (long long)s_luma_system_clipboard->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 397: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        void* a4 = (void*)(void*)room(0);
        if (s_luma_system_links == 0) { status = -1000; break; }
        before_call(0, a3);
        before_call(1, a4);
        status = (long long)s_luma_system_links->open(lt_mod, (const char*)a1, (LumaEventFn)(void*)called, (void*)a3, (LumaHandle*)a4);
        after_call(0, a3, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a4, (uint64_t)sizeof(LumaHandle) * (uint64_t)(1u), which);
        if (status >= 0 && a4 != 0) keep_LumaHandle(*(uint64_t*)a4);
        break;
    }
    case 398: {
        if (s_luma_system_links == 0) { status = -1000; break; }
        status = (long long)s_luma_system_links->cancel(lt_mod, any_LumaHandle());
        break;
    }
    case 399: {
        void* a1 = (void*)(LumaTimeNow*)some_LumaTimeNow(0, 0);
        if (s_luma_time == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_time->now(lt_mod, (LumaTimeNow*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaTimeNow)) * (uint64_t)(1u), which);
        break;
    }
    case 400: {
        if (s_luma_time == 0) { status = -1000; break; }
        status = (long long)s_luma_time->monotonic_ns(lt_mod);
        break;
    }
    case 401: {
        void* a1 = (void*)(LumaTimeWall*)some_LumaTimeWall(0, 0);
        if (s_luma_time == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_time->wall(lt_mod, (LumaTimeWall*)a1);
        after_call(0, a1, (uint64_t)stride(0, sizeof(LumaTimeWall)) * (uint64_t)(1u), which);
        break;
    }
    case 402: {
        if (s_luma_time == 0) { status = -1000; break; }
        status = (long long)s_luma_time->set_rate(lt_mod, (uint32_t)any_int());
        s_luma_time->set_rate(lt_mod, 1000);
        break;
    }
    case 403: {
        if (s_luma_time == 0) { status = -1000; break; }
        status = (long long)s_luma_time->hold(lt_mod);
        s_luma_time->release(lt_mod);
        break;
    }
    case 404: {
        if (s_luma_time == 0) { status = -1000; break; }
        status = (long long)s_luma_time->release(lt_mod);
        break;
    }
    case 405: {
        if (s_luma_time == 0) { status = -1000; break; }
        status = (long long)s_luma_time->step(lt_mod, (uint32_t)any_int());
        break;
    }
    case 406: {
        void* a5 = (void*)(void*)room(0);
        void* a6 = (void*)(void*)room(0);
        if (s_luma_time == 0) { status = -1000; break; }
        before_call(0, a5);
        before_call(1, a6);
        status = (long long)s_luma_time->timer(lt_mod, (LumaTimeClock)any_small(), (uint64_t)any_int(), (uint64_t)any_int(), (LumaEventFn)(void*)called, (void*)a5, (LumaTimeTimer*)a6);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        after_call(1, a6, (uint64_t)sizeof(LumaTimeTimer) * (uint64_t)(1u), which);
        if (status >= 0 && a6 != 0) keep_LumaTimeTimer(*(uint64_t*)a6);
        break;
    }
    case 407: {
        if (s_luma_time == 0) { status = -1000; break; }
        status = (long long)s_luma_time->cancel(lt_mod, any_LumaTimeTimer());
        break;
    }
    case 408: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_time == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_time->on_frame(lt_mod, (LumaTimeFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        s_luma_time->on_frame(lt_mod, frame, 0);
        break;
    }
    case 409: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_time == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_time->on_step(lt_mod, (LumaTimeFn)(void*)called, (void*)a2);
        after_call(0, a2, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 410: {
        void* a1 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_ui->open(lt_mod, (const char*)a1, (LumaUiLayer)any_small(), (LumaUiScreen*)a3);
        after_call(0, a3, (uint64_t)sizeof(LumaUiScreen) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaUiScreen(*(uint64_t*)a3);
        break;
    }
    case 411: {
        void* a2 = (void*)any_text();
        void* a3 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a3);
        status = (long long)s_luma_ui->pane(lt_mod, any_LumaUiScreen(), (const char*)a2, (LumaUiPane*)a3);
        after_call(0, a3, (uint64_t)sizeof(LumaUiPane) * (uint64_t)(1u), which);
        if (status >= 0 && a3 != 0) keep_LumaUiPane(*(uint64_t*)a3);
        break;
    }
    case 412: {
        void* a2 = (void*)any_text();
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_text(lt_mod, any_LumaUiPane(), (const char*)a2);
        break;
    }
    case 413: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_visible(lt_mod, any_LumaUiPane(), (rnd(2) != 0));
        break;
    }
    case 414: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->show(lt_mod, any_LumaUiScreen(), (rnd(2) != 0));
        break;
    }
    case 415: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->close(lt_mod, any_LumaUiScreen());
        break;
    }
    case 416: {
        void* a2 = (void*)any_text();
        void* a5 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a5);
        status = (long long)s_luma_ui->play(lt_mod, any_LumaUiScreen(), (const char*)a2, (rnd(2) != 0), (LumaEventFn)(void*)called, (void*)a5);
        after_call(0, a5, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 417: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->stop(lt_mod, any_LumaUiScreen());
        break;
    }
    case 418: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_ui->alive(lt_mod, any_LumaUiScreen(), (bool*)a2);
        after_call(0, a2, (uint64_t)sizeof(bool) * (uint64_t)(1u), which);
        break;
    }
    case 419: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_scale(lt_mod, any_LumaUiPane(), any_float(), any_float());
        break;
    }
    case 420: {
        void* a2 = (void*)(LumaUiMenuRow*)some_LumaUiMenuRow(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->menu_rows(lt_mod, any_LumaUiScreen(), (const LumaUiMenuRow*)a2, n3);
        break;
    }
    case 421: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_ui->menu_chosen(lt_mod, any_LumaUiScreen(), (int32_t*)a2);
        after_call(0, a2, (uint64_t)sizeof(int32_t) * (uint64_t)(1u), which);
        break;
    }
    case 422: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_position(lt_mod, any_LumaUiPane(), any_float(), any_float());
        break;
    }
    case 423: {
        void* a1 = (void*)(LumaUiMenuRow*)some_LumaUiMenuRow(1, 0);
        const uint32_t n2 = (uint32_t)any_count(1);
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->share_rows(lt_mod, (const LumaUiMenuRow*)a1, n2);
        break;
    }
    case 424: {
        void* a1 = (void*)(void*)room(0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a1);
        before_call(1, a2);
        status = (long long)s_luma_ui->shared_focus(lt_mod, (LumaUiPane*)a1, (LumaUiPane*)a2);
        after_call(0, a1, (uint64_t)sizeof(LumaUiPane) * (uint64_t)(1u), which);
        after_call(1, a2, (uint64_t)sizeof(LumaUiPane) * (uint64_t)(1u), which);
        if (status >= 0 && a1 != 0) keep_LumaUiPane(*(uint64_t*)a1);
        if (status >= 0 && a2 != 0) keep_LumaUiPane(*(uint64_t*)a2);
        break;
    }
    case 425: {
        void* a3 = (void*)any_text();
        void* a6 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a6);
        status = (long long)s_luma_ui->play_pane(lt_mod, any_LumaUiScreen(), any_LumaUiPane(), (const char*)a3, (rnd(2) != 0), (LumaEventFn)(void*)called, (void*)a6);
        after_call(0, a6, (uint64_t)sizeof(void*) * (uint64_t)(1u), which);
        break;
    }
    case 426: {
        void* a2 = (void*)(void*)room(0);
        if (s_luma_ui == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_ui->panel_open(lt_mod, (LumaUiCorner)any_small(), (LumaUiPanel*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaUiPanel) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaUiPanel(*(uint64_t*)a2);
        break;
    }
    case 427: {
        void* a2 = (void*)(LumaUiPanelRow*)some_LumaUiPanelRow(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->panel_rows(lt_mod, any_LumaUiPanel(), (const LumaUiPanelRow*)a2, n3);
        break;
    }
    case 428: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->panel_visible(lt_mod, any_LumaUiPanel(), (rnd(2) != 0));
        break;
    }
    case 429: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->panel_close(lt_mod, any_LumaUiPanel());
        break;
    }
    case 430: {
        void* a1 = (void*)any_text();
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_title_badge(lt_mod, (const char*)a1, (uint32_t)next());
        break;
    }
    case 431: {
        void* a1 = (void*)any_text();
        void* a2 = (void*)any_text();
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->toast(lt_mod, (const char*)a1, (const char*)a2, any_LumaDrawTexture(), any_float());
        break;
    }
    case 432: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_vanilla_hud_visible(lt_mod, (LumaUiHudPart)any_small(), (rnd(2) != 0));
        break;
    }
    case 433: {
        if (s_luma_ui == 0) { status = -1000; break; }
        status = (long long)s_luma_ui->set_pane_texture(lt_mod, any_LumaUiPane(), any_LumaDrawTexture());
        break;
    }
    case 434: {
        void* a1 = (void*)(LumaViewportRect*)some_LumaViewportRect(1, 0);
        void* a2 = (void*)(void*)room(0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_viewport->add(lt_mod, (const LumaViewportRect*)a1, (LumaViewportRegion*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaViewportRegion) * (uint64_t)(1u), which);
        if (status >= 0 && a2 != 0) keep_LumaViewportRegion(*(uint64_t*)a2);
        break;
    }
    case 435: {
        void* a2 = (void*)(LumaViewportRect*)some_LumaViewportRect(1, 0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_rect(lt_mod, any_LumaViewportRegion(), (const LumaViewportRect*)a2);
        break;
    }
    case 436: {
        void* a2 = (void*)(LumaDrawViewEye*)some_LumaDrawViewEye(1, 0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_eye(lt_mod, any_LumaViewportRegion(), (const LumaDrawViewEye*)a2);
        break;
    }
    case 437: {
        void* a2 = (void*)(LumaDrawViewCamera*)some_LumaDrawViewCamera(1, 0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_rig(lt_mod, any_LumaViewportRegion(), (const LumaDrawViewCamera*)a2);
        break;
    }
    case 438: {
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->game_camera(lt_mod, any_LumaViewportRegion());
        break;
    }
    case 439: {
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_hud(lt_mod, any_LumaViewportRegion(), (int32_t)any_int());
        break;
    }
    case 440: {
        void* a2 = (void*)(LumaViewportArea*)some_LumaViewportArea(0, 0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_viewport->area(lt_mod, any_LumaViewportRegion(), (LumaViewportArea*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaViewportArea) * (uint64_t)(1u), which);
        break;
    }
    case 441: {
        void* a1 = (void*)(void*)room(0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_viewport->current(lt_mod, (LumaViewportRegion*)a1);
        after_call(0, a1, (uint64_t)sizeof(LumaViewportRegion) * (uint64_t)(1u), which);
        if (status >= 0 && a1 != 0) keep_LumaViewportRegion(*(uint64_t*)a1);
        break;
    }
    case 442: {
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->remove(lt_mod, any_LumaViewportRegion());
        break;
    }
    case 443: {
        void* a2 = (void*)(LumaDrawVec2*)some_LumaDrawVec2(1, 0);
        const uint32_t n3 = (uint32_t)any_count(1);
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_clip_polygon(lt_mod, any_LumaViewportRegion(), (const LumaDrawVec2*)a2, n3, any_float());
        break;
    }
    case 444: {
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_clip_rounded(lt_mod, any_LumaViewportRegion(), any_float(), any_float());
        break;
    }
    case 445: {
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_clip_mask(lt_mod, any_LumaViewportRegion(), any_LumaDrawTexture());
        break;
    }
    case 446: {
        void* a2 = (void*)(LumaViewportStyle*)some_LumaViewportStyle(1, 0);
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_style(lt_mod, any_LumaViewportRegion(), (const LumaViewportStyle*)a2);
        break;
    }
    case 447: {
        if (s_luma_viewport == 0) { status = -1000; break; }
        status = (long long)s_luma_viewport->set_lens_shift(lt_mod, any_LumaViewportRegion(), any_float(), any_float());
        break;
    }
    case 448: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->available(lt_mod);
        break;
    }
    case 449: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->start(lt_mod);
        break;
    }
    case 450: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->stop(lt_mod);
        break;
    }
    case 451: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->running(lt_mod);
        break;
    }
    case 452: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->recenter(lt_mod);
        break;
    }
    case 453: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->set_world_scale(lt_mod, any_float());
        break;
    }
    case 454: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->set_vignette(lt_mod, any_float());
        break;
    }
    case 455: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->set_hud(lt_mod, any_float(), any_float(), any_float(), (uint32_t)any_int(), any_float());
        break;
    }
    case 456: {
        void* a1 = (void*)(LumaXrPose*)some_LumaXrPose(0, 0);
        if (s_luma_xr == 0) { status = -1000; break; }
        before_call(0, a1);
        status = (long long)s_luma_xr->head(lt_mod, (LumaXrPose*)a1);
        after_call(0, a1, (uint64_t)sizeof(LumaXrPose) * (uint64_t)(1u), which);
        break;
    }
    case 457: {
        void* a2 = (void*)(LumaXrHand*)some_LumaXrHand(0, 0);
        if (s_luma_xr == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_xr->hand(lt_mod, (uint32_t)any_int(), (LumaXrHand*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaXrHand) * (uint64_t)(1u), which);
        break;
    }
    case 458: {
        void* a2 = (void*)(LumaXrEye*)some_LumaXrEye(0, 0);
        if (s_luma_xr == 0) { status = -1000; break; }
        before_call(0, a2);
        status = (long long)s_luma_xr->eye(lt_mod, (uint32_t)any_int(), (LumaXrEye*)a2);
        after_call(0, a2, (uint64_t)sizeof(LumaXrEye) * (uint64_t)(1u), which);
        break;
    }
    case 459: {
        if (s_luma_xr == 0) { status = -1000; break; }
        status = (long long)s_luma_xr->haptic(lt_mod, (uint32_t)any_int(), any_float(), any_float());
        break;
    }
    default: break;
    }
    note(which, status);
}
#define CALLS 460u
static const char* const label[CALLS] = {"achievements.add", "achievements.unlock", "achievements.unlocked", "achievements.unlocked_date", "achievements.count", "achievements.at", "achievements.hold_vanilla", "anim.play", "anim.play_on_model", "anim.stop", "anim.frame", "anim.set_rate", "anim.set_frame", "assets.find", "assets.bytes", "assets.entry", "assets.provide", "assets.withdraw", "assets.cook", "audio.play", "audio.voice_set", "audio.voice_stop", "audio.bus_volume", "audio.stream_open", "audio.stream_push", "audio.stream_close", "audio.music", "audio.music_restore", "audio.tap_open", "audio.tap_close", "audio.play_at", "audio.voice_place", "audio.game_play", "audio.game_place", "audio.game_stop", "audio.stream_channels", "audio.stream_place", "audio.stream_set", "audio.replace_sound", "audio.music_layer", "audio.microphone.open", "audio.microphone.close", "audio.microphone.devices", "audio.microphone.open_device", "capture.camera.open", "capture.camera.close", "content.fx.start", "content.fx.start_on_model", "content.fx.stop", "content.fx.tint", "content.model.attach", "content.model.detach", "content.model.show", "content.model.player_parts", "content.model.set_param", "content.model.set_place", "content.model.set_material_visible", "content.model.set_texture", "content.model.joint_pose", "content.model.share", "content.model.set_joint_pose", "display.count", "display.info", "display.watch", "display.open", "display.close", "display.state", "display.set_title", "display.set_size", "display.set_flags", "display.set_resolution_scale", "display.set_clear", "display.set_update", "display.invalidate", "display.present_now", "display.game_camera", "display.set_eye", "display.set_rig", "display.set_camera", "display.no_camera", "display.set_lens_shift", "display.set_game_hud", "display.draw_at", "display.set_texture", "display.attach_ui", "display.detach_ui", "display.touches", "display.mouse", "display.pen", "draw.at", "draw.screen", "draw.rect", "draw.rect_outline", "draw.line", "draw.tri", "draw.image", "draw.text", "draw.text_measure", "draw.clip_push", "draw.clip_pop", "draw.transform_push", "draw.transform_pop", "draw.font", "draw.texture", "draw.texture_from_pixels", "draw.texture_update", "draw.texture_size", "draw.texture_free", "draw.line3", "draw.tri3", "draw.mesh", "draw.billboard", "draw.set_life_icon", "draw.clear_life_icon", "draw.world_to_screen", "draw.screen_to_ray", "draw.inst.of", "draw.inst.set_colour", "draw.inst.set_material_param", "draw.inst.set_texture", "draw.inst.set_visible", "draw.inst.set_scale", "draw.inst.release", "draw.light.add", "draw.light.move", "draw.light.set", "draw.light.remove", "draw.light.set_sun", "draw.light.set_fog", "draw.native.at", "draw.native.backend", "draw.native.trace", "draw.native.trace_place", "draw.native.trace_end", "draw.post.program", "draw.post.set", "draw.post.params", "draw.post.program_free", "draw.post.set_pass", "draw.post.params_pass", "draw.post.set_texture", "draw.view.create", "draw.view.camera", "draw.view.follow", "draw.view.texture", "draw.view.set_on", "draw.view.release", "draw.view.rig", "draw.view.eye_of", "draw.view.main_eye", "draw.view.main_rig", "draw.view.main_cut", "draw.view.stage", "events.watch", "events.watch_kinds", "fs.read", "fs.read_package", "fs.take_read", "fs.write", "fs.remove", "fs.move", "fs.list", "fs.list_package", "fs.take_list", "fs.cancel", "fs.exchange.read", "fs.exchange.take_read", "fs.exchange.write", "fs.exchange.remove", "fs.exchange.move", "fs.exchange.list", "fs.exchange.take_list", "fs.exchange.cancel", "game.add_galaxy", "game.set_event_flag", "game.set_object_change", "game.set_comet_schedule", "game.set_comet_time_limit", "game.set_player_constant", "game.player_constant", "game.add_text_replacement", "game.remove_text_replacement", "game.set_player_name_replacement", "game.change_object", "game.object_change", "game.change_event_flag", "game.event_flag", "game.change_comet_schedule", "game.comet_schedule", "game.progress", "game.power_star", "game.set_power_star", "game.set_grand_star", "game.set_green_star", "game.set_open_domes", "game.story_flag", "game.set_story_flag", "game.set_luigi_unlocked", "game.warp", "game.seed_random", "game.random_state", "game.add_collider", "game.move_collider", "game.remove_collider", "input.action", "input.read", "input.game", "input.game_raw", "input.device", "input.watch_device", "input.text_request", "input.text_peek", "input.text_cancel", "input.rumble", "input.pointer_source", "input.user_action", "input.look_mode", "input.look", "input.mouse_wheel", "input.mouse_state", "input.capture_game_input", "input.seats", "input.set_light", "input.light_off", "input.rumble_ex", "input.motion", "input.touch", "input.controller_info", "input.key_state", "input.inject.begin", "input.inject.set", "input.inject.end", "input.dev.list", "input.dev.open", "input.dev.write", "input.dev.close", "inspect.stage_list", "inspect.stage_current", "inspect.stage_reload", "inspect.grand_stars", "inspect.set_grand_stars", "inspect.scene_actors", "inspect.pick_actor", "inspect.collision_near", "inspect.gravity_fields", "inspect.areas", "inspect.hit_sensors", "inspect.rail", "inspect.rail_points", "inspect.rail_position", "inspect.switch_on", "inspect.switches", "inspect.actor_from_handle", "inspect.actor", "mii.count", "mii.at", "mii.find", "mii.attach_head", "mii.set_expression", "mii.set_face_override", "mii.set_auto_blink", "mii.show", "mii.set_place", "mii.set_scale", "mii.detach_head", "mii.icon", "mii.icon_of", "mii.watch", "mii.export_bytes", "mii.attach_head_bytes", "mii.icon_bytes", "mii.set_part_visible", "mii.set_part_look", "mii.set_opacity", "mii.active_save_mii", "mods.count", "mods.at", "mods.find", "mods.option", "mods.watch_options", "mods.watch_mods", "mods.kit_names", "mods.kit_read", "mods.needing", "mods.of_mod", "mods.stats", "mods.session_hash", "mods.watch_reload", "mods.set_option", "mods.emit", "mods.watch_topic", "mods.set_option_choices", "mods.ids.get", "mods.ids.of", "mods.install.request", "mods.install.cancel", "mods.install.propose_stack", "movie.play", "movie.stop", "movie.position", "net.local.tcp_connect", "net.local.tcp_listen", "net.local.port", "net.local.send", "net.local.take", "net.local.close", "net.local.udp_open", "net.local.udp_connect", "net.local.send_to", "net.local.take_datagram", "net.local.ipc_connect", "net.local.ipc_listen", "net.local.tls_connect", "net.local.tls_listen", "net.local.http", "net.local.ws_connect", "net.local.ws_send", "net.local.address", "net.local.ws_connect_with", "net.local.udp_join", "net.internet.tcp_connect", "net.internet.tcp_listen", "net.internet.port", "net.internet.send", "net.internet.take", "net.internet.close", "net.internet.udp_open", "net.internet.udp_connect", "net.internet.send_to", "net.internet.take_datagram", "net.internet.ipc_connect", "net.internet.ipc_listen", "net.internet.tls_connect", "net.internet.tls_listen", "net.internet.http", "net.internet.ws_connect", "net.internet.ws_send", "net.internet.ws_connect_with", "net.internet.request_host", "player.make", "player.remove", "player.set_drawn", "player.set_input", "player.set_respawn", "player.set_tuning", "player.set_pvp", "presence.set", "presence.clear", "presence.watch", "presence.reply", "presence.status", "save.get", "save.set", "save.remove", "save.file", "save.global.get", "save.global.set", "save.global.remove", "save.game.export_file", "save.game.take", "save.game.offer", "save.game.cancel", "save.session.begin", "save.session.seed", "save.session.export_save", "save.session.clear", "save.session.end", "save.session.state", "state.capture", "state.restore", "state.release", "state.check_capture", "state.check_restore", "state.info", "state.export_bytes", "state.import_bytes", "system.facts", "system.display", "system.set_live_pause", "system.settings", "system.watch_settings", "system.random_bytes", "system.random", "system.online", "system.stats_add", "system.stats_get", "system.screenshot", "system.take_screenshot", "system.cancel", "system.take_launch_payload", "system.clipboard.get_text", "system.clipboard.take_text", "system.clipboard.get_image", "system.clipboard.take_image", "system.clipboard.set_text", "system.clipboard.set_image", "system.clipboard.cancel", "system.links.open", "system.links.cancel", "time.now", "time.monotonic_ns", "time.wall", "time.set_rate", "time.hold", "time.release", "time.step", "time.timer", "time.cancel", "time.on_frame", "time.on_step", "ui.open", "ui.pane", "ui.set_text", "ui.set_visible", "ui.show", "ui.close", "ui.play", "ui.stop", "ui.alive", "ui.set_scale", "ui.menu_rows", "ui.menu_chosen", "ui.set_position", "ui.share_rows", "ui.shared_focus", "ui.play_pane", "ui.panel_open", "ui.panel_rows", "ui.panel_visible", "ui.panel_close", "ui.set_title_badge", "ui.toast", "ui.set_vanilla_hud_visible", "ui.set_pane_texture", "viewport.add", "viewport.set_rect", "viewport.set_eye", "viewport.set_rig", "viewport.game_camera", "viewport.set_hud", "viewport.area", "viewport.current", "viewport.remove", "viewport.set_clip_polygon", "viewport.set_clip_rounded", "viewport.set_clip_mask", "viewport.set_style", "viewport.set_lens_shift", "xr.available", "xr.start", "xr.stop", "xr.running", "xr.recenter", "xr.set_world_scale", "xr.set_vignette", "xr.set_hud", "xr.head", "xr.hand", "xr.eye", "xr.haptic"};
static const unsigned char owner[CALLS] = {1, 1, 1, 1, 1, 1, 1, 2, 2, 2, 2, 2, 2, 3, 3, 3, 3, 3, 3, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 4, 5, 5, 5, 5, 6, 6, 7, 7, 7, 7, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 8, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 10, 11, 11, 11, 11, 11, 11, 11, 12, 12, 12, 12, 12, 12, 13, 13, 13, 13, 13, 14, 14, 14, 14, 14, 14, 14, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 15, 16, 16, 17, 17, 17, 17, 17, 17, 17, 17, 17, 17, 18, 18, 18, 18, 18, 18, 18, 18, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 19, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 20, 21, 21, 21, 22, 22, 22, 22, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 23, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 24, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 25, 26, 26, 27, 27, 27, 28, 28, 28, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 29, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 30, 31, 31, 31, 31, 31, 31, 31, 32, 32, 32, 32, 32, 33, 33, 33, 33, 34, 34, 34, 35, 35, 35, 35, 36, 36, 36, 36, 36, 36, 37, 37, 37, 37, 37, 37, 37, 37, 38, 38, 38, 38, 38, 38, 38, 38, 38, 38, 38, 38, 38, 38, 39, 39, 39, 39, 39, 39, 39, 40, 40, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 41, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 42, 43, 43, 43, 43, 43, 43, 43, 43, 43, 43, 43, 43, 43, 43, 44, 44, 44, 44, 44, 44, 44, 44, 44, 44, 44, 44}; /* its service: 1 achievements, 2 anim, 3 assets, 4 audio, 5 audio.microphone, 6 capture.camera, 7 content.fx, 8 content.model, 9 display, 10 draw, 11 draw.inst, 12 draw.light, 13 draw.native, 14 draw.post, 15 draw.view, 16 events, 17 fs, 18 fs.exchange, 19 game, 20 input, 21 input.inject, 22 input.dev, 23 inspect, 24 mii, 25 mods, 26 mods.ids, 27 mods.install, 28 movie, 29 net.local, 30 net.internet, 31 player, 32 presence, 33 save, 34 save.global, 35 save.game, 36 save.session, 37 state, 38 system, 39 system.clipboard, 40 system.links, 41 time, 42 ui, 43 viewport, 44 xr */
static const unsigned big[] = {198u, 238u};
static const unsigned asks[] = {294u, 296u};
static const unsigned drawing[] = {89u, 90u, 91u, 92u, 93u, 94u, 95u, 96u, 97u, 98u, 99u, 100u, 101u, 102u, 103u, 104u, 105u, 106u, 107u, 108u, 109u, 110u, 111u, 112u, 113u, 114u, 115u, 116u, 117u, 118u, 119u, 120u, 121u, 122u, 123u, 124u, 125u, 126u, 127u, 128u, 129u, 130u, 131u, 132u, 133u, 134u, 135u, 136u, 137u, 138u, 139u, 140u, 141u, 142u, 143u, 144u, 145u, 146u, 147u, 148u, 149u, 150u, 151u, 152u};

#define CALLS_A_FRAME 8u
#define FRAMES 6000u
static uint32_t made[CALLS], good[CALLS], refused[CALLS];
static const char* label_of(unsigned which) { return label[which]; }
static uint64_t calls, frames;
static void note(unsigned which, long long status) {
    if (status == -1000) return;
    made[which]++;
    calls++;
    if (status >= 0) good[which]++;
    else refused[which]++;
}
static void say(unsigned which) {
    char line[128];
    char* at = lt_put(line, "call ");
    at = lt_num(at, (long long)calls);
    *at++ = ' ';
    at = lt_put(at, label[which]);
    *at = 0;
    lt_core->log(lt_mod, line);
}
static unsigned only; /* 0: every service; else the one of this number (owner) */
static unsigned last(void) { return only == 0 ? FRAMES : FRAMES / 4u; } /* one service alone: a quarter calls each of its functions often */
static int skipped(unsigned which) {
    if (only != 0 && owner[which] != only) return 1;
    for (unsigned i = 0; i < sizeof(big) / sizeof(big[0]); i++) if (big[i] == which) return 1;
    for (unsigned i = 0; i < sizeof(asks) / sizeof(asks[0]); i++) if (asks[i] == which) return 1;
    return 0;
}
static unsigned turn;
static int inside, begun;
static void draw_some(void) {
    if (inside || !begun || frames >= last()) return;
    inside = 1;
    for (unsigned i = 0; i < 4; i++) {
        const unsigned which = drawing[rnd(sizeof(drawing) / sizeof(drawing[0]))];
        if (skipped(which)) continue;
        say(which);
        one_call(which);
    }
    inside = 0;
}
/* The test's step MR::getRandom(0, 8000 + n) begins the calls, with n for their seed: the same n, the same calls. n from
   1000: the services' number (owner) is n / 1000 and nothing else is called, to find the one that does something. */
static int32_t begin(LumaCall* call, void* user) {
    (void)user;
    const int32_t n = LUMA_ARG(call, 2, int32_t) - 8000;
    if (n < 0 || n > 255999) return 0;
    only = (unsigned)n / 1000u;
    state = 0x9E3779B97F4A7C15ull * (uint64_t)(n + 1);
    begun = 1;
    LUMA_RESULT(call, int32_t) = 1;
    return 0;
}
static void frame(void* user, const LumaTimeNow* now) {
    (void)user;
    if (!begun || now->state == LUMA_TIME_BOOT || now->state == LUMA_TIME_LOADING || frames >= last()) return;
    frames++;
    if (frames % 60u == 1u) {
        LumaInspectActor* all = (LumaInspectActor*)rooms[0];
        uint32_t count = 0;
        const unsigned most = (unsigned)(sizeof(rooms) / sizeof(LumaInspectActor)) < 4096u ? (unsigned)(sizeof(rooms) / sizeof(LumaInspectActor)) : 4096u;
        for (unsigned i = 0; i < most; i++) all[i].size = sizeof(LumaInspectActor);
        actorCount = 0;
        if (s_luma_inspect != 0 && s_luma_inspect->scene_actors(lt_mod, all, most, &count) == LUMA_OK) {
            if (count > most) count = most;
            for (unsigned i = 0; i < 64 && count != 0; i++) if (s_luma_inspect->actor_from_handle(lt_mod, all[rnd(count)].handle, &actors[actorCount]) == LUMA_OK) actorCount++;
        }
        roomed = 0;
    }
    if (frames % 120u == 1u && s_luma_draw != 0) s_luma_draw->at(lt_mod, (LumaDrawPoint)(frames / 120u % 6u), drawn, 0);
    inside = 1;
    for (unsigned i = 0; i < CALLS_A_FRAME; i++) {
        for (unsigned n = 0; only != 0 && n < CALLS && skipped(turn % CALLS); n++) turn++;
        const unsigned which = turn++ % CALLS;
        if (skipped(which)) continue;
        say(which);
        one_call(which);
    }
    if (frames % 900u == 899u) {
        const unsigned which = big[rnd(sizeof(big) / sizeof(big[0]))];
        say(which);
        one_call(which);
    }
    if (frames == last() && (only == 0 || only == owner[asks[0]])) {
        for (unsigned i = 0; i < 64u; i++) {
            const unsigned which = asks[i % (sizeof(asks) / sizeof(asks[0]))];
            say(which);
            one_call(which);
        }
    }
    inside = 0;
    if (frames == last()) {
        unsigned functions = 0, answered = 0;
        for (unsigned i = 0; i < CALLS; i++) {
            functions += made[i] != 0;
            answered += good[i] != 0;
            if (made[i] != 0 && good[i] == 0) {
                char line[160];
                char* at = lt_put(line, "never good: ");
                at = lt_put(at, label[i]);
                *at = 0;
                lt_core->log(lt_mod, line);
            }
        }
        lt_fact("calls", (long long)calls);
        lt_fact("functions", functions);
        lt_fact("answered", answered);
        lt_fact("heard", (long long)heard);
        lt_fact("past", (long long)past);
        lt_fact("done", 1);
    }
}

static const LumaImport imports[] = {
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_ACHIEVEMENTS_NAME, "1.0", &s_luma_achievements, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_ANIM_NAME, "1.0", &s_luma_anim, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_ASSETS_NAME, "1.0", &s_luma_assets, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_AUDIO_NAME, "1.0", &s_luma_audio, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_AUDIO_MICROPHONE_NAME, "1.0", &s_luma_audio_microphone, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_CAPTURE_CAMERA_NAME, "1.0", &s_luma_capture_camera, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_CONTENT_FX_NAME, "1.0", &s_luma_content_fx, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_CONTENT_MODEL_NAME, "1.0", &s_luma_content_model, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DISPLAY_NAME, "1.0", &s_luma_display, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_NAME, "1.0", &s_luma_draw, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_INST_NAME, "1.0", &s_luma_draw_inst, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_LIGHT_NAME, "1.0", &s_luma_draw_light, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_NATIVE_NAME, "1.0", &s_luma_draw_native, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_POST_NAME, "1.0", &s_luma_draw_post, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_DRAW_VIEW_NAME, "1.0", &s_luma_draw_view, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_EVENTS_NAME, "1.0", &s_luma_events, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_FS_NAME, "1.0", &s_luma_fs, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_FS_EXCHANGE_NAME, "1.0", &s_luma_fs_exchange, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_GAME_NAME, "1.0", &s_luma_game, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_INPUT_NAME, "1.0", &s_luma_input, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_INPUT_INJECT_NAME, "1.0", &s_luma_input_inject, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_INPUT_DEV_NAME, "1.0", &s_luma_input_dev, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_INSPECT_NAME, "1.0", &s_luma_inspect, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_MII_NAME, "1.0", &s_luma_mii, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_MODS_NAME, "1.0", &s_luma_mods, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_MODS_IDS_NAME, "1.0", &s_luma_mods_ids, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_MODS_INSTALL_NAME, "1.0", &s_luma_mods_install, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_MOVIE_NAME, "1.0", &s_luma_movie, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_NET_LOCAL_NAME, "1.0", &s_luma_net_local, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_NET_INTERNET_NAME, "1.0", &s_luma_net_internet, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_PLAYER_NAME, "1.0", &s_luma_player, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_PRESENCE_NAME, "1.0", &s_luma_presence, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SAVE_NAME, "1.0", &s_luma_save, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SAVE_GLOBAL_NAME, "1.0", &s_luma_save_global, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SAVE_GAME_NAME, "1.0", &s_luma_save_game, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SAVE_SESSION_NAME, "1.0", &s_luma_save_session, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_STATE_NAME, "1.0", &s_luma_state, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SYSTEM_NAME, "1.0", &s_luma_system, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SYSTEM_CLIPBOARD_NAME, "1.0", &s_luma_system_clipboard, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_SYSTEM_LINKS_NAME, "1.0", &s_luma_system_links, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_TIME_NAME, "1.0", &s_luma_time, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_UI_NAME, "1.0", &s_luma_ui, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_VIEWPORT_NAME, "1.0", &s_luma_viewport, 0, 0, 0},
    {LUMA_IMPORT_SERVICE, LUMA_OPTIONAL, LUMA_XR_NAME, "1.0", &s_luma_xr, 0, 0, 0},
    LUMA_HOOK_ON("MR::getRandom", "s32(s32, s32)", LUMA_AFTER, begin),
};

LT_START({
    for (unsigned i = 0; i + 1u < sizeof(longest); i++) longest[i] = (char)('a' + i % 26u);
    if (s_luma_time != 0) s_luma_time->on_frame(lt_mod, frame, 0);
})
static void stop(void) {}

LUMA_MOD(imports, start, stop);

