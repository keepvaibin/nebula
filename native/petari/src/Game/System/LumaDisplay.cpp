#include "Game/System/LumaDisplay.hpp"

#include "Game/Camera/CameraContext.hpp"
#include "Game/LiveActor/LiveActor.hpp"
#include "Game/LiveActor/MirrorCamera.hpp"
#include "Game/Player/MarioAccess.hpp"
#include "Game/Render/FrameList.hpp"
#include "Game/Render/GameTexture.hpp"
#include "Game/Render/MaterialSources.hpp"
#include "Game/Render/Model.hpp"
#include "Game/Render/TypedDraw.hpp"
#include "Game/Scene/GameScene.hpp"
#include "Game/Scene/SceneFunction.hpp"
#include "Game/Scene/SceneObjHolder.hpp"
#include "Game/Screen/LensFlare.hpp"
#include "Game/System/DisplayShape.hpp"
#include "Game/System/GameSystem.hpp"
#include "Game/System/GameSystemSceneController.hpp"
#include "Game/System/LumaDraw.hpp"
#include "Game/System/LumaDrawView.hpp"
#include "Game/System/LumaGrowTable.hpp"
#include "Game/System/LumaModLog.hpp"
#include "Game/System/LumaUi.hpp"
#include "Game/System/LumaXr.hpp"
#include "Game/System/NebulaFrameClock.hpp"
#include "Game/System/NebulaHost.hpp"
#include "Game/System/ViewShape.hpp"
#include "Game/Util/CameraUtil.hpp"
#include "Game/Util/DirectDraw.hpp"
#include "Game/Util/DrawUtil.hpp"
#include "Game/Util/LiveActorUtil.hpp"
#include "Game/Util/MtxUtil.hpp"
#include "Game/Util/SceneUtil.hpp"
#include "Game/Util/ScreenUtil.hpp"
#include "Game/Util/SingletonHolder.hpp"

#include <luma_modlog.h>
#include <math.h>
#include <nebula_format.h>
#include <nebula_game_api.h>
#include <string.h>

// The display service (luma_display.h). Game thread throughout.
//
// The host owns the windows, the second screens and their pointers (galaxy/render/display_outputs.h); this keeps what a
// mod set on each display, gives the host's events to the mod and writes each display's picture as a frame list of its
// own after the step's (Frame::displayBegin). While one is written, MR::getDisplay() is that display's shape and the
// scene's camera context holds its camera, so the game's own code lays out and draws for it; everything is put back
// before the list ends. A display's slot is its output's number.
//
// No cost before a mod's first call: frame() and draw() are one load each.

namespace luma {
    namespace display {
        namespace {
            enum CameraKind : u32 { Camera_None, Camera_Game, Camera_Eye, Camera_Rig, Camera_Given };

            const u32 cInvalidateSteps = 6;  // 100 ms of steps
            const u32 cEventsAStep = 1024;   // a pointer that never stops moving does not hold the step

            struct Display {
                LumaHandle handle;  // 0: free
                const LumaMod* mod;
                NebulaOutputDesc desc;
                NebulaOutputState state;  // as the host last said
                LumaEventFn fn;
                void* user;
                LumaDisplayDrawFn drawFn[2];
                void* drawUser[2];

                u32 camera;  // CameraKind
                LumaDrawViewEye eye;
                LumaDrawViewCamera rig;
                bool onPlayer;  // the rig's actor was the player: after a new scene makes him again, it is him still
                Mtx given;      // set_camera's view
                f32 fovY;
                f32 nearZ;
                f32 shiftX, shiftY;

                u32 hud;      // LumaDisplayHud
                u64 hudOrder;  // when it was last given HERE

                LumaDrawTexture texture;
                const GameTexture* shown;  // held while it is the texture
                u32 fit;

                u32 update;
                f32 scale;
                LumaColor clear;
                bool dirty;     // new size or surface
                bool invalid;   // invalidate asked
                bool present;   // present_now asked
                u32 lastDraw;   // NebulaFrameClock::count of the last picture

                LumaDisplayTouch fingers[LUMA_DISPLAY_TOUCHES_MOST];
                u32 fingerCount;
                LumaDisplayMouse mouse;
                LumaDisplayPen pen;
                bool pressed;  // the primary button or a first finger went down this step
                bool tapped;   // a finger went down this step, at tapX, tapY (a tap over before the step's end)
                f32 tapX, tapY;
            };

            struct Watch {
                const LumaMod* mod;  // null: a free entry
                LumaEventFn fn;
                void* user;
            };

            const LumaServiceKernel* sKernel = nullptr;
            Display sDisplays[LUMA_DISPLAYS_MOST];
            u32 sOpen = 0;
            bool sUsed = false;  // a mod opened or watched: the host's events are asked from then on
            LumaHandle sNext = 0;
            u64 sHudOrder = 0;
            luma::GrowTable<Watch> sWatches;
            u32 sWatchHigh = 0;
            s32 sCurrent = -1;
            NebulaDisplay sShape;  // the shape of the display current() names

            const NebulaHostServices* host() {
                return nebula_host();
            }

            s32 refuse(const LumaMod* pMod, const char* pWhere, u32 code, const char* pArg, s32 status) {
                const char* args[2] = {pArg, nullptr};
                sKernel->report(pMod, pWhere, code, args, pArg != nullptr ? 1u : 0u);
                return status;
            }

            s32 badArgument(const LumaMod* pMod, const char* pWhere, const char* pWhat) {
                return refuse(pMod, pWhere, 101u, pWhat, LUMA_E_ARGUMENT);
            }

            s32 enter(const LumaMod* pMod, const char* pWhere) {
                if (pMod == nullptr || sKernel->mod_id(pMod) == nullptr) {
                    sKernel->unknown_mod(pWhere);
                    return LUMA_E_ARGUMENT;
                }
                if (sKernel->mod_live(pMod) == 0) {
                    return LUMA_E_CANCELLED;
                }
                if (sKernel->game_thread() == 0) {
                    return refuse(pMod, pWhere, 100u, nullptr, LUMA_E_THREAD);
                }
                return LUMA_OK;
            }

            u32 outputOf(const Display& rDisplay) {
                return static_cast< u32 >(&rDisplay - sDisplays);
            }

            s32 enterDisplay(const LumaMod* pMod, const char* pWhere, LumaHandle handle, Display** ppDisplay) {
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                for (Display& rDisplay : sDisplays) {
                    if (handle != 0 && rDisplay.handle == handle && rDisplay.mod == pMod) {
                        *ppDisplay = &rDisplay;
                        return LUMA_OK;
                    }
                }
                return refuse(pMod, pWhere, 102u, nullptr, LUMA_E_HANDLE);
            }

            bool finite(f32 value) {
                return value == value && value - value == 0.0f;
            }

            bool finiteAll(const f32* pValues, u32 count) {
                for (u32 i = 0; i < count; i++) {
                    if (!finite(pValues[i])) {
                        return false;
                    }
                }
                return true;
            }

            bool goodFov(f32 fovY) {
                return finite(fovY) && fovY > LUMA_DRAW_VIEW_FOV_LEAST && fovY < LUMA_DRAW_VIEW_FOV_MOST;
            }

            // Three rows of four that turn and move, nothing else.
            bool goodView(const f32* pView) {
                if (!finiteAll(pView, 12)) {
                    return false;
                }
                const f32 slack = 0.001f;
                for (u32 i = 0; i < 3; i++) {
                    for (u32 j = 0; j <= i; j++) {
                        const f32* const a = pView + i * 4;
                        const f32* const b = pView + j * 4;
                        const f32 dot = a[0] * b[0] + a[1] * b[1] + a[2] * b[2];
                        if (fabsf(dot - (i == j ? 1.0f : 0.0f)) > slack) {
                            return false;
                        }
                    }
                }
                const f32 determinant = pView[0] * (pView[5] * pView[10] - pView[6] * pView[9]) -
                                        pView[1] * (pView[4] * pView[10] - pView[6] * pView[8]) +
                                        pView[2] * (pView[4] * pView[9] - pView[5] * pView[8]);
                return determinant > 0.0f;  // a mirror is no turn
            }

            CameraContext* cameraContext() {
                return MR::isExistSceneObj(SceneObj_CameraContext) ? MR::getSceneObj< CameraContext >(SceneObj_CameraContext)
                                                                  : nullptr;
            }

            const void* playerActor() {
                return MR::isExistSceneObj(SceneObj_MarioHolder) ? static_cast< const void* >(MarioAccess::getPlayerActor()) : nullptr;
            }

            // A rig's camera as its actor stands now; without it (dead, gone, no such joint) the last stays.
            void follow(Display& rDisplay) {
                if (rDisplay.camera != Camera_Rig) {
                    return;
                }
                if (rDisplay.onPlayer) {
                    rDisplay.rig.actor = const_cast< void* >(playerActor());
                }
                LumaDrawViewEye now;
                if (luma::draw::view::rigEye(rDisplay.rig, &now)) {
                    rDisplay.eye = now;
                }
            }

            void dropTexture(Display& rDisplay) {
                luma::draw::letGo(rDisplay.shown);
                rDisplay.shown = nullptr;
                rDisplay.texture = 0;
            }

            // The handle's end: everything kept for it let go. The host's output is not asked here.
            void end(Display& rDisplay) {
                const u32 output = outputOf(rDisplay);
                luma::ui::displayGone(output);
                dropTexture(rDisplay);
                rDisplay = Display();
                sOpen--;
            }

            void closeDisplay(Display& rDisplay) {
                host()->output_close(host()->user, outputOf(rDisplay));
                end(rDisplay);
            }

            // The display whose HUD is here alone: the newest given HERE, while it shows; else null.
            const Display* hudOwner() {
                const Display* pOwner = nullptr;
                for (const Display& rDisplay : sDisplays) {
                    if (rDisplay.handle != 0 && rDisplay.hud == LUMA_DISPLAY_HUD_HERE &&
                        (pOwner == nullptr || rDisplay.hudOrder > pOwner->hudOrder)) {
                        pOwner = &rDisplay;
                    }
                }
                return pOwner != nullptr && pOwner->state.showing != 0u ? pOwner : nullptr;
            }

            NebulaDisplay shapeOf(const NebulaOutputState& rState) {
                return DisplayShape::forClient(rState.width, rState.height);
            }

            void readState(Display& rDisplay) {
                NebulaOutputState state;
                if (host()->output_state(host()->user, outputOf(rDisplay), &state) != 0) {
                    rDisplay.state = state;
                } else {
                    rDisplay.state.showing = 0;
                }
            }

            void stateOf(const Display& rDisplay, LumaDisplayState* pOut) {
                const NebulaOutputState& rState = rDisplay.state;
                *pOut = {};
                pOut->size = sizeof(LumaDisplayState);
                pOut->kind = static_cast< LumaDisplayKind >(rDisplay.desc.kind);
                pOut->w = rState.width;
                pOut->h = rState.height;
                pOut->units_w = static_cast< f32 >(shapeOf(rState).screen_width);
                pOut->units_h = NebulaFrameClock::cScreenHeight;
                pOut->hz = rState.hz;
                pOut->dpi_scale = rState.dpi_scale > 0.0f ? rState.dpi_scale : 1.0f;
                pOut->orientation = static_cast< LumaDisplayOrientation >(rState.orientation);
                pOut->safe_left = rState.safe[0];
                pOut->safe_top = rState.safe[1];
                pOut->safe_right = rState.safe[2];
                pOut->safe_bottom = rState.safe[3];
                pOut->resolution_scale = rDisplay.scale;
                pOut->update = static_cast< LumaDisplayUpdate >(rDisplay.update);
                pOut->showing = rState.showing;
                pOut->focused = rState.focused;
                pOut->screen = rState.screen;
                pOut->pictures = rState.pictures;
            }

            void infoOf(const NebulaOutputScreen& rScreen, LumaDisplayInfo* pOut) {
                *pOut = {};
                pOut->size = sizeof(LumaDisplayInfo);
                pOut->w = rScreen.width;
                pOut->h = rScreen.height;
                pOut->hz = rScreen.hz;
                pOut->dpi_scale = rScreen.dpi_scale > 0.0f ? rScreen.dpi_scale : 1.0f;
                pOut->orientation = static_cast< LumaDisplayOrientation >(rScreen.orientation);
                pOut->safe_left = rScreen.safe[0];
                pOut->safe_top = rScreen.safe[1];
                pOut->safe_right = rScreen.safe[2];
                pOut->safe_bottom = rScreen.safe[3];
                pOut->is_primary = rScreen.primary;
                pOut->is_touch = rScreen.touch;
                pOut->id = rScreen.id;
                static_assert(sizeof(pOut->name) == sizeof(rScreen.name), "a screen's name");
                memcpy(pOut->name, rScreen.name, sizeof(pOut->name));
                pOut->name[sizeof(pOut->name) - 1] = 0;
            }

            // The system's screens, the game's own first: up to `room` of them into pOut; their number.
            u32 screens(NebulaOutputScreen* pOut, u32 room) {
                return host()->output_screens(host()->user, pOut, room);
            }

            const u32 cScreensMost = 16;
            NebulaOutputScreen sScreens[cScreensMost];  // for one question of the host's

            // ---- Events ----

            void call(const LumaMod* pMod, LumaEventFn fn, void* pUser, u32 kind, LumaHandle handle, u64 value, const void* pData,
                      u64 dataSize) {
                if (fn == nullptr) {
                    return;
                }
                LumaEvent event = {};
                event.size = sizeof(LumaEvent);
                event.kind = kind;
                event.status = LUMA_OK;
                event.handle = handle;
                event.value = value;
                event.data = pData;
                event.data_size = dataSize;
                (void)sKernel->call(pMod, LUMA_DISPLAY_NAME, fn, pUser, &event);
            }

            void screenEvent(const NebulaOutputEvent& rEvent) {
                LumaDisplayInfo info;
                bool found = false;
                if (rEvent.kind == LUMA_DISPLAY_EVENT_CONNECTED) {
                    const u32 count = screens(sScreens, cScreensMost);
                    for (u32 i = 0; i < count && i < cScreensMost && !found; i++) {
                        if (sScreens[i].id == rEvent.value) {
                            infoOf(sScreens[i], &info);
                            found = true;
                        }
                    }
                    if (!found) {
                        return;  // gone again: its DISCONNECTED follows
                    }
                }
                for (u32 i = 0; i < sWatchHigh; i++) {
                    const Watch watch = sWatches.at(i);
                    if (watch.mod != nullptr) {
                        call(watch.mod, watch.fn, watch.user, rEvent.kind, 0, rEvent.value, found ? &info : nullptr,
                             found ? sizeof(info) : 0u);
                    }
                }
            }

            LumaDisplayTouch touchOf(const Display& rDisplay, const NebulaOutputEvent& rEvent) {
                LumaDisplayTouch touch = {};
                touch.finger = rEvent.finger;
                touch.x = rEvent.x;
                touch.y = rEvent.y;
                touch.px = rEvent.x * static_cast< f32 >(rDisplay.state.width);
                touch.py = rEvent.y * static_cast< f32 >(rDisplay.state.height);
                touch.pressure = rEvent.pressure;
                touch.cancelled = (rEvent.flags & NEBULA_OUTPUT_POINTER_CANCELLED) != 0u ? 1u : 0u;
                return touch;
            }

            void mouseFrom(Display& rDisplay, const NebulaOutputEvent& rEvent) {
                LumaDisplayMouse& rMouse = rDisplay.mouse;
                rMouse.x = rEvent.x;
                rMouse.y = rEvent.y;
                rMouse.px = rEvent.x * static_cast< f32 >(rDisplay.state.width);
                rMouse.py = rEvent.y * static_cast< f32 >(rDisplay.state.height);
                rMouse.buttons = rEvent.buttons;
                rMouse.inside = (rEvent.flags & NEBULA_OUTPUT_POINTER_INSIDE) != 0u || rEvent.buttons != 0u ? 1u : 0u;
            }

            void penFrom(Display& rDisplay, const NebulaOutputEvent& rEvent) {
                LumaDisplayPen& rPen = rDisplay.pen;
                rPen.x = rEvent.x;
                rPen.y = rEvent.y;
                rPen.px = rEvent.x * static_cast< f32 >(rDisplay.state.width);
                rPen.py = rEvent.y * static_cast< f32 >(rDisplay.state.height);
                rPen.pressure = rEvent.pressure;
                rPen.inside = (rEvent.flags & (NEBULA_OUTPUT_POINTER_INSIDE | NEBULA_OUTPUT_POINTER_DOWN)) != 0u ? 1u : 0u;
                rPen.down = (rEvent.flags & NEBULA_OUTPUT_POINTER_DOWN) != 0u ? 1u : 0u;
                rPen.eraser = (rEvent.flags & NEBULA_OUTPUT_POINTER_ERASER) != 0u ? 1u : 0u;
                rPen.buttons = rEvent.buttons & (LUMA_DISPLAY_BUTTON_SECONDARY | LUMA_DISPLAY_BUTTON_MIDDLE);
            }

            // A finger down, moved or up, into the list of those down (oldest first).
            bool fingerFrom(Display& rDisplay, u32 kind, const LumaDisplayTouch& rTouch) {
                u32 at = 0;
                while (at < rDisplay.fingerCount && rDisplay.fingers[at].finger != rTouch.finger) {
                    at++;
                }
                if (kind == LUMA_DISPLAY_EVENT_TOUCH_DOWN) {
                    if (at < rDisplay.fingerCount || rDisplay.fingerCount == LUMA_DISPLAY_TOUCHES_MOST) {
                        return false;
                    }
                    if (rDisplay.fingerCount == 0) {
                        rDisplay.pressed = true;
                        rDisplay.tapped = true;
                        rDisplay.tapX = rTouch.x;
                        rDisplay.tapY = rTouch.y;
                    }
                    rDisplay.fingers[rDisplay.fingerCount++] = rTouch;
                    return true;
                }
                if (at == rDisplay.fingerCount) {
                    return false;  // never seen down here
                }
                if (kind == LUMA_DISPLAY_EVENT_TOUCH_MOVE) {
                    rDisplay.fingers[at] = rTouch;
                    return true;
                }
                for (u32 i = at + 1; i < rDisplay.fingerCount; i++) {
                    rDisplay.fingers[i - 1] = rDisplay.fingers[i];
                }
                rDisplay.fingerCount--;
                return true;
            }

            // One of a display's events: its state first, then the mod told (which may close it, or open another).
            void displayEvent(const NebulaOutputEvent& rEvent) {
                Display& rDisplay = sDisplays[rEvent.output];
                if (rDisplay.handle == 0) {
                    return;
                }
                const LumaMod* const pMod = rDisplay.mod;
                const LumaEventFn fn = rDisplay.fn;
                void* const pUser = rDisplay.user;
                const LumaHandle handle = rDisplay.handle;
                const auto tell = [&](u64 value, const void* pData, u64 size) {
                    call(pMod, fn, pUser, rEvent.kind, handle, value, pData, size);
                };
                switch (rEvent.kind) {
                case LUMA_DISPLAY_EVENT_CLOSED: {
                    NebulaOutputState state;
                    if (host()->output_state(host()->user, rEvent.output, &state) != 0) {
                        return;  // said of the output's display before this one
                    }
                    end(rDisplay);
                    tell(0, nullptr, 0);
                    return;
                }
                case LUMA_DISPLAY_EVENT_RESIZED:
                case LUMA_DISPLAY_EVENT_SURFACE_RESTORED:
                    readState(rDisplay);
                    rDisplay.dirty = true;
                    tell(rEvent.value, nullptr, 0);
                    return;
                case LUMA_DISPLAY_EVENT_SURFACE_LOST:
                case LUMA_DISPLAY_EVENT_FOCUS_CHANGED:
                    readState(rDisplay);
                    tell(rEvent.value, nullptr, 0);
                    return;
                case LUMA_DISPLAY_EVENT_TOUCH_DOWN:
                case LUMA_DISPLAY_EVENT_TOUCH_MOVE:
                case LUMA_DISPLAY_EVENT_TOUCH_UP: {
                    const LumaDisplayTouch touch = touchOf(rDisplay, rEvent);
                    if (fingerFrom(rDisplay, rEvent.kind, touch)) {
                        tell(0, &touch, sizeof(touch));
                    }
                    return;
                }
                case NEBULA_OUTPUT_EVENT_MOUSE_MOVE:
                    mouseFrom(rDisplay, rEvent);
                    return;
                case LUMA_DISPLAY_EVENT_MOUSE_DOWN:
                case LUMA_DISPLAY_EVENT_MOUSE_UP: {
                    mouseFrom(rDisplay, rEvent);
                    if (rEvent.kind == LUMA_DISPLAY_EVENT_MOUSE_DOWN && rEvent.value == LUMA_DISPLAY_BUTTON_PRIMARY) {
                        rDisplay.mouse.inside = 1;
                        rDisplay.pressed = true;
                    }
                    const LumaDisplayMouse mouse = rDisplay.mouse;
                    tell(rEvent.value, &mouse, sizeof(mouse));
                    return;
                }
                case LUMA_DISPLAY_EVENT_MOUSE_WHEEL: {
                    mouseFrom(rDisplay, rEvent);
                    rDisplay.mouse.wheel_x += rEvent.wheel_x;
                    rDisplay.mouse.wheel_y += rEvent.wheel_y;
                    LumaDisplayMouse mouse = rDisplay.mouse;
                    mouse.wheel_x = rEvent.wheel_x;  // the event's alone
                    mouse.wheel_y = rEvent.wheel_y;
                    tell(0, &mouse, sizeof(mouse));
                    return;
                }
                case NEBULA_OUTPUT_EVENT_PEN_HOVER:
                    penFrom(rDisplay, rEvent);
                    return;
                case LUMA_DISPLAY_EVENT_PEN_DOWN:
                case LUMA_DISPLAY_EVENT_PEN_MOVE:
                case LUMA_DISPLAY_EVENT_PEN_UP: {
                    penFrom(rDisplay, rEvent);
                    rDisplay.pen.down = rEvent.kind == LUMA_DISPLAY_EVENT_PEN_UP ? 0u : 1u;
                    const LumaDisplayPen pen = rDisplay.pen;
                    tell(0, &pen, sizeof(pen));
                    return;
                }
                default:
                    return;
                }
            }

            // ---- Screens and displays ----

            uint32_t svcCount(const LumaMod* pMod) {
                if (enter(pMod, "display.count") != LUMA_OK) {
                    return 0;
                }
                return screens(nullptr, 0);
            }

            int32_t svcInfo(const LumaMod* pMod, uint32_t index, LumaDisplayInfo* pOut) {
                const char* const pWhere = "display.info";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (luma_struct_size(sKernel, pMod, pOut, &size) != LUMA_OK || size < sizeof(LumaDisplayInfo)) {
                    return badArgument(pMod, pWhere, "out");
                }
                const u32 count = screens(sScreens, cScreensMost);
                if (index >= count || index >= cScreensMost) {
                    return LUMA_E_NOT_FOUND;
                }
                LumaDisplayInfo info;
                infoOf(sScreens[index], &info);
                if (luma_struct_out(sKernel, pMod, pOut, size, info) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            int32_t svcWatch(const LumaMod* pMod, LumaEventFn fn, void* pUser) {
                const char* const pWhere = "display.watch";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast< const void* >(fn)) != 1) {
                    return badArgument(pMod, pWhere, "fn");
                }
                Watch* pFree = nullptr;
                for (u32 i = 0; i < sWatchHigh; i++) {
                    Watch& rWatch = sWatches.at(i);
                    if (rWatch.mod == pMod) {
                        rWatch = fn != nullptr ? Watch{pMod, fn, pUser} : Watch();
                        return LUMA_OK;
                    }
                    if (rWatch.mod == nullptr && pFree == nullptr) {
                        pFree = &rWatch;
                    }
                }
                if (fn == nullptr) {
                    return LUMA_OK;
                }
                if (pFree == nullptr) {
                    pFree = sWatchHigh < sWatches.reserved() ? &sWatches.at(sWatchHigh) : sWatches.reserve(sWatchHigh);
                    if (pFree == nullptr) {
                        return LUMA_E_MEMORY;
                    }
                    sWatchHigh++;
                }
                *pFree = {pMod, fn, pUser};
                sUsed = true;
                (void)screens(nullptr, 0);  // from here on the host tells of every screen that comes or goes
                return LUMA_OK;
            }

            void fillTitle(char (&out)[NEBULA_OUTPUT_NAME_MOST], const char* pText) {
                nebula_snprintf(out, sizeof(out), "%s", pText);
            }

            int32_t svcOpen(const LumaMod* pMod, const LumaDisplayDesc* pGiven, LumaEventFn fn, void* pUser, LumaDisplay* pOut) {
                const char* const pWhere = "display.open";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                LumaDisplayDesc given;
                if (luma_struct_size(sKernel, pMod, pGiven, &size) != LUMA_OK || size < sizeof(LumaDisplayDesc) ||
                    luma_struct_in(sKernel, pMod, pGiven, size, &given) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "desc");
                }
                const u32 kind = static_cast< u32 >(given.kind);
                if (kind > LUMA_DISPLAY_WINDOW) {
                    return badArgument(pMod, pWhere, "kind");
                }
                const bool window = kind == LUMA_DISPLAY_WINDOW;
                NebulaOutputDesc desc = {};
                desc.kind = window ? NEBULA_OUTPUT_WINDOW : NEBULA_OUTPUT_SECONDARY;
                desc.screen = given.screen;
                if (window) {
                    const auto good = [](u32 side) { return side >= LUMA_DISPLAY_SIDE_LEAST && side <= LUMA_DISPLAY_SIDE_MOST; };
                    if (!(given.w == 0 && given.h == 0) && !(good(given.w) && good(given.h))) {
                        return badArgument(pMod, pWhere, "size");
                    }
                    if ((given.flags & ~(LUMA_DISPLAY_RESIZABLE | LUMA_DISPLAY_BORDERLESS | LUMA_DISPLAY_ON_TOP)) != 0u) {
                        return badArgument(pMod, pWhere, "flags");
                    }
                    desc.width = given.w;
                    desc.height = given.h;
                    desc.flags = given.flags;
                }
                if (static_cast< u32 >(given.update) > LUMA_DISPLAY_ON_DEMAND) {
                    return badArgument(pMod, pWhere, "update");
                }
                const f32 scale = given.resolution_scale == 0.0f ? 1.0f : given.resolution_scale;
                if (!finite(scale) || scale < LUMA_DISPLAY_SCALE_LEAST || scale > LUMA_DISPLAY_SCALE_MOST) {
                    return badArgument(pMod, pWhere, "resolution_scale");
                }
                if (window && given.title != nullptr) {
                    char title[LUMA_DISPLAY_TITLE_MOST];
                    if (luma_text_in(sKernel, pMod, given.title, title) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "title");
                    }
                    fillTitle(desc.title, title);
                } else {
                    fillTitle(desc.title, sKernel->mod_id(pMod));
                }
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast< const void* >(fn)) != 1) {
                    return badArgument(pMod, pWhere, "fn");
                }
                if (luma_out_ready(sKernel, pMod, pOut) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                if (luma::xr::running()) {
                    return LUMA_E_STATE;  // a headset's eyes are the screen's
                }
                char most[8];
                nebula_snprintf(most, sizeof(most), "%u", LUMA_DISPLAYS_MOST);
                if (sOpen >= LUMA_DISPLAYS_MOST) {
                    return refuse(pMod, pWhere, 104u, most, LUMA_E_LIMIT);
                }
                sUsed = true;
                const s32 output = host()->output_open(host()->user, &desc);
                switch (output) {
                case NEBULA_OUTPUT_NO_SCREEN:
                    return LUMA_E_NOT_FOUND;
                case NEBULA_OUTPUT_BUSY:
                    return LUMA_E_BUSY;
                case NEBULA_OUTPUT_NO_WINDOWS:
                    return LUMA_E_ABSENT;
                case NEBULA_OUTPUT_MOST_OPEN:
                    return refuse(pMod, pWhere, 104u, most, LUMA_E_LIMIT);
                default:
                    break;
                }
                if (output < 0 || output >= static_cast< s32 >(LUMA_DISPLAYS_MOST)) {
                    return LUMA_E_ABSENT;
                }
                Display& rDisplay = sDisplays[output];
                if (rDisplay.handle != 0) {
                    end(rDisplay);  // the host ended it (the player's close), its event still on the way
                }
                rDisplay = Display();
                rDisplay.handle = ++sNext;
                rDisplay.mod = pMod;
                rDisplay.desc = desc;
                rDisplay.fn = fn;
                rDisplay.user = pUser;
                rDisplay.update = static_cast< u32 >(given.update);
                rDisplay.scale = scale;
                rDisplay.clear = given.clear;
                rDisplay.dirty = true;
                sOpen++;
                readState(rDisplay);
                (void)luma_value_out(sKernel, pMod, pOut, rDisplay.handle);
                return LUMA_OK;
            }

            int32_t svcClose(const LumaMod* pMod, LumaDisplay display) {
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, "display.close", display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                closeDisplay(*pDisplay);
                return LUMA_OK;
            }

            int32_t svcState(const LumaMod* pMod, LumaDisplay display, LumaDisplayState* pOut) {
                const char* const pWhere = "display.state";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                u32 size = 0;
                if (luma_struct_size(sKernel, pMod, pOut, &size) != LUMA_OK || size < sizeof(LumaDisplayState)) {
                    return badArgument(pMod, pWhere, "out");
                }
                readState(*pDisplay);
                LumaDisplayState state;
                stateOf(*pDisplay, &state);
                if (luma_struct_out(sKernel, pMod, pOut, size, state) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            // A window's new title, size or flags, given to the host.
            int32_t change(Display& rDisplay, const NebulaOutputDesc& rDesc) {
                rDisplay.desc = rDesc;
                (void)host()->output_change(host()->user, outputOf(rDisplay), &rDisplay.desc);
                return LUMA_OK;
            }

            int32_t svcSetTitle(const LumaMod* pMod, LumaDisplay display, const char* pTitle) {
                const char* const pWhere = "display.set_title";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (pDisplay->desc.kind != NEBULA_OUTPUT_WINDOW) {
                    return LUMA_E_STATE;
                }
                NebulaOutputDesc desc = pDisplay->desc;
                if (pTitle != nullptr) {
                    char title[LUMA_DISPLAY_TITLE_MOST];
                    if (luma_text_in(sKernel, pMod, pTitle, title) != LUMA_OK) {
                        return badArgument(pMod, pWhere, "title");
                    }
                    fillTitle(desc.title, title);
                } else {
                    fillTitle(desc.title, sKernel->mod_id(pMod));
                }
                return change(*pDisplay, desc);
            }

            int32_t svcSetSize(const LumaMod* pMod, LumaDisplay display, uint32_t w, uint32_t h) {
                const char* const pWhere = "display.set_size";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (pDisplay->desc.kind != NEBULA_OUTPUT_WINDOW) {
                    return LUMA_E_STATE;
                }
                if (w < LUMA_DISPLAY_SIDE_LEAST || w > LUMA_DISPLAY_SIDE_MOST || h < LUMA_DISPLAY_SIDE_LEAST || h > LUMA_DISPLAY_SIDE_MOST) {
                    return badArgument(pMod, pWhere, "size");
                }
                NebulaOutputDesc desc = pDisplay->desc;
                desc.width = w;
                desc.height = h;
                return change(*pDisplay, desc);
            }

            int32_t svcSetFlags(const LumaMod* pMod, LumaDisplay display, uint32_t flags) {
                const char* const pWhere = "display.set_flags";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (pDisplay->desc.kind != NEBULA_OUTPUT_WINDOW) {
                    return LUMA_E_STATE;
                }
                if ((flags & ~(LUMA_DISPLAY_RESIZABLE | LUMA_DISPLAY_BORDERLESS | LUMA_DISPLAY_ON_TOP)) != 0u) {
                    return badArgument(pMod, pWhere, "flags");
                }
                NebulaOutputDesc desc = pDisplay->desc;
                desc.flags = flags;
                return change(*pDisplay, desc);
            }

            int32_t svcSetResolutionScale(const LumaMod* pMod, LumaDisplay display, float scale) {
                const char* const pWhere = "display.set_resolution_scale";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (!finite(scale) || scale < LUMA_DISPLAY_SCALE_LEAST || scale > LUMA_DISPLAY_SCALE_MOST) {
                    return badArgument(pMod, pWhere, "scale");
                }
                pDisplay->scale = scale;
                pDisplay->dirty = true;
                return LUMA_OK;
            }

            int32_t svcSetClear(const LumaMod* pMod, LumaDisplay display, LumaColor clear) {
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, "display.set_clear", display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                pDisplay->clear = clear;
                return LUMA_OK;
            }

            int32_t svcSetUpdate(const LumaMod* pMod, LumaDisplay display, LumaDisplayUpdate update) {
                const char* const pWhere = "display.set_update";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (static_cast< u32 >(update) > LUMA_DISPLAY_ON_DEMAND) {
                    return badArgument(pMod, pWhere, "update");
                }
                pDisplay->update = static_cast< u32 >(update);
                return LUMA_OK;
            }

            int32_t svcInvalidate(const LumaMod* pMod, LumaDisplay display) {
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, "display.invalidate", display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                pDisplay->invalid = true;
                return LUMA_OK;
            }

            int32_t svcPresentNow(const LumaMod* pMod, LumaDisplay display) {
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, "display.present_now", display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                pDisplay->present = true;
                return LUMA_OK;
            }

            // ---- The 3-D scene ----

            int32_t svcGameCamera(const LumaMod* pMod, LumaDisplay display) {
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, "display.game_camera", display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                pDisplay->camera = Camera_Game;
                return LUMA_OK;
            }

            int32_t svcSetEye(const LumaMod* pMod, LumaDisplay display, const LumaDrawViewEye* pGiven) {
                const char* const pWhere = "display.set_eye";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                LumaDrawViewEye eye;
                if (pGiven == nullptr || sKernel->copy_in(pMod, &eye, pGiven, sizeof(eye)) != LUMA_OK || !finiteAll(eye.eye, 3) ||
                    !finiteAll(eye.at, 3) || !finiteAll(eye.up, 3)) {
                    return badArgument(pMod, pWhere, "eye");
                }
                if (!goodFov(eye.fov_y)) {
                    return badArgument(pMod, pWhere, "fov_y");
                }
                Mtx look;
                if (!luma::draw::view::lookView(look, eye)) {
                    return badArgument(pMod, pWhere, "up");
                }
                pDisplay->eye = eye;
                pDisplay->camera = Camera_Eye;
                return LUMA_OK;
            }

            int32_t svcSetRig(const LumaMod* pMod, LumaDisplay display, const LumaDrawViewCamera* pGiven) {
                const char* const pWhere = "display.set_rig";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                LumaDrawViewCamera camera;
                if (pGiven == nullptr || sKernel->copy_in(pMod, &camera, pGiven, sizeof(camera)) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "camera");
                }
                bool dead = false;
                if (const char* const pFault = luma::draw::view::rigFaultOf(&camera, &dead); pFault != nullptr) {
                    return badArgument(pMod, pWhere, pFault);
                }
                LumaDrawViewEye now;
                if (dead || !luma::draw::view::rigEye(camera, &now)) {
                    return badArgument(pMod, pWhere, "actor");
                }
                Mtx look;
                if (!luma::draw::view::lookView(look, now)) {
                    return badArgument(pMod, pWhere, "up");
                }
                pDisplay->rig = camera;
                pDisplay->onPlayer = camera.rig != LUMA_DRAW_VIEW_RIG_FIXED && camera.actor == playerActor();
                pDisplay->eye = now;
                pDisplay->camera = Camera_Rig;
                return LUMA_OK;
            }

            int32_t svcSetCamera(const LumaMod* pMod, LumaDisplay display, const float* pView, float fovY, float nearZ) {
                const char* const pWhere = "display.set_camera";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                f32 view[12];
                if (pView == nullptr || sKernel->copy_in(pMod, view, pView, sizeof(view)) != LUMA_OK || !goodView(view)) {
                    return badArgument(pMod, pWhere, "view");
                }
                if (!goodFov(fovY)) {
                    return badArgument(pMod, pWhere, "fov_y");
                }
                if (!finite(nearZ) || nearZ < 0.0f) {
                    return badArgument(pMod, pWhere, "near_z");
                }
                static_assert(sizeof(Mtx) == sizeof(view), "three rows of four");
                memcpy(pDisplay->given, view, sizeof(view));
                pDisplay->fovY = fovY;
                pDisplay->nearZ = nearZ;
                pDisplay->camera = Camera_Given;
                return LUMA_OK;
            }

            int32_t svcNoCamera(const LumaMod* pMod, LumaDisplay display) {
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, "display.no_camera", display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                pDisplay->camera = Camera_None;
                return LUMA_OK;
            }

            int32_t svcSetLensShift(const LumaMod* pMod, LumaDisplay display, float x, float y) {
                const char* const pWhere = "display.set_lens_shift";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (!finite(x) || fabsf(x) > LUMA_DISPLAY_SHIFT_MOST) {
                    return badArgument(pMod, pWhere, "x");
                }
                if (!finite(y) || fabsf(y) > LUMA_DISPLAY_SHIFT_MOST) {
                    return badArgument(pMod, pWhere, "y");
                }
                pDisplay->shiftX = x;
                pDisplay->shiftY = y;
                return LUMA_OK;
            }

            int32_t svcSetGameHud(const LumaMod* pMod, LumaDisplay display, LumaDisplayHud hud) {
                const char* const pWhere = "display.set_game_hud";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (static_cast< u32 >(hud) > LUMA_DISPLAY_HUD_HERE) {
                    return badArgument(pMod, pWhere, "hud");
                }
                pDisplay->hud = static_cast< u32 >(hud);
                if (hud == LUMA_DISPLAY_HUD_HERE) {
                    pDisplay->hudOrder = ++sHudOrder;
                }
                return LUMA_OK;
            }

            // ---- 2-D ----

            int32_t svcDrawAt(const LumaMod* pMod, LumaDisplay display, LumaDisplayLayer layer, LumaDisplayDrawFn fn, void* pUser) {
                const char* const pWhere = "display.draw_at";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                const u32 at = static_cast< u32 >(layer);
                if (at > LUMA_DISPLAY_OVER) {
                    return badArgument(pMod, pWhere, "layer");
                }
                if (fn != nullptr && sKernel->mod_code(pMod, reinterpret_cast< const void* >(fn)) != 1) {
                    return badArgument(pMod, pWhere, "fn");
                }
                pDisplay->drawFn[at] = fn;
                pDisplay->drawUser[at] = pUser;
                return LUMA_OK;
            }

            int32_t svcSetTexture(const LumaMod* pMod, LumaDisplay display, LumaDrawTexture texture, LumaDisplayFit fit) {
                const char* const pWhere = "display.set_texture";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (static_cast< u32 >(fit) > LUMA_DISPLAY_FIT_STRETCH) {
                    return badArgument(pMod, pWhere, "fit");
                }
                const GameTexture* pShown = nullptr;
                if (texture != 0) {
                    pShown = luma::draw::hold(pMod, texture);
                    if (pShown == nullptr) {
                        return refuse(pMod, pWhere, 102u, nullptr, LUMA_E_HANDLE);
                    }
                }
                dropTexture(*pDisplay);
                pDisplay->texture = texture;
                pDisplay->shown = pShown;
                pDisplay->fit = static_cast< u32 >(fit);
                return LUMA_OK;
            }

            int32_t svcAttachUi(const LumaMod* pMod, LumaDisplay display, LumaUiScreen screen) {
                const char* const pWhere = "display.attach_ui";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (!luma::ui::giveToDisplay(pMod, screen, outputOf(*pDisplay) + 1u)) {
                    return refuse(pMod, pWhere, 102u, nullptr, LUMA_E_HANDLE);
                }
                return LUMA_OK;
            }

            int32_t svcDetachUi(const LumaMod* pMod, LumaUiScreen screen) {
                const char* const pWhere = "display.detach_ui";
                if (const s32 status = enter(pMod, pWhere); status != LUMA_OK) {
                    return status;
                }
                if (!luma::ui::giveToDisplay(pMod, screen, 0u)) {
                    return refuse(pMod, pWhere, 102u, nullptr, LUMA_E_HANDLE);
                }
                return LUMA_OK;
            }

            // ---- Touch, mouse and pen ----

            int32_t svcTouches(const LumaMod* pMod, LumaDisplay display, LumaDisplayTouch* pOut, uint32_t capacity, uint32_t* pCount) {
                const char* const pWhere = "display.touches";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (luma_out_ready(sKernel, pMod, pCount) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "count");
                }
                const u32 count = pDisplay->fingerCount;
                const u32 given = capacity < count ? capacity : count;
                if ((capacity != 0 && pOut == nullptr) ||
                    (given != 0 && sKernel->copy_out(pMod, pOut, pDisplay->fingers, given * sizeof(LumaDisplayTouch)) != LUMA_OK)) {
                    return badArgument(pMod, pWhere, "out");
                }
                (void)luma_value_out(sKernel, pMod, pCount, count);
                return LUMA_OK;
            }

            int32_t svcMouse(const LumaMod* pMod, LumaDisplay display, LumaDisplayMouse* pOut) {
                const char* const pWhere = "display.mouse";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (luma_value_out(sKernel, pMod, pOut, pDisplay->mouse) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            int32_t svcPen(const LumaMod* pMod, LumaDisplay display, LumaDisplayPen* pOut) {
                const char* const pWhere = "display.pen";
                Display* pDisplay = nullptr;
                if (const s32 status = enterDisplay(pMod, pWhere, display, &pDisplay); status != LUMA_OK) {
                    return status;
                }
                if (luma_value_out(sKernel, pMod, pOut, pDisplay->pen) != LUMA_OK) {
                    return badArgument(pMod, pWhere, "out");
                }
                return LUMA_OK;
            }

            const LumaDisplayService cTable = {
                {sizeof(LumaDisplayService), LUMA_DISPLAY_MAJOR, LUMA_DISPLAY_MINOR},
                svcCount,
                svcInfo,
                svcWatch,
                svcOpen,
                svcClose,
                svcState,
                svcSetTitle,
                svcSetSize,
                svcSetFlags,
                svcSetResolutionScale,
                svcSetClear,
                svcSetUpdate,
                svcInvalidate,
                svcPresentNow,
                svcGameCamera,
                svcSetEye,
                svcSetRig,
                svcSetCamera,
                svcNoCamera,
                svcSetLensShift,
                svcSetGameHud,
                svcDrawAt,
                svcSetTexture,
                svcAttachUi,
                svcDetachUi,
                svcTouches,
                svcMouse,
                svcPen,
            };

            // The mod's stop, its taking out (a reload, a fault): its displays close and it hears of no screen.
            void modGone(void* pUser, const LumaMod* pMod) {
                (void)pUser;
                for (Display& rDisplay : sDisplays) {
                    if (rDisplay.handle != 0 && rDisplay.mod == pMod) {
                        closeDisplay(rDisplay);
                    }
                }
                for (u32 i = 0; i < sWatchHigh; i++) {
                    if (sWatches.at(i).mod == pMod) {
                        sWatches.at(i) = Watch();
                    }
                }
            }

            void registered(void* pUser, const LumaServiceKernel* pKernel) {
                (void)pUser;
                sKernel = pKernel;
            }

            const LumaServiceProvider cProvider = {
                sizeof(LumaServiceProvider),
                LUMA_DISPLAY_NAME,
                &cTable.base,
                nullptr,
                nullptr,
                0,
                nullptr,
                nullptr,
                modGone,
                nullptr,
                registered,
            };

            // ---- Drawing ----

            // Whether the display's picture is drawn in this step.
            bool due(const Display& rDisplay, u32 step) {
                if (rDisplay.present) {
                    return true;
                }
                switch (rDisplay.update) {
                case LUMA_DISPLAY_HALF_RATE:
                    return rDisplay.dirty || step - rDisplay.lastDraw >= 2u;
                case LUMA_DISPLAY_ON_DEMAND:
                    return rDisplay.dirty || (rDisplay.invalid && step - rDisplay.lastDraw >= cInvalidateSteps);
                default:
                    return true;
                }
            }

            // The whole picture cleared to the display's colour and the far depth, as a frame starts.
            void clearPicture(LumaColor colour) {
                Mtx44 projection;
                NebulaMtxOrtho(projection, 0.0f, NebulaFrameClock::cScreenLines, 0.0f, MR::getScreenWidth(), 0.0f, 1.0f);
                Frame::View view = Frame::View::whole();
                view.orthographic(projection);
                Frame::useView(view);
                Frame::clearFrame(colour | 0xFFu, NEBULA_CLEAR_COLOR | NEBULA_CLEAR_DEPTH | NEBULA_CLEAR_STENCIL);
            }

            // The whole scene from the display's camera, as GameScene draws it for the screen; everything of the camera
            // put back after.
            void drawScene(Display& rDisplay, const GameScene& rScene) {
                CameraContext* const pContext = cameraContext();
                if (pContext == nullptr) {
                    return;
                }
                const Pos3f gameView = pContext->getViewMtx();
                const f32 gameFov = pContext->mFovy;
                const f32 gameNear = pContext->mNearZ;
                follow(rDisplay);
                Mtx camera;
                bool own = false;
                if (rDisplay.camera == Camera_Given) {
                    memcpy(camera, rDisplay.given, sizeof(camera));
                    own = true;
                    pContext->mFovy = rDisplay.fovY;
                    if (rDisplay.nearZ > 0.0f) {
                        pContext->mNearZ = rDisplay.nearZ;
                    }
                } else if (rDisplay.camera != Camera_Game && luma::draw::view::lookView(camera, rDisplay.eye)) {
                    own = true;
                    pContext->mFovy = rDisplay.eye.fov_y;
                    if (rDisplay.camera == Camera_Rig && rDisplay.rig.rig == LUMA_DRAW_VIEW_RIG_JOINT) {
                        pContext->mNearZ = rDisplay.rig.near_z;
                    }
                }
                if (own) {
                    Pos3f view;
                    view.setInline(camera);
                    pContext->setViewMtx(view);
                }
                // The display's shape is MR::getDisplay()'s now, so the projection is the one a screen of it has.
                CameraContext::sViewShiftX = 2.0f * rDisplay.shiftX;
                CameraContext::sViewShiftY = -2.0f * rDisplay.shiftY;
                pContext->updateProjectionMtx();
                if (MR::isExistMirrorCamera()) {
                    MR::getMirrorCamera()->movement();
                }
                ModelSys::mViewOverride = own ? camera : nullptr;
                ModelSys::mViewOverrideRole = NEBULA_CAMERA_SCENE;
                ModelSys::mViewEffect = cameraEffectMtx;
                rScene.drawView();
                ModelSys::mViewEffect = nullptr;
                ModelSys::mViewOverride = nullptr;
                ModelSys::mViewOverrideRole = NEBULA_CAMERA_OTHER;

                Frame::scene2D(true);
                MR::drawViewLensFlare(4u + outputOf(rDisplay), MR::getScreenAspect());
                SceneFunction::executeDrawList2DSceneFilters(rDisplay.camera == Camera_Game);
                Frame::scene2D(false);

                CameraContext::sViewShiftX = 0.0f;
                CameraContext::sViewShiftY = 0.0f;
                pContext->setViewMtx(gameView);
                pContext->mFovy = gameFov;
                pContext->mNearZ = gameNear;
                pContext->updateProjectionMtx();
                MR::loadViewMtx();
                if (MR::isExistMirrorCamera()) {
                    MR::getMirrorCamera()->movement();
                }
            }

            // set_texture's picture over what is drawn, in the display's units.
            void drawTexture(Display& rDisplay) {
                if (rDisplay.texture == 0) {
                    return;
                }
                // Freed since: gone from the display (its picture was held until now).
                const GameTexture* const pNow = luma::draw::hold(rDisplay.mod, rDisplay.texture);
                luma::draw::letGo(pNow);
                if (pNow == nullptr) {
                    dropTexture(rDisplay);
                    return;
                }
                const f32 across = static_cast< f32 >(MR::getScreenWidth());
                const f32 down = NebulaFrameClock::cScreenHeight;
                const f32 width = static_cast< f32 >(rDisplay.shown->getWidth());
                const f32 height = static_cast< f32 >(rDisplay.shown->getHeight());
                if (width <= 0.0f || height <= 0.0f) {
                    return;
                }
                Vec2f size(across, down);
                if (rDisplay.fit != LUMA_DISPLAY_FIT_STRETCH) {
                    const f32 wide = across / width;
                    const f32 tall = down / height;
                    const f32 grown = rDisplay.fit == LUMA_DISPLAY_FIT_WHOLE ? (wide < tall ? wide : tall) : (wide > tall ? wide : tall);
                    size = Vec2f(width * grown, height * grown);
                }
                MR::setupScreen2D();
                SiteMaterial material;
                TDDraw::setupNative(&material, 1, 1, 2);
                material.setTexture(0, rDisplay.shown);
                TypedDraw site = TDDraw::site(material, 2);
                TDDraw::drawTexture(site, Vec2f((across - size.x) * 0.5f, (down - size.y) * 0.5f), rDisplay.shown, size);
            }

            void drawFunction(Display& rDisplay, u32 layer) {
                if (rDisplay.drawFn[layer] == nullptr) {
                    return;
                }
                static LumaDisplayState sState;  // good for the call
                stateOf(rDisplay, &sState);
                luma::draw::callOnDisplay(rDisplay.mod, layer, reinterpret_cast< const void* >(rDisplay.drawFn[layer]),
                                          rDisplay.drawUser[layer], &sState);
            }

            void fact(const Display& rDisplay, bool world, bool hud) {
                if (!luma::modlog::facts()) {
                    return;
                }
                static char sLast[LUMA_DISPLAYS_MOST][192];
                const u32 output = outputOf(rDisplay);
                char json[192];
                nebula_snprintf(json, sizeof(json), "{\"w\":%u,\"h\":%u,\"camera\":%u,\"scene\":%u,\"hud\":%u,\"update\":%u}",
                                rDisplay.state.width, rDisplay.state.height, rDisplay.camera, world ? 1u : 0u, hud ? 1u : 0u,
                                rDisplay.update);
                if (strcmp(json, sLast[output]) != 0) {
                    strcpy(sLast[output], json);
                    char key[32];
                    nebula_snprintf(key, sizeof(key), "display.%u", output);
                    luma::modlog::fact(key, json);
                }
            }

            // One display's picture. The mods' functions it calls may close it: it is read again after each.
            void drawDisplay(u32 output, const GameScene* pScene, bool hud) {
                Display& rDisplay = sDisplays[output];
                if (!Frame::displayBegin(output)) {
                    return;  // its earlier pictures are still with the renderer
                }
                const LumaHandle handle = rDisplay.handle;
                rDisplay.dirty = false;
                rDisplay.invalid = false;
                rDisplay.present = false;
                rDisplay.lastDraw = NebulaFrameClock::count();
                NebulaOutputPicture picture = {};
                picture.resolution_scale = rDisplay.scale;
                picture.clear = rDisplay.clear | 0xFFu;
                picture.width = rDisplay.state.width;
                picture.height = rDisplay.state.height;

                shapeBegin(output);
                clearPicture(rDisplay.clear);
                Frame::startLights();
                const bool world = pScene != nullptr && rDisplay.camera != Camera_None && pScene->drawsWorld();
                if (world) {
                    drawScene(rDisplay, *pScene);
                }
                Frame::scene2D(true);
                MR::setDefaultViewportAndScissor();
                if (rDisplay.handle == handle) {
                    drawTexture(rDisplay);
                    drawFunction(rDisplay, LUMA_DISPLAY_UNDER);
                }
                const bool shows = rDisplay.handle == handle && hud && pScene != nullptr && pScene->drawsWorld();
                if (shows) {
                    SceneFunction::executeDrawList2DNormal();
                }
                if (rDisplay.handle == handle) {
                    fact(rDisplay, world, shows);
                    luma::ui::drawDisplayScreens(output);
                    drawFunction(rDisplay, LUMA_DISPLAY_OVER);
                }
                Frame::scene2D(false);
                MR::resetDrawState();
                Frame::show();
                Frame::displayEnd(picture);
                shapeEnd();
            }
        }  // namespace

        void frame() {
            if (!sUsed) {
                return;
            }
            for (Display& rDisplay : sDisplays) {
                if (rDisplay.handle != 0) {
                    readState(rDisplay);
                    rDisplay.pressed = false;
                    rDisplay.tapped = false;
                    rDisplay.mouse.wheel_x = 0.0f;
                    rDisplay.mouse.wheel_y = 0.0f;
                }
            }
            NebulaOutputEvent event;
            for (u32 i = 0; i < cEventsAStep && host()->output_event(host()->user, &event) != 0; i++) {
                if (event.output >= LUMA_DISPLAYS_MOST) {
                    screenEvent(event);
                } else {
                    displayEvent(event);
                }
            }
        }

        void draw() {
            if (sOpen == 0) {
                return;
            }
            const GameSystem* const pSystem = SingletonHolder< GameSystem >::get();
            const GameScene* const pScene =
                pSystem->mSceneController != nullptr ? pSystem->mSceneController->drawnGameScene() : nullptr;
            const u32 step = NebulaFrameClock::count();
            for (u32 i = 0; i < LUMA_DISPLAYS_MOST; i++) {
                Display& rDisplay = sDisplays[i];
                if (rDisplay.handle == 0 || sKernel->mod_live(rDisplay.mod) == 0) {
                    continue;
                }
                readState(rDisplay);
                // No list is written for one that shows nothing; what it was asked stays asked.
                if (rDisplay.state.showing == 0u || rDisplay.state.width == 0u || rDisplay.state.height == 0u || !due(rDisplay, step)) {
                    continue;
                }
                const Display* const pOwner = hudOwner();
                drawDisplay(i, pScene, pOwner != nullptr ? pOwner == &rDisplay : rDisplay.hud == LUMA_DISPLAY_HUD_BOTH);
            }
        }

        s32 current() {
            return sCurrent;
        }

        void shapeBegin(u32 output) {
            sShape = shapeOf(sDisplays[output].state);
            sCurrent = static_cast< s32 >(output);
            NebulaFrameClock::shapeFor(&sShape);
        }

        void shapeEnd() {
            sCurrent = -1;
            NebulaFrameClock::shapeFor(nullptr);
        }

        void safeShares(f32* pLeft, f32* pTop, f32* pRight, f32* pBottom) {
            if (sCurrent < 0) {
                return;
            }
            const NebulaOutputState& rState = sDisplays[sCurrent].state;
            const f32 width = static_cast< f32 >(rState.width != 0 ? rState.width : 1u);
            const f32 height = static_cast< f32 >(rState.height != 0 ? rState.height : 1u);
            *pLeft = rState.safe[0] / width;
            *pTop = rState.safe[1] / height;
            *pRight = rState.safe[2] / width;
            *pBottom = rState.safe[3] / height;
        }

        bool hudElsewhere() {
            return sOpen != 0 && hudOwner() != nullptr;
        }

        bool cameras() {
            if (sOpen == 0) {
                return false;
            }
            for (const Display& rDisplay : sDisplays) {
                if (rDisplay.handle != 0 && rDisplay.camera != Camera_None && rDisplay.state.showing != 0u) {
                    return true;
                }
            }
            return false;
        }

        u32 clipViews(viewport::ClipView* pOut, u32 room) {
            u32 count = 0;
            const CameraContext* const pContext = sOpen != 0 ? cameraContext() : nullptr;
            if (pContext == nullptr) {
                return 0;
            }
            for (Display& rDisplay : sDisplays) {
                if (rDisplay.handle == 0 || rDisplay.camera == Camera_None || rDisplay.state.showing == 0u || count >= room) {
                    continue;
                }
                follow(rDisplay);
                viewport::ClipView& rOut = pOut[count++];
                const NebulaDisplay shape = shapeOf(rDisplay.state);
                Mtx camera;
                f32 fov = pContext->mFovy;
                if (rDisplay.camera == Camera_Given) {
                    memcpy(camera, rDisplay.given, sizeof(camera));
                    rOut.view.setInline(camera);
                    fov = rDisplay.fovY;
                    // The eye: the view's turn undone on its move.
                    rOut.place.set(-(camera[0][0] * camera[0][3] + camera[1][0] * camera[1][3] + camera[2][0] * camera[2][3]),
                                   -(camera[0][1] * camera[0][3] + camera[1][1] * camera[1][3] + camera[2][1] * camera[2][3]),
                                   -(camera[0][2] * camera[0][3] + camera[1][2] * camera[1][3] + camera[2][2] * camera[2][3]));
                } else if (rDisplay.camera != Camera_Game && luma::draw::view::lookView(camera, rDisplay.eye)) {
                    rOut.view.setInline(camera);
                    fov = rDisplay.eye.fov_y;
                    const bool onActor = rDisplay.camera == Camera_Rig && rDisplay.rig.rig != LUMA_DRAW_VIEW_RIG_FIXED;
                    const float* const pPlace = onActor ? rDisplay.eye.at : rDisplay.eye.eye;
                    rOut.place.set(pPlace[0], pPlace[1], pPlace[2]);
                } else {
                    rOut.view.set(pContext->getViewMtx());
                    rOut.place = MR::getCamPos();
                }
                rOut.fovY = DisplayShape::drawnFovy(fov, shape);
                rOut.aspect = shape.content_aspect;
                if (rDisplay.shiftX != 0.0f || rDisplay.shiftY != 0.0f) {
                    viewport::shape::widen(rDisplay.shiftX, rDisplay.shiftY, &rOut.fovY, &rOut.aspect);
                }
            }
            return count;
        }

        bool uiPointer(u32 output, f32* pX, f32* pY, bool* pPressed) {
            const Display& rDisplay = sDisplays[output];
            if (rDisplay.handle == 0) {
                return false;
            }
            f32 x = 0.0f;
            f32 y = 0.0f;
            if (rDisplay.fingerCount != 0) {
                x = rDisplay.fingers[0].x;
                y = rDisplay.fingers[0].y;
            } else if (rDisplay.tapped) {
                x = rDisplay.tapX;
                y = rDisplay.tapY;
            } else if (rDisplay.mouse.inside != 0u) {
                x = rDisplay.mouse.x;
                y = rDisplay.mouse.y;
            } else {
                return false;
            }
            *pX = x * static_cast< f32 >(shapeOf(rDisplay.state).screen_width);
            *pY = y * NebulaFrameClock::cScreenHeight;
            *pPressed = rDisplay.pressed;
            return true;
        }

        void released(const void* pStart, const void* pEnd) {
            if (sOpen == 0) {
                return;
            }
            for (Display& rDisplay : sDisplays) {
                const void* const pActor = rDisplay.camera == Camera_Rig ? rDisplay.rig.actor : nullptr;
                if (pActor != nullptr && pActor >= pStart && pActor < pEnd) {
                    // The player is found again in the next scene; anything else leaves the camera where it was.
                    if (rDisplay.onPlayer) {
                        rDisplay.rig.actor = nullptr;
                    } else {
                        rDisplay.camera = Camera_Eye;
                    }
                }
            }
        }

        const LumaServiceProvider* provider() {
            return &cProvider;
        }
    }  // namespace display
}  // namespace luma
